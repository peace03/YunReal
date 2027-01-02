// ECR-G03 octahedral impostors: hemi-oct math (mirror of foliage_common.slang), impostor
// pipelines and the runtime bake (64-instance draw into 8x8 cells -> dilate -> mip chain).
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <string_view>

namespace yr::render {

namespace foliage {

Vec2 hemi_oct_encode(Vec3 dir) noexcept {
    const f32 s = std::abs(dir.x) + std::abs(dir.y) + std::abs(dir.z);
    const Vec3 p = s > 1e-6f ? dir / s : Vec3(0.0f, 1.0f, 0.0f);
    return Vec2(p.x + p.z, p.x - p.z) * 0.5f + 0.5f;
}

Vec3 hemi_oct_decode(Vec2 uv) noexcept {
    const Vec2 e = uv * 2.0f - 1.0f;
    const f32 px = (e.x + e.y) * 0.5f;
    const f32 pz = (e.x - e.y) * 0.5f;
    return glm::normalize(Vec3(px, 1.0f - std::abs(px) - std::abs(pz), pz));
}

Vec3 impostor_cell_direction(u32 x, u32 y) noexcept {
    const auto g = static_cast<f32>(kFoliageImpostorGrid);
    return hemi_oct_decode(Vec2((static_cast<f32>(x) + 0.5f) / g, (static_cast<f32>(y) + 0.5f) / g));
}

} // namespace foliage

namespace pbr_detail {

namespace {

using BK = rhi::BindingKind;

struct alignas(16) BakeConstantsGpu {
    std::array<f32, 4> bounds{};
    std::array<f32, 4> base_color{};
    std::array<f32, 4> params{};
    std::array<f32, 4> uv_matrix{1.0f, 0.0f, 0.0f, 1.0f}; // material UV transform
    std::array<f32, 4> uv_offset{};                       // xy: UV offset
};

struct alignas(16) PostConstantsGpu {
    std::array<u32, 4> dst_size{};
};

Result<void> export_impostor(rhi::IRhiDevice& device, const PbrFoliageImpostor& atlases, const FoliageBounds& bounds,
                             u32 grid, const std::filesystem::path& directory) {
    for (const auto& [texture, name] : {std::pair{atlases.albedo_alpha, "albedo.rgba8"},
                                        std::pair{atlases.normal_thickness, "surface.rgba16f"}}) {
        auto bytes = device.readback_texture(texture);
        if (!bytes) return std::unexpected(bytes.error());
        std::ofstream out(directory / name, std::ios::binary | std::ios::trunc);
        if (!out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size())).flush()) {
            return make_error(ErrorCode::IoError, std::string("Cannot export impostor atlas: ") + name);
        }
    }
    std::ofstream metadata(directory / "metadata.json", std::ios::binary | std::ios::trunc);
    metadata << std::format("{{\n  \"grid_size\": {},\n  \"cell_px\": {},\n  \"bounds_center\": [{}, {}, {}],\n"
                            "  \"bounds_radius\": {}\n}}\n",
                            grid, kFoliageImpostorCellPx, bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius);
    if (!metadata.flush()) return make_error(ErrorCode::IoError, "Cannot export impostor metadata.");
    return {};
}

} // namespace

Result<void> FoliagePassState::init_impostor(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                             const std::filesystem::path& shader_dir) {
    const char* pdo = std::getenv("YR_IMPOSTOR_PDO");
    const char* grid = std::getenv("YR_IMPOSTOR_GRID");
    impostor_pdo = pdo != nullptr && std::string_view(pdo) == "1";
    impostor_grid = impostor_pdo && grid != nullptr && std::string_view(grid) == "12" ? 12u : kFoliageImpostorGrid;
    std::vector<std::string> grid_defines;
    if (impostor_grid != kFoliageImpostorGrid) {
        grid_defines.push_back("YR_IMPOSTOR_GRID=" + std::to_string(impostor_grid));
    }
    auto surface_defines = grid_defines;
    if (impostor_pdo) surface_defines.push_back("YR_IMPOSTOR_PDO=1");
    struct Entry {
        const char* file;
        const char* entry;
        rhi::ShaderStage stage;
        bool shadow = false;
    };
    static constexpr Entry kEntries[] = {
        {"foliage_impostor.slang", "vs_main", rhi::ShaderStage::Vertex},
        {"foliage_impostor.slang", "fs_main", rhi::ShaderStage::Fragment},
        {"foliage_impostor.slang", "fs_main_legacy", rhi::ShaderStage::Fragment},
        {"foliage_impostor_bake.slang", "vs_bake", rhi::ShaderStage::Vertex},
        {"foliage_impostor_bake.slang", "fs_bake", rhi::ShaderStage::Fragment},
        {"foliage_impostor_bake.slang", "cs_dilate", rhi::ShaderStage::Compute},
        {"foliage_impostor_bake.slang", "cs_downsample", rhi::ShaderStage::Compute},
        {"foliage_impostor.slang", "vs_shadow", rhi::ShaderStage::Vertex, true},   // 7
        {"foliage_impostor.slang", "fs_shadow", rhi::ShaderStage::Fragment, true}, // 8
    };
    std::array<rhi::ShaderHandle, std::size(kEntries)> sh{};
    for (usize i = 0; i < sh.size(); ++i) {
        const Entry& e = kEntries[i];
        auto s = compile_pbr_shader(device, compiler, shader_dir, e.file, e.entry, e.stage,
                                    std::string("pbr_foliage_impostor_") + e.entry, reversed_z,
                                    e.shadow ? grid_defines : surface_defines);
        if (!s) return std::unexpected(s.error());
        shaders.push_back(*s); // destroy() frees them on failure too
        sh[i] = *s;
    }
    const auto depth_cmp = reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual;
    const std::vector<rhi::ResourceBindingDesc> raster = {
        foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::ConstantBuffer), foliage_bind(2, BK::StorageBufferSrv),
        foliage_bind(3, BK::StorageBufferSrv), foliage_bind(4, BK::TextureSrv), foliage_bind(5, BK::TextureSrv),
        foliage_bind(6, BK::TextureSrv), foliage_bind(7, BK::Sampler), foliage_bind(8, BK::StorageBufferSrv)};
    for (const bool emissive : {true, false}) {
        auto p = device.create_graphics_pipeline({.vertex_shader = sh[0], .fragment_shader = sh[emissive ? 1 : 2],
                                                  .bindings = raster,
                                                  .color_formats = foliage_gbuffer_formats(emissive),
                                                  .depth_format = rhi::Format::D32_FLOAT, .cull_back = false,
                                                  .debug_name = "pbr_foliage_impostor_pso", .depth_compare = depth_cmp});
        if (!p) return std::unexpected(p.error());
        (emissive ? impostor_pso : impostor_legacy_pso) = *p;
    }
    // CSM casters: depth only, standard Z and the same bias as the mesh casters (shadow_pso).
    auto shadow = device.create_graphics_pipeline(
        {.vertex_shader = sh[7], .fragment_shader = sh[8],
         .bindings = {foliage_bind(0, BK::ConstantBuffer), foliage_bind(1, BK::ConstantBuffer),
                      foliage_bind(2, BK::StorageBufferSrv), foliage_bind(3, BK::StorageBufferSrv),
                      foliage_bind(4, BK::TextureSrv), foliage_bind(7, BK::Sampler)},
         .color_formats = {}, .depth_format = rhi::Format::D32_FLOAT, .cull_back = false,
         .debug_name = "pbr_foliage_impostor_shadow_pso", .depth_compare = rhi::CompareOp::LessOrEqual,
         .depth_bias = 100, .slope_scaled_depth_bias = 1.5f});
    if (!shadow) return std::unexpected(shadow.error());
    impostor_shadow_pso = *shadow;
    auto bake = device.create_graphics_pipeline(
        {.vertex_shader = sh[3], .fragment_shader = sh[4], .vertex_attributes = foliage_vertex_attributes(false),
         .bindings = {foliage_bind(0, BK::ConstantBuffer), foliage_bind(4, BK::TextureSrv), foliage_bind(7, BK::Sampler)},
         .vertex_stride_bytes = sizeof(FoliageVertex),
         .color_formats = {rhi::Format::RGBA8_UNORM,
                           impostor_pdo ? rhi::Format::RGBA16_FLOAT : rhi::Format::RGBA8_UNORM},
         .depth_format = rhi::Format::D32_FLOAT,
         .cull_back = false, .debug_name = "pbr_foliage_impostor_bake_pso",
         .depth_compare = rhi::CompareOp::LessOrEqual}); // the bake uses standard Z
    if (!bake) return std::unexpected(bake.error());
    bake_pso = *bake;
    const std::vector<rhi::ResourceBindingDesc> post = {
        foliage_bind(8, BK::ConstantBuffer), foliage_bind(9, BK::TextureSrv), foliage_bind(10, BK::TextureSrv),
        foliage_bind(11, BK::TextureUav), foliage_bind(12, BK::TextureUav)};
    auto dilate = device.create_compute_pipeline({.compute_shader = sh[5], .bindings = post,
                                                  .debug_name = "pbr_foliage_impostor_dilate"});
    if (!dilate) return std::unexpected(dilate.error());
    cs_impostor_dilate = *dilate;
    auto down = device.create_compute_pipeline({.compute_shader = sh[6], .bindings = post,
                                                .debug_name = "pbr_foliage_impostor_downsample"});
    if (!down) return std::unexpected(down.error());
    cs_impostor_down = *down;
    return {};
}

Result<PbrFoliageImpostor> FoliagePassState::bake_impostor(FoliageContext& ctx, const PbrFoliageMesh& mesh,
                                                           const FoliageBounds& bounds) {
    if (!mesh.vertex_buffer.is_valid() || !mesh.index_buffer.is_valid() || mesh.parts.empty() ||
        !(bounds.radius > 0.0f) || !std::isfinite(bounds.radius)) {
        return make_error(ErrorCode::InvalidArgument, "Foliage impostor bake needs a mesh and a positive bounds radius.");
    }
    if (auto r = ensure_initialized(ctx.device, ctx.reversed_z); !r) return std::unexpected(r.error());
    rhi::IRhiDevice& device = ctx.device;
    const u32 atlas_size = impostor_grid * kFoliageImpostorCellPx;
    const auto geometry_format = impostor_pdo ? rhi::Format::RGBA16_FLOAT : rhi::Format::RGBA8_UNORM;
    const u32 mips = std::min(kFoliageImpostorMaxMips, compute_mip_levels(kFoliageImpostorCellPx));
    std::vector<rhi::TextureHandle> temps;
    const auto make = [&](rhi::Format f, u32 mip_levels, bool rt, bool uav, const char* name) -> Result<rhi::TextureHandle> {
        return device.create_texture({.width = atlas_size, .height = atlas_size, .mip_levels = mip_levels, .format = f,
                                      .render_target = rt, .uav = uav, .debug_name = name});
    };
    PbrFoliageImpostor out{};
    const auto cleanup = [&]() {
        device.wait_idle();
        for (auto t : temps) device.destroy_texture(t);
    };
    const auto fail = [&](const Error& e) -> Result<PbrFoliageImpostor> {
        cleanup();
        for (auto t : {out.albedo_alpha, out.normal_thickness}) {
            if (t.is_valid()) device.destroy_texture(t);
        }
        return std::unexpected(e);
    };
    auto albedo = make(rhi::Format::RGBA8_UNORM, mips, false, true, "pbr_foliage_impostor_albedo");
    if (!albedo) return fail(albedo.error());
    out.albedo_alpha = *albedo;
    auto normal = make(geometry_format, mips, false, true, "pbr_foliage_impostor_normal");
    if (!normal) return fail(normal.error());
    out.normal_thickness = *normal;
    for (const auto& [f, name] : {std::pair{rhi::Format::RGBA8_UNORM, "pbr_foliage_impostor_bake_albedo"},
                                  std::pair{geometry_format, "pbr_foliage_impostor_bake_normal"},
                                  std::pair{rhi::Format::D32_FLOAT, "pbr_foliage_impostor_bake_depth"}}) {
        auto t = make(f, 1u, true, false, name);
        if (!t) return fail(t.error());
        temps.push_back(*t);
    }
    auto cmd_res = device.create_command_list();
    if (!cmd_res) return fail(cmd_res.error());
    rhi::IRhiCommandList& cmd = **cmd_res;
    cmd.begin();
    cmd.begin_render_pass({.color_targets = {temps[0], temps[1]},
                           .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}},
                                            {.rgba = impostor_pdo ? std::array{0.0f, 0.0f, 0.0f, 0.5f}
                                                                 : std::array{0.5f, 1.0f, 0.5f, 0.0f}}},
                           .depth_target = temps[2], .clear_depth = true, .depth_clear_value = 1.0f,
                           .width = atlas_size, .height = atlas_size, .debug_name = "foliage_impostor_bake"});
    cmd.set_pipeline(bake_pso);
    for (const PbrFoliageMeshPart& part : mesh.parts) {
        const PbrMaterialData& m = part.material;
        const BakeConstantsGpu c{.bounds = {bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius},
                                 .base_color = m.base_color_factor,
                                 .params = {m.coverage_cutoff(), mesh.has_colors ? 1.0f : 0.0f, 0.0f, 0.0f},
                                 .uv_matrix = {m.uv_transform[0], m.uv_transform[1], m.uv_transform[2], m.uv_transform[3]},
                                 .uv_offset = {m.uv_transform[4], m.uv_transform[5], 0.0f, 0.0f}};
        auto cb = ctx.ubo.upload(device, as_bytes(c));
        if (!cb) {
            cmd.end_render_pass();
            cmd.end();
            return fail(cb.error());
        }
        cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        cmd.set_texture(0, 4, m.albedo_tex.is_valid() ? m.albedo_tex : ctx.white);
        cmd.set_sampler(0, 7, ctx.sampler);
        cmd.set_vertex_buffer(0, mesh.vertex_buffer, 0);
        cmd.set_index_buffer(mesh.index_buffer, 0, true);
        cmd.draw_indexed({.index_count = part.index_count,
                          .instance_count = impostor_grid * impostor_grid,
                          .first_index = part.first_index});
    }
    cmd.end_render_pass();
    for (u32 mip = 0; mip < mips; ++mip) {
        const u32 size = atlas_size >> mip;
        auto cb = ctx.ubo.upload(device, as_bytes(PostConstantsGpu{.dst_size = {size, size, kFoliageImpostorCellPx >> mip, 0u}}));
        if (!cb) {
            cmd.end();
            return fail(cb.error());
        }
        cmd.set_compute_pipeline(mip == 0u ? cs_impostor_dilate : cs_impostor_down);
        cmd.set_uniform_buffer(0, 8, cb->buffer, cb->offset_bytes, cb->size_bytes);
        if (mip == 0u) {
            cmd.set_texture(0, 9, temps[0]);
            cmd.set_texture(0, 10, temps[1]);
        } else {
            cmd.set_texture_subresource(0, 9, out.albedo_alpha, {.base_mip = mip - 1u, .mip_levels = 1});
            cmd.set_texture_subresource(0, 10, out.normal_thickness, {.base_mip = mip - 1u, .mip_levels = 1});
        }
        cmd.set_storage_texture(0, 11, out.albedo_alpha, mip);
        cmd.set_storage_texture(0, 12, out.normal_thickness, mip);
        cmd.dispatch((size + 7u) / 8u, (size + 7u) / 8u, 1u,
                     mip == 0u ? "foliage_impostor_dilate" : "foliage_impostor_downsample");
    }
    cmd.end();
    if (auto r = device.submit(cmd); !r) return fail(r.error());
    if (const char* dir = std::getenv("YR_IMPOSTOR_BAKE_DIR"); impostor_pdo && dir != nullptr && dir[0] != '\0') {
        const auto directory = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(dir)));
        if (auto r = export_impostor(device, out, bounds, impostor_grid, directory); !r) {
            return fail(r.error());
        }
    }
    cleanup();
    return out;
}

} // namespace pbr_detail

Result<PbrFoliageImpostor> PbrPipeline::bake_foliage_impostor(rhi::IRhiDevice& device, const PbrFoliageMesh& mesh,
                                                             const FoliageBounds& bounds) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PbrPipeline must be initialized before bake_foliage_impostor.");
    }
    auto ctx = impl_->foliage_context(device);
    return impl_->foliage.bake_impostor(ctx, mesh, bounds);
}

} // namespace yr::render
