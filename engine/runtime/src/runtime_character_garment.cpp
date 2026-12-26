// Phase I-1b: sewn garments (pack:garment) of a SkinnedCharacter in the main frame. A character with a
// non-empty `garments` list gets one sewn garment (all layers solved together, built once per asset and
// list, counted in load_ms) that steps on every frame the pose moves; the refined display mesh replaces
// the rest vertices of a CharacterSkinning instance, so the G-Buffer, CSM, motion vectors and BLAS refit
// treat it as any skinned mesh. Characters without the field never reach this file.

#include "runtime_character_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

using namespace character_detail;

namespace {

using Clock = std::chrono::steady_clock;

constexpr usize kMaxGarmentLayers = 4;
constexpr f32 kFrameDt = 1.0f / 60.0f;
constexpr f32 kMaxStepDt = 0.05f;    ///< longer steps (MCP sim.step, a hitch) restart from the drape
constexpr f32 kMaxJointStep = 0.25f; ///< metres a joint may move in one step before the same happens
constexpr u32 kSettleSteps = 30;
constexpr u32 kPoseSteps = 45; ///< fitted garments (Phase J-3b): steps from the rest pose into a pose they restart in

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] std::vector<std::string> split_list(const std::string& list) {
    std::vector<std::string> out;
    for (usize at = 0; at <= list.size();) {
        const usize end = (std::min)(list.find(',', at), list.size());
        const usize a = list.find_first_not_of(" \t", at), b = list.find_last_not_of(" \t", end == 0 ? 0 : end - 1);
        if (a != std::string::npos && a < end && b != std::string::npos && b >= a) out.push_back(list.substr(a, b - a + 1));
        at = end + 1;
    }
    return out;
}

/// Phase J-3b: walks the drape from the rest pose into `f`. Snapped onto a bent knee the cloth starts behind the
/// skin and stays there; carried along, it stays outside. Linear blends keep the joints of the body closed.
void pose_from_rest(animation::GarmentSolver& solver, const animation::GarmentFrame& f, std::span<const Vec3> rest_surface) {
    std::vector<Mat4> palette(f.palette.size(), Mat4(1.0f));
    std::vector<Vec3> surface(f.body_positions.size() == rest_surface.size() ? rest_surface.size() : 0);
    animation::GarmentFrame at = f;
    at.palette = palette;
    solver.reset({.palette = palette, .model = f.model, .root_world = f.root_world, .wind_world = f.wind_world, .dt = f.dt});
    for (u32 s = 1; s <= kPoseSteps; ++s) {
        const f32 t = glm::smoothstep(0.0f, 1.0f, static_cast<f32>(s) / static_cast<f32>(kPoseSteps));
        for (usize j = 0; j < palette.size(); ++j) palette[j] = Mat4(1.0f) * (1.0f - t) + f.palette[j] * t;
        for (usize v = 0; v < surface.size(); ++v) surface[v] = glm::mix(rest_surface[v], f.body_positions[v], t);
        at.body_positions = surface;
        solver.step(at);
    }
}

/// Largest distance any skinned point near the body moves between two palettes (origin and a point 1 m up).
[[nodiscard]] f32 palette_motion(std::span<const Mat4> a, std::span<const Mat4> b) {
    f32 d = 0.0f;
    for (usize j = 0; j < a.size(); ++j) {
        for (const Vec4& p : {Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4(0.3f, 1.0f, 0.0f, 1.0f)}) d = (std::max)(d, glm::length(Vec3((a[j] - b[j]) * p)));
    }
    return d;
}

} // namespace

Result<std::shared_ptr<const EngineRuntime::Impl::CharacterRuntime::GarmentSet>> EngineRuntime::Impl::CharacterRuntime::garment_set(
    const std::filesystem::path& scene_dir, const std::string& list, const Asset& a) {
    const std::string key = a.asset->path + "|" + key_of(scene_dir) + "|" + list;
    if (const auto it = garment_sets.find(key); it != garment_sets.end()) return it->second;
    const auto l0 = Clock::now();
    const auto build = [&]() -> Result<std::shared_ptr<const GarmentSet>> {
        const auto files = split_list(list);
        if (files.empty() || files.size() > kMaxGarmentLayers) {
            return make_error(ErrorCode::InvalidArgument, "SkinnedCharacter.garments must list 1 to 4 files.", list);
        }
        std::vector<animation::SewnPattern> patterns;
        for (const auto& f : files) {
            std::ifstream in(detail::resolve_scene_asset_path(scene_dir, f), std::ios::binary);
            if (!in) return make_error(ErrorCode::NotFound, "Garment file not found.", f);
            auto p = animation::parse_sewn_pattern(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
            if (!p) return std::unexpected(p.error());
            patterns.push_back(std::move(*p));
        }
        auto sewn = animation::build_sewn_garment(a.asset->crig, a.asset->rig.meshes.front(), patterns);
        if (!sewn) return std::unexpected(sewn.error());
        auto set = std::make_shared<GarmentSet>();
        set->sewn = std::move(*sewn);
        for (usize k = 0; k < patterns.size(); ++k) {
            const animation::SewnDisplay& d = set->sewn.display[k];
            render::CharacterSkinMesh m;
            for (const u32 p : d.point_of) {
                Vec3 at(0.0f);
                for (u32 q = d.point_first[p]; q < d.point_first[p + 1]; ++q) at += set->sewn.desc.layers[k].bind[d.point_node[q]] * d.point_weight[q];
                m.positions.push_back(at);
            }
            m.normals.assign(m.positions.size(), Vec3(0.0f, 1.0f, 0.0f)); // replaced before the first draw
            m.joints.assign(m.positions.size(), {0, 0, 0, 0});
            m.weights.assign(m.positions.size(), Vec4(1.0f, 0.0f, 0.0f, 0.0f));
            m.uvs = d.uvs;
            m.indices = d.indices;
            auto id = skinning.add_mesh(m, 1u);
            if (!id) return std::unexpected(id.error());
            set->mesh.push_back(*id);
            set->material.push_back(patterns[k].material);
        }
        return set;
    };
    auto r = build();
    load_ms += ms_since(l0);
    return garment_sets.emplace(key, std::move(r)).first->second; // a failure is remembered, not retried every frame
}

void EngineRuntime::Impl::CharacterRuntime::drop_garments(Instance& inst) {
    if (!inst.garments) return;
    for (const auto& l : inst.garments->layers) skinning.remove_instance(l.skin);
    inst.garments.reset();
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_garments(Instance& inst, const std::string& list, const Asset& a,
                                                                    const std::filesystem::path& scene_dir, f32 dt, const Mat4& model,
                                                                    std::span<const Mat4> palette) {
    if (inst.garments && inst.garments->list != list) drop_garments(inst);
    if (list.empty()) return {};
    const bool fresh = !inst.garments;
    if (fresh) {
        auto set = garment_set(scene_dir, list, a);
        if (!set) return std::unexpected(set.error());
        auto g = std::make_unique<Garments>();
        g->list = list;
        g->set = *set;
        for (usize k = 0; k < g->set->mesh.size(); ++k) {
            auto s = skinning.add_instance(g->set->mesh[k]);
            if (!s) {
                for (const auto& l : g->layers) skinning.remove_instance(l.skin);
                return std::unexpected(s.error());
            }
            g->layers.push_back({.skin = *s, .frame = {}});
        }
        g->solver = animation::make_xpbd_garment(g->set->sewn.desc);
        inst.garments = std::move(g);
    }
    Garments& g = *inst.garments;
    const auto t0 = Clock::now();
    const f32 moved = fresh ? 0.0f : palette_motion(palette, g.palette);
    if (!fresh && dt <= 0.0f && moved < 1e-5f) return {}; // paused: the cloth holds with the pose
    animation::GarmentFrame f{.palette = palette, .model = {}, .root_world = model, .wind_world = Vec3(0.0f), .dt = dt > 0.0f ? dt : kFrameDt};
    if (inst.correctives) f.body_positions = inst.correctives->positions; // the cloth lies on the skin that is drawn
    if (fresh || dt > kMaxStepDt || moved > kMaxJointStep || glm::length(Vec3(model[3] - g.root[3])) > kMaxJointStep) {
        // First frame, a long step or a teleport: put the draped shape on the new pose and let it settle there.
        f.dt = kFrameDt;
        const bool fitted = std::ranges::any_of(g.set->sewn.let_out, [](f32 grown) { return grown > 0.0f; });
        if (fitted && (fresh || moved > kMaxJointStep)) {
            pose_from_rest(*g.solver, f, g.set->sewn.desc.body->positions);
        } else {
            g.solver->reset(f);
        }
        for (u32 s = 0; s < kSettleSteps; ++s) g.last = g.solver->step(f);
        ++g.resets;
    } else {
        g.last = g.solver->step(f);
    }
    g.palette.assign(palette.begin(), palette.end());
    g.root = model;
    for (usize k = 0; k < g.layers.size(); ++k) {
        auto& l = g.layers[k];
        animation::update_sewn_display(g.set->sewn.display[k], *g.solver, static_cast<u32>(k), l.frame);
        if (auto r = skinning.set_deformed_vertices(l.skin, l.frame.positions, l.frame.normals, l.frame.tangents); !r) return r;
    }
    g.update_ms = ms_since(t0);
    g.updated_frame = frame;
    garment_ms += g.update_ms;
    return {};
}

void EngineRuntime::Impl::CharacterRuntime::emit_garments(const Instance& inst, const std::filesystem::path& scene_dir,
                                                          const std::array<f32, 16>& model, const std::array<f32, 16>& prev_model,
                                                          bool ray_traced, std::vector<render::PbrDrawItem>& draws,
                                                          std::vector<render::RtDrawItem>* rt) const {
    const Garments& g = *inst.garments;
    for (usize k = 0; k < g.layers.size(); ++k) {
        const render::CharacterSkinView v = skinning.view(g.layers[k].skin);
        render::PbrMaterialData mat{};
        mat.base_color_factor = {0.6f, 0.6f, 0.6f, 1.0f};
        mat.roughness_factor = 0.85f;
        mat.metallic_factor = 0.0f;
        if (!g.set->material[k].empty()) detail::apply_material_file(scene_dir, g.set->material[k], mat);
        mat.double_sided = true;
        render::PbrDrawItem d{.model_matrix = model,
                              .prev_model_matrix = prev_model,
                              .vertex_buffer = v.vertex_buffer,
                              .index_buffer = v.index_buffer,
                              .index_count = v.index_count,
                              .material = mat};
        d.deform.prev_positions = v.prev_positions;
        d.deform.shadow_range = {0u, v.index_count};
        draws.push_back(std::move(d));
        if (rt && ray_traced && rt_mode != "off") {
            rt->push_back(render::RtDrawItem{
                .vertex_buffer = v.vertex_buffer,
                .index_buffer = v.index_buffer,
                .vertex_count = v.vertex_count,
                .vertex_stride_bytes = sizeof(asset::Vertex),
                .index_count = v.index_count,
                .model_matrix = model,
                .base_color = mat.base_color_factor,
                .emissive = {},
                .roughness = mat.roughness_factor,
                .metallic = mat.metallic_factor,
                .update = g.updated_frame != frame ? render::RtGeometryUpdate::Static
                          : rt_mode == "rebuild"   ? render::RtGeometryUpdate::Rebuild
                                                   : render::RtGeometryUpdate::Refit,
            });
        }
    }
}

#endif

} // namespace yr::runtime
