// rig.auto: humanoid auto rig + skin binding of a static T / A pose glTF. Builds the 19-joint
// skeleton (role convention: animation::kHumanoidRoles), binds the mesh (geodesic or Euclidean
// baseline), optionally retargets a clip from another skinned glTF by joint name, writes a
// skinned glTF to out_path and reports the rig QA summary of the result. The source is only read.

#include "mcp_rig_internal.hpp"

#include "yunreal/animation/auto_rig.hpp"
#include "yunreal/animation/gltf_rig_export.hpp"
#include "yunreal/animation/skin_binding.hpp"

#include <chrono>
#include <cmath>

namespace yr::ai_bridge::rig_tools_detail {

// Request / response types stay out of the anonymous namespace: glaze reflection needs linkage.

struct RigAutoParams {
    std::string source_path;
    std::string out_path;
    bool overwrite = false;
    u32 voxel_resolution = 128;
    std::string bind_method = "geodesic";
    std::vector<animation::RigLandmark> landmarks;
    std::optional<std::array<f32, 3>> forward;
    std::string clip_source; ///< skinned glTF whose clip is retargeted by joint name ("" = none)
    u32 clip_index = 0;
    bool qa = true;
};

struct RigAutoQa {
    bool passed = true;
    f64 max_twist_volume_loss = 0.0;
    f64 max_drag_m = 0.0;
    f64 max_spike = 0.0;
    u32 issue_count = 0;
};

struct RigAutoJoint {
    std::string role;
    std::array<f64, 3> position{0.0, 0.0, 0.0};
};

struct RigAutoResponse {
    bool ok = true;
    std::string out_path;
    u32 vertex_count = 0;
    f64 height = 0.0;
    f64 voxel_size = 0.0;
    f64 symmetry_score = 0.0;
    std::vector<RigAutoJoint> joints;
    std::vector<std::string> landmarks_applied;
    std::string bind_method;
    u32 bind_fallback_vertices = 0;
    u32 clips = 0;
    std::optional<RigAutoQa> qa;
    std::vector<std::string> notes;
    f64 elapsed_ms = 0.0;
};

namespace {

[[nodiscard]] Result<std::string> run_rig_auto(const McpEngineHooks& hooks, const fs::path& scene_dir, const RigAutoParams& p) {
    const auto start = std::chrono::steady_clock::now();
    auto source = checked_gltf_source(hooks, scene_dir, p.source_path);
    if (!source) return std::unexpected(source.error());
    auto target = checked_path(hooks, scene_dir, p.out_path, {".gltf", ".glb"}, "out_path");
    if (!target) return std::unexpected(target.error());
    std::error_code ec;
    if (fs::equivalent(*target, *source, ec)) {
        return make_error(ErrorCode::InvalidArgument, "out_path must differ from source_path (the source is never modified).");
    }
    if (!p.overwrite && fs::exists(*target, ec)) {
        return make_error(ErrorCode::AlreadyExists, "out_path exists (set overwrite to replace it): " + p.out_path);
    }
    auto mesh = animation::load_gltf_static_mesh(to_utf8(*source));
    if (!mesh) return std::unexpected(mesh.error());
    animation::AutoRigOptions opt{.voxel_resolution = p.voxel_resolution, .landmarks = p.landmarks, .forward = p.forward};
    auto rig = animation::auto_rig_humanoid(mesh->positions, mesh->indices, opt);
    if (!rig) return std::unexpected(rig.error());
    animation::SkinBindStats stats;
    auto bound = animation::bind_skin(mesh->positions, mesh->normals, mesh->indices, animation::bind_bones(*rig),
                                      {.method = p.bind_method, .voxel_resolution = p.voxel_resolution}, &stats);
    if (!bound) return std::unexpected(bound.error());
    std::vector<animation::ClipDesc> clips;
    if (!p.clip_source.empty()) {
        auto clip_path = checked_gltf_source(hooks, scene_dir, p.clip_source);
        if (!clip_path) return std::unexpected(clip_path.error());
        auto src = animation::load_gltf_rig(to_utf8(*clip_path), {.load_meshes = false});
        if (!src) return std::unexpected(src.error());
        if (p.clip_index >= src->clips.size()) {
            return make_error(ErrorCode::NotFound, "clip_source has no clip #" + std::to_string(p.clip_index));
        }
        auto walk = animation::retarget_clip_by_name(src->skin.joints, src->clips[p.clip_index], rig->joints);
        if (!walk) return std::unexpected(walk.error());
        clips.push_back(std::move(*walk));
    }
    RigAutoResponse resp{.vertex_count = static_cast<u32>(bound->positions.size()),
                         .height = qa_gate::round4(rig->height),
                         .voxel_size = qa_gate::round4(rig->voxel_size),
                         .symmetry_score = qa_gate::round4(rig->symmetry_score),
                         .landmarks_applied = rig->landmarks_applied,
                         .bind_method = stats.method,
                         .bind_fallback_vertices = stats.fallback_vertices,
                         .clips = static_cast<u32>(clips.size()),
                         .notes = rig->notes};
    for (usize i = 0; i < rig->joints.size(); ++i) {
        const Vec3 q = rig->positions[i];
        resp.joints.push_back({rig->joints[i].name, {qa_gate::round4(q.x), qa_gate::round4(q.y), qa_gate::round4(q.z)}});
    }
    if (p.qa) {
        auto r = animation::analyze_rig(rig->joints, rig->inverse_bind, *bound);
        if (!r) return std::unexpected(r.error());
        resp.qa = RigAutoQa{.passed = r->passed,
                            .max_twist_volume_loss = qa_gate::round4(r->max_twist_volume_loss),
                            .max_drag_m = qa_gate::round4(r->max_drag_m),
                            .max_spike = qa_gate::round4(r->max_spike),
                            .issue_count = static_cast<u32>(r->issues.size())};
    }
    animation::GltfRigExport ex{.name = to_utf8(target->stem()), .joints = rig->joints, .inverse_bind = rig->inverse_bind,
                                .mesh = std::move(*bound), .clips = std::move(clips), .generator = "YunReal rig.auto"};
    auto bytes = animation::encode_gltf_rig(ex, has_suffix(*target, {".glb"}));
    if (!bytes) return std::unexpected(bytes.error());
    fs::create_directories(target->parent_path(), ec);
    if (ec) return make_error(ErrorCode::IoError, "Failed to create folder for: " + p.out_path, ec.message());
    if (auto w = write_file_atomic(*target, [&](std::ostream& out) { out.write(bytes->data(), static_cast<std::streamsize>(bytes->size())); });
        !w) {
        return std::unexpected(w.error());
    }
    resp.out_path = stored_form(p.out_path, *target, scene_dir);
    resp.elapsed_ms = qa_gate::round4(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count());
    return to_json(resp);
}

} // namespace

void register_rig_auto_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks, std::function<std::filesystem::path()> scene_dir) {
    registry.register_tool(
        McpToolInfo{
            .name = "rig.auto",
            .description = "Humanoid auto rig of a static T / A pose .gltf / .glb (Y up, feet on the ground): builds the "
                           "19-joint skeleton (pelvis, spine, chest, neck, head, thigh/shin/foot/toe_l/r, upperarm/forearm/"
                           "hand_l/r) from the voxel symmetry plane and centre lines, binds skin weights through the mesh "
                           "interior (bind_method geodesic | euclidean), optionally retargets clip_source's clip by joint "
                           "name, writes a skinned glTF to out_path and reports its rig.qa summary. Landmarks "
                           "({role, position}) override joints. The source is never modified.",
            .input_schema_json =
                R"({"type":"object","properties":{"source_path":{"type":"string"},"out_path":{"type":"string"},"overwrite":{"type":"boolean","default":false},"voxel_resolution":{"type":"integer","default":128,"minimum":32,"maximum":256},"bind_method":{"type":"string","enum":["geodesic","euclidean"],"default":"geodesic"},"landmarks":{"type":"array","maxItems":19,"items":{"type":"object","properties":{"role":{"type":"string"},"position":{"type":"array","items":{"type":"number"}}},"required":["role","position"]}},"forward":{"type":"array","items":{"type":"number"}},"clip_source":{"type":"string"},"clip_index":{"type":"integer","default":0},"qa":{"type":"boolean","default":true}},"required":["source_path","out_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (auto r = check_request(params_json); !r) return std::unexpected(r.error());
            auto p = parse_params<RigAutoParams>(params_json, "rig.auto");
            if (!p) return std::unexpected(p.error());
            return run_rig_auto(hooks, scene_dir(), *p);
        });
}

} // namespace yr::ai_bridge::rig_tools_detail
