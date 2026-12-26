// Phase J-1: strand hair of a SkinnedCharacter in the main frame. A character with a non-empty `hair` field
// gets a groom grown once per (character, recipe) and rigid to its head joint: render::HairStrands draws the
// strands before TAA, a coarse ribbon mesh casts the sun shadow. Characters without the field never reach
// this file: no pipeline, buffer or pass exists then.

#include "runtime_character_state.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <fstream>
#include <iterator>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

using namespace character_detail;

namespace {
using Clock = std::chrono::steady_clock;
constexpr usize kMaxRecipeBytes = 64 * 1024;
} // namespace

Result<std::shared_ptr<const EngineRuntime::Impl::CharacterRuntime::HairSet>> EngineRuntime::Impl::CharacterRuntime::hair_set(
    const std::filesystem::path& scene_dir, const std::string& source, const Asset& a) {
    std::filesystem::path file;
    if (source == "auto") {
        const auto& own = a.asset->crig.desc().hair;
        if (!own) return make_error(ErrorCode::NotFound, "SkinnedCharacter.hair is \"auto\" but the character has no hair recipe.", a.asset->path);
        file = from_utf8(a.asset->path).parent_path() / from_utf8(*own);
    } else {
        file = detail::resolve_scene_asset_path(scene_dir, source);
    }
    const std::string key = a.asset->path + "|" + key_of(file);
    if (const auto it = hair_sets.find(key); it != hair_sets.end()) {
        if (auto live = it->second.lock()) return live;
    }
    const auto t0 = Clock::now();
    std::ifstream in(file, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Hair recipe not found.", key_of(file));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.size() > kMaxRecipeBytes) return make_error(ErrorCode::InvalidArgument, "Hair recipe is larger than 64 KB.", key_of(file));
    auto recipe = animation::parse_hair_recipe(text);
    if (!recipe) return std::unexpected(recipe.error());
    auto groom = animation::build_hair_groom(a.asset->crig.joints(), a.asset->crig.inverse_bind(), a.asset->rig.meshes.front(), *recipe);
    if (!groom) return std::unexpected(groom.error());
    auto set = std::make_shared<HairSet>();
    set->groom = std::move(*groom);
    for (u32 j = 0; j < a.asset->crig.joint_count(); ++j) {
        if (a.asset->crig.joints()[j].name == set->groom.joint) set->joint = j;
    }
    load_ms += std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    std::shared_ptr<const HairSet> done = std::move(set);
    hair_sets[key] = done;
    return done;
}

void EngineRuntime::Impl::CharacterRuntime::drop_hair(Instance& inst) {
    if (!inst.hair) return;
    if (inst.hair->gpu != 0) hair.remove_groom(*device, inst.hair->gpu);
    for (auto* b : {&inst.hair->shadow_vb, &inst.hair->shadow_ib}) {
        if (b->is_valid()) device->destroy_buffer(*b);
    }
    inst.hair.reset();
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_hair(Instance& inst, const std::string& want, const Asset& a,
                                                                const std::filesystem::path& scene_dir, std::span<const Mat4> palette) {
    if (inst.hair && inst.hair->source != want) drop_hair(inst);
    if (want.empty()) return {};
    if (inst.hair) {
        if (inst.hair->set) inst.hair->pose = palette[inst.hair->set->joint];
        return {};
    }
    inst.hair = std::make_unique<Hair>(); // kept on failure: not retried every frame
    Hair& h = *inst.hair;
    h.source = want;
    auto set = hair_set(scene_dir, want, a);
    if (!set) return std::unexpected(set.error());
    const auto t0 = Clock::now();
    const animation::HairGroom& g = (*set)->groom;
    render::HairStrandsMesh m{.points = g.points,
                              .positions = g.positions,
                              .strands = {},
                              .diameter_m = g.look.diameter_mm * 1e-3f,
                              .tip_taper = g.look.tip_taper,
                              .roughness = g.look.roughness,
                              .specular = g.look.specular,
                              .tip_lighten = g.look.tip_lighten,
                              .volume_origin = g.volume.origin,
                              .volume_cell_m = g.volume.cell_m,
                              .volume_size = g.volume.size,
                              .density = g.volume.density,
                              .visibility = g.volume.visibility,
                              .solid = animation::kHairSolid,
                              .min_width_px = g.performance.min_width_px,
                              .dual_scattering = g.performance.dual_scattering,
                              .opacity_map = g.performance.opacity_map};
    m.strands.reserve(g.strands.size());
    for (const auto& s : g.strands) m.strands.push_back({s.color[0], s.color[1], s.color[2], s.width_scale});
    auto gpu = hair.add_groom(*device, m);
    if (!gpu) return std::unexpected(gpu.error());
    h.gpu = *gpu;

    const animation::HairShadowProxy proxy = animation::make_hair_shadow_proxy(g);
    std::vector<asset::Vertex> vertices(proxy.positions.size());
    for (usize i = 0; i < vertices.size(); ++i) vertices[i].position = {proxy.positions[i].x, proxy.positions[i].y, proxy.positions[i].z};
    std::vector<u32> indices(3u, 0u); // the G-Buffer gets this one empty triangle, the cascades the ribbons
    indices.insert(indices.end(), proxy.indices.begin(), proxy.indices.end());
    h.shadow_indices = static_cast<u32>(proxy.indices.size());
    const auto upload = [&](rhi::BufferHandle& out, const void* data, usize bytes, bool index) -> Result<void> {
        auto b = device->create_buffer({.size_bytes = bytes, .vertex_buffer = !index, .index_buffer = index, .debug_name = "hair_shadow_proxy"});
        if (!b) return std::unexpected(b.error());
        out = *b;
        return device->upload_buffer(out, {static_cast<const u8*>(data), bytes});
    };
    if (auto r = upload(h.shadow_vb, vertices.data(), vertices.size() * sizeof(asset::Vertex), false); !r) return r;
    if (auto r = upload(h.shadow_ib, indices.data(), indices.size() * sizeof(u32), true); !r) return r;
    h.set = std::move(*set);
    h.pose = palette[h.set->joint];
    load_ms += std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    return {};
}

void EngineRuntime::Impl::CharacterRuntime::emit_hair(Instance& inst, const Mat4& model, std::vector<render::PbrDrawItem>& draws) {
    Hair& h = *inst.hair;
    if (!h.set) return;
    const Mat4 head = model * h.pose;
    const Mat4 prev = h.has_prev ? h.prev_head : head;
    h.prev_head = head;
    h.has_prev = true;
    hair_draws.push_back({.groom = h.gpu, .head = head, .prev_head = prev});
    render::PbrMaterialData mat{};
    mat.metallic_factor = 0.0f;
    mat.double_sided = true;
    render::PbrDrawItem d{.model_matrix = to_arr(head),
                          .prev_model_matrix = to_arr(prev),
                          .vertex_buffer = h.shadow_vb,
                          .index_buffer = h.shadow_ib,
                          .index_count = 3u,
                          .material = mat};
    d.deform.shadow_range = {3u, h.shadow_indices};
    draws.push_back(std::move(d));
}

Result<void> EngineRuntime::Impl::register_hair_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                       const render::PbrLightData& lights) {
    if (!characters || characters->hair_draws.empty()) return {};
    auto r = characters->hair.register_with_rdg(graph, camera, lights, characters->hair_draws, [this]() -> render::HairSunShadow {
        const auto s = pbr_pipeline.last_sun_shadow();
        return {.csm = s.csm, .texel = s.texel, .prefilter_max_mip = s.prefilter_max_mip, .ibl = pbr_pipeline.current_ibl()};
    });
    if (!r) return std::unexpected(r.error());
    return {};
}

#else

Result<void> EngineRuntime::Impl::register_hair_passes(render::RenderGraph&, const render::PbrCameraData&, const render::PbrLightData&) {
    return {};
}

#endif

} // namespace yr::runtime
