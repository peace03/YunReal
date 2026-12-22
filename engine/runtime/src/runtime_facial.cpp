// Item 221 (Phase F2-a): facial animation of skinned characters. A character gets a FacialPlayer
// only when facial.play / facial.set names it; the first call builds the procedural ARKit-52 face
// shapes of its asset (counted in load_ms). Every skinned frame the player's 52 weights morph the
// face union vertices in bind space, skin_morph_offsets rotates the deltas by the vertex's LBS blend
// (exactly morph-before-skinning) and the model-space offsets go through the item 204 soft tissue
// embedding (CharacterSkinning::set_soft_embedding / set_soft_offsets): no shader or renderer
// change. Soft tissue on the same character owns that embedding (the face then stays neutral and
// facial.status reports blocked). facial.bake_lipsync is the offline phoneme -> viseme fallback.

#include "runtime_character_state.hpp"

#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/facial/viseme.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::runtime {


Result<std::filesystem::path> EngineRuntime::Impl::f2a_tool_path(const std::string& path) const {
    namespace fs = std::filesystem;
    if (path.empty()) return make_error(ErrorCode::InvalidArgument, "Empty path.");
    fs::path p = fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    if (p.is_relative()) p = (active_scene_dir.empty() ? fs::current_path() : active_scene_dir) / p;
    p = p.lexically_normal();
    std::vector<fs::path> roots = config.allowed_path_roots;
    if (roots.empty()) {
        roots = config.writable_roots;
        roots.push_back(fs::current_path());
        if (!active_scene_dir.empty()) roots.push_back(active_scene_dir);
    }
    for (const auto& r : roots) {
        std::error_code ec;
        const fs::path root = fs::absolute(r, ec).lexically_normal();
        const fs::path rel = p.lexically_relative(root);
        if (!ec && !rel.empty() && *rel.begin() != "..") return p;
    }
    return make_error(ErrorCode::InvalidArgument, "Path outside the allowed roots.", path);
}

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

} // namespace

void EngineRuntime::Impl::CharacterRuntime::build_face(Asset& a) {
    if (a.face_built) return;
    a.face_built = true;
    const auto t0 = Clock::now();
    const animation::GltfRig& rig = a.asset->rig;
    const i32 head = animation::find_joint(rig.skin.joints, "head");
    if (rig.meshes.empty() || head < 0 || static_cast<usize>(head) >= rig.skin.inverse_bind_matrices.size()) {
        a.face_error = "facial: the character has no skinned mesh or no 'head' joint";
        return;
    }
    const animation::SkinnedMeshData& mesh = rig.meshes.front();
    std::vector<f32> head_weight(mesh.positions.size(), 0.0f);
    for (usize v = 0; v < head_weight.size(); ++v) {
        for (u32 q = 0; q < 4; ++q) {
            if (mesh.joints[v][q] == static_cast<u32>(head)) head_weight[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
        }
    }
    facial::FaceBuildParams params;
    params.head_joint = Vec3(glm::inverse(rig.skin.inverse_bind_matrices[static_cast<usize>(head)])[3]);
    auto set = facial::build_arkit_face_shapes(mesh.positions, mesh.normals, mesh.indices, head_weight, params, &a.face_report);
    if (set) {
        a.face = std::make_shared<const facial::BlendshapeSet>(std::move(*set));
    } else {
        a.face_error = describe(set.error());
        spdlog::warn("Facial shapes disabled for {}: {}", a.asset->path, a.face_error);
    }
    load_ms += ms_since(t0);
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_facial(Instance& inst, Asset& a, f32 dt) {
    Facial& f = *inst.facial;
    auto t0 = Clock::now();
    f.player.update(dt);
    if (!inst.soft_key.empty()) { // soft tissue owns the embedding of this instance
        f.blocked = true;
        f.embedded = false;
        return {};
    }
    f.blocked = false;
    if (!a.face) return {};
    const facial::BlendshapeSet& set = *a.face;
    const usize n = set.union_vertices.size();
    if (!f.embedded) {
        std::vector<render::CharacterSoftEmbed> embed(n);
        for (usize k = 0; k < n; ++k) {
            embed[k].vertex = set.union_vertices[k];
            embed[k].nodes[0] = static_cast<u32>(k);
            embed[k].weights[0] = 1.0f;
        }
        const auto e0 = Clock::now();
        if (auto r = skinning.set_soft_embedding(inst.skin, embed, static_cast<u32>(n)); !r) return r;
        f.deltas.assign(n, Vec3(0.0f));
        f.offsets.assign(n, Vec4(0.0f));
        f.embedded = true;
        load_ms += ms_since(e0); // first call creates the embedding pipeline: a load, not a frame cost
        t0 += Clock::now() - e0;
    }
    f.applied_targets = facial::accumulate_blendshapes(set, f.player.weights(), f.deltas);
    const animation::SkinnedMeshData& mesh = a.asset->rig.meshes.front();
    facial::skin_morph_offsets(set.union_vertices, f.deltas, mesh.joints, mesh.weights, inst.anim->palette(), f.offsets);
    f32 mx = 0.0f;
    for (const Vec4& o : f.offsets) mx = (std::max)(mx, o.x * o.x + o.y * o.y + o.z * o.z);
    f.max_offset_m = std::sqrt(mx);
    if (auto r = skinning.set_soft_offsets(inst.skin, f.offsets); !r) return r;
    f.update_ms = ms_since(t0);
    f.update_ms_max = (std::max)(f.update_ms_max, f.update_ms);
    ++f.updates;
    facial_ms += f.update_ms;
    return {};
}


Result<u32> EngineRuntime::Impl::facial_play_clip(const std::string& entity, std::shared_ptr<const facial::FacialClip> clip,
                                                  const std::string& layer, f32 fade_in_s, f32 fade_out_s) {
    return facial_each(entity, true, [&](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
        f.player.play(layer, clip, {.fade_in_s = fade_in_s, .fade_out_s = fade_out_s, .mask = facial::ChannelMask::All});
    });
}

bool EngineRuntime::Impl::facial_layer_playing(const std::string& entity, const std::string& layer) const {
    if (!characters) return false;
    for (const auto& [id, inst] : characters->instances) {
        if (!inst.facial || (!entity.empty() && facial_label(world.raw(), id) != entity)) continue;
        return inst.facial->player.playing(layer);
    }
    return false;
}

#else

Result<u32> EngineRuntime::Impl::facial_play_clip(const std::string&, std::shared_ptr<const facial::FacialClip>,
                                                  const std::string&, f32, f32) {
    return make_error(ErrorCode::UnsupportedFeature, "facial needs the phase 3 subsystems.");
}
bool EngineRuntime::Impl::facial_layer_playing(const std::string&, const std::string&) const { return false; }

#endif

} // namespace yr::runtime
