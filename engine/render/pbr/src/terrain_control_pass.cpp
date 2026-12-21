// Item 213 (Phase E3): Terrain3D-style control-map variant of the clipmap terrain G-Buffer pass.
// The fragment shaders are terrain_gbuffer.slang compiled with YR_TERRAIN_CONTROL (bindings 14-15),
// created on first use, so terrains without a control map never pay for them and render unchanged.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <string>

namespace yr::render {

namespace {

using BK = rhi::BindingKind;

/// Must match cbuffer TerrainControlConstants in shaders/pbr/terrain_material.slang.
struct alignas(16) TerrainControlConstantsGpu {
    std::array<f32, PbrTerrainData::kMaxControlLayers> tiling{};
    std::array<f32, 4> params{};
};
static_assert(sizeof(TerrainControlConstantsGpu) == 144);

[[nodiscard]] rhi::ResourceBindingDesc bind(u32 binding, BK kind) noexcept {
    return {.set = 0, .binding = binding, .is_texture = kind == BK::TextureSrv, .kind = kind};
}

} // namespace

bool PbrPipeline::Impl::ensure_terrain_control(rhi::IRhiDevice& device) {
    auto& t = terrain;
    if (t.control_pso[0].is_valid()) return true;
    if (t.control_failed) return false;
    const auto fail = [&](const Error& e) {
        destroy_terrain_control(device);
        t.control_failed = true;
        log_warn("Terrain control map disabled: pipeline initialization failed (" + describe(e) + ")");
        return false;
    };
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return fail(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return fail(compiler.error());
    static constexpr const char* kEntries[] = {"fs_main", "fs_main_legacy", "fs_main_holes", "fs_main_legacy_holes"};
    for (u32 i = 0; i < 4u; ++i) {
        auto sh = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "terrain_gbuffer.slang", kEntries[i],
                                                 rhi::ShaderStage::Fragment,
                                                 std::string("pbr_terrain_control_") + kEntries[i], desc.reversed_z,
                                                 {"YR_TERRAIN_CONTROL"});
        if (!sh) return fail(sh.error());
        t.control_fs[i] = *sh;
    }
    // Same layout as init_terrain's G-Buffer pipelines plus the control map (14) and its constants (15).
    std::vector<rhi::ResourceBindingDesc> bindings = {bind(0, BK::ConstantBuffer), bind(1, BK::TextureSrv),
                                                      bind(2, BK::StorageBufferSrv)};
    for (u32 b = 3; b <= 8; ++b) bindings.push_back(bind(b, BK::TextureSrv));
    bindings.push_back(bind(9, BK::Sampler));
    bindings.push_back(bind(10, BK::Sampler));
    for (u32 b = 11; b <= 14; ++b) bindings.push_back(bind(b, BK::TextureSrv));
    bindings.push_back(bind(15, BK::ConstantBuffer));
    const std::vector<rhi::VertexAttribute> grid_attr = {
        {.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT, .offset_bytes = 0, .buffer_slot = 0}};
    const std::vector<rhi::Format> legacy = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT,
                                             rhi::Format::RGBA8_UNORM, rhi::Format::RG16_FLOAT};
    std::vector<rhi::Format> full = legacy;
    full.push_back(rhi::Format::RGBA16_FLOAT);
    for (u32 i = 0; i < 4u; ++i) {
        const bool emissive = (i & 1u) == 0u;
        auto p = device.create_graphics_pipeline({
            .vertex_shader = t.vs,
            .fragment_shader = t.control_fs[i],
            .vertex_attributes = grid_attr,
            .bindings = bindings,
            .vertex_stride_bytes = sizeof(f32) * 2u,
            .color_formats = emissive ? full : legacy,
            .depth_format = rhi::Format::D32_FLOAT,
            .cull_back = false,
            .debug_name = std::string("pbr_terrain_control_pso_") + std::to_string(i),
            .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
        });
        if (!p) return fail(p.error());
        t.control_pso[i] = *p;
    }
    return true;
}

void PbrPipeline::Impl::destroy_terrain_control(rhi::IRhiDevice& device) {
    auto& t = terrain;
    for (auto& p : t.control_pso) {
        if (p.is_valid()) device.destroy_pipeline(p);
        p = {};
    }
    for (auto& s : t.control_fs) {
        if (s.is_valid()) device.destroy_shader(s);
        s = {};
    }
}

Result<bool> PbrPipeline::Impl::bind_terrain_control(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                     const PbrTerrainData& t, bool emissive, bool rect_holes) {
    if (!t.control_map.is_valid() || !ensure_terrain_control(device)) return false;
    const bool has_layers =
        t.layer_albedo_height.is_valid() && t.layer_normal.is_valid() && t.layer_orm.is_valid();
    TerrainControlConstantsGpu c{};
    std::copy(t.control_tiling_m.begin(), t.control_tiling_m.end(), c.tiling.begin());
    c.params = {static_cast<f32>(has_layers ? std::min(t.layer_count, PbrTerrainData::kMaxControlLayers) : 0u),
                t.control_holes ? 1.0f : 0.0f, 0.0f, 0.0f};
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    const bool holes = rect_holes || t.control_holes;
    cmd_list.set_pipeline(terrain.control_pso[(holes ? 2u : 0u) + (emissive ? 0u : 1u)]);
    cmd_list.set_texture(0, 14, t.control_map);
    cmd_list.set_uniform_buffer(0, 15, cb->buffer, cb->offset_bytes, cb->size_bytes);
    return true;
}

} // namespace yr::render
