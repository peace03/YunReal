#include "rt_lighting_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <vector>

namespace yr::render {

namespace {

struct PsoSpec {
    const char* file;
    const char* define; // nullptr = none
    const char* name;
    bool probe = false; ///< also built for the software trace (probe GI only)
};
constexpr PsoSpec kSpecs[rtl::kPsoCount] = {
    {"ddgi_trace.slang", nullptr, "rtl_ddgi_trace", true},
    {"ddgi_update.slang", nullptr, "rtl_ddgi_update_irr", true},
    {"ddgi_update.slang", "DDGI_DISTANCE", "rtl_ddgi_update_dist", true},
    {"ddgi_sample.slang", nullptr, "rtl_ddgi_sample", true},
    {"restir_cull.slang", nullptr, "rtl_restir_cull"},
    {"restir_initial.slang", nullptr, "rtl_restir_initial"},
    {"restir_spatial.slang", nullptr, "rtl_restir_spatial"},
    {"restir_shade.slang", nullptr, "rtl_restir_shade"},
    {"restir_denoise.slang", "RESTIR_TEMPORAL", "rtl_restir_temporal"},
    {"restir_denoise.slang", nullptr, "rtl_restir_atrous"},
    {"rtl_upsample.slang", nullptr, "rtl_upsample", true},
    {"hc_trace.slang", nullptr, "rtl_hc_trace"},
    {"hc_resolve.slang", nullptr, "rtl_hc_resolve"},
    {"hc_sample.slang", nullptr, "rtl_hc_sample"},
};

std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path find_shader_dir(std::filesystem::path base) {
    std::error_code ec;
    for (int i = 0; i < 8; ++i) {
        const auto candidate = base / "shaders" / "rt";
        if (std::filesystem::is_regular_file(candidate / "rtl_common.slang", ec)) {
            return candidate.lexically_normal();
        }
        if (!base.has_parent_path() || base.parent_path() == base) break;
        base = base.parent_path();
    }
    return {};
}

std::vector<rhi::ResourceBindingDesc> common_bindings(bool software) {
    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> b;
    auto add = [&](u32 binding, K kind) {
        const bool tex = kind == K::TextureSrv || kind == K::TextureUav;
        b.push_back({.set = 0, .binding = binding, .is_texture = tex, .kind = kind});
    };
    add(0, K::ConstantBuffer);
    for (u32 i = 1; i <= 5; ++i) add(i, K::TextureSrv);
    add(6, K::Sampler);
    add(7, K::Sampler);
    add(8, software ? K::StorageBufferSrv : K::AccelStruct);
    add(9, K::StorageBufferSrv);
    for (u32 i = 10; i <= 17; ++i) add(i, K::TextureSrv);
    add(18, K::StorageBufferSrv);
    add(19, K::StorageBufferSrv);
    add(20, K::StorageBufferSrv);
    add(21, K::TextureSrv);
    add(22, K::TextureSrv);
    add(23, K::StorageBufferSrv);
    add(24, K::TextureUav);
    add(25, K::TextureUav);
    add(26, K::StorageBufferUav);
    add(27, K::StorageBufferUav);
    if (software) {
        for (u32 i = 28; i <= 30; ++i) add(i, K::StorageBufferSrv);
    }
    return b;
}

template <typename H, typename F>
void destroy_handle(H& h, F&& fn) {
    if (h.is_valid()) fn(h);
    h = {};
}

} // namespace

namespace rtl {

std::array<i32, 3> cascade_base(const std::array<f32, 3>& camera, f32 spacing) noexcept {
    std::array<i32, 3> base{};
    for (u32 a = 0; a < 3; ++a) {
        const f32 cells = std::floor(camera[a] / spacing);
        const f32 clamped = std::clamp(cells, -1.0e8f, 1.0e8f);
        base[a] = static_cast<i32>(clamped) - static_cast<i32>(kGrid[a] / 2u);
    }
    return base;
}

} // namespace rtl

RtLightingPipeline::RtLightingPipeline() : impl_(std::make_unique<Impl>()) {}
RtLightingPipeline::~RtLightingPipeline() = default;
RtLightingPipeline::RtLightingPipeline(RtLightingPipeline&&) noexcept = default;
RtLightingPipeline& RtLightingPipeline::operator=(RtLightingPipeline&&) noexcept = default;

bool RtLightingPipeline::initialized() const noexcept { return impl_ && impl_->initialized; }
void RtLightingPipeline::set_terrain(std::optional<RtLightingTerrain> terrain) noexcept {
    impl_->terrain = std::move(terrain);
}
void RtLightingPipeline::set_environment(const IblResources& ibl) noexcept { impl_->environment = ibl; }
bool RtLightingPipeline::software_trace() const noexcept { return impl_ && impl_->software; }
void RtLightingPipeline::set_soft_scene(const SoftRayBuffers& scene) noexcept { impl_->soft = scene; }
RtLightingStats RtLightingPipeline::stats() const noexcept { return impl_->stats; }

Result<void> RtLightingPipeline::initialize(rhi::IRhiDevice& device, bool reversed_z, bool software_trace) {
    destroy(device);
    if (!software_trace && !device.capabilities().ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature, "RT lighting needs ray query.");
    }
    auto& s = *impl_;
    s.reversed_z = reversed_z;
    s.software = software_trace;
    std::filesystem::path dir;
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec); !ec) dir = find_shader_dir(cwd);
    if (dir.empty()) dir = find_shader_dir(yr::source_path(__FILE__).parent_path());
    if (dir.empty()) return make_error(ErrorCode::NotFound, "Unable to locate shaders/rt (rtl_common.slang).");
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    const auto bindings = common_bindings(software_trace);
    for (u32 i = 0; i < rtl::kPsoCount; ++i) {
        if (software_trace && !kSpecs[i].probe) continue;
        std::vector<std::string> defines;
        if (software_trace && i == rtl::kDdgiTrace) defines.emplace_back("YR_SW_TRACE");
        if (kSpecs[i].define) defines.emplace_back(kSpecs[i].define);
        if (reversed_z) defines.emplace_back("YR_REVERSED_Z");
        auto compiled = (*compiler)->compile({.source_path = to_utf8(dir / kSpecs[i].file),
                                              .entry_point = "cs_main",
                                              .target = asset::ShaderTarget::SpirV,
                                              .include_dirs = {to_utf8(dir)},
                                              .defines = std::move(defines),
                                              .debug_info = true});
        if (!compiled) {
            const auto err = compiled.error();
            destroy(device);
            return make_error(err.code, std::string(kSpecs[i].name) + ": " + err.message);
        }
        auto sh = device.create_shader({.stage = rhi::ShaderStage::Compute,
                                        .spirv = std::move(compiled->bytecode),
                                        .entry_point = "main",
                                        .debug_name = kSpecs[i].name});
        if (!sh) return std::unexpected(sh.error());
        s.shaders[i] = *sh;
        auto pso = device.create_compute_pipeline(
            {.compute_shader = *sh, .bindings = bindings, .debug_name = kSpecs[i].name});
        if (!pso) return std::unexpected(pso.error());
        s.psos[i] = *pso;
    }
    auto point = device.create_sampler({.min_filter = rhi::FilterMode::Nearest,
                                        .mag_filter = rhi::FilterMode::Nearest,
                                        .mip_filter = rhi::FilterMode::Nearest,
                                        .debug_name = "rtl_point"});
    if (!point) return std::unexpected(point.error());
    s.point_sampler = *point;
    auto linear = device.create_sampler({.debug_name = "rtl_linear"});
    if (!linear) return std::unexpected(linear.error());
    s.linear_sampler = *linear;
    auto tex = [&](rhi::TextureDesc d) -> Result<rhi::TextureHandle> { return device.create_texture(d); };
    auto t0 = tex({.format = rhi::Format::RGBA16_FLOAT, .debug_name = "rtl_fb_tex"});
    auto t1 = tex({.format = rhi::Format::R32_FLOAT, .debug_name = "rtl_fb_r32"});
    auto t2 = tex({.format = rhi::Format::RGBA8_UNORM, .debug_name = "rtl_fb_array", .array_size = 2});
    auto t3 = tex({.format = rhi::Format::RGBA16_FLOAT, .render_target = true, .debug_name = "rtl_fb_cube",
                   .array_size = 6, .is_cubemap = true});
    auto t4 = tex({.format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = "rtl_fb_uav"});
    if (!t0 || !t1 || !t2 || !t3 || !t4) return make_error(ErrorCode::Unknown, "RT lighting fallback textures failed.");
    s.fb_tex = *t0;
    s.fb_r32 = *t1;
    s.fb_array = *t2;
    s.fb_cube = *t3;
    s.fb_uav = *t4;
    auto fb = device.create_buffer({.size_bytes = 256, .storage_buffer = true, .debug_name = "rtl_fb_buffer"});
    if (!fb) return std::unexpected(fb.error());
    s.fb_buffer = *fb;
    if (auto r = s.ubo_arena.initialize(device, 64 * 1024, true, false, "rtl_ubo"); !r) return r;
    if (auto r = s.ssbo_arena.initialize(device, 64 * 1024, false, true, "rtl_lights"); !r) return r;
    s.initialized = true;
    return {};
}

void RtLightingPipeline::Impl::destroy_probe_targets(rhi::IRhiDevice& device) {
    auto dt = [&](rhi::TextureHandle h) { device.destroy_texture(h); };
    destroy_handle(irr_atlas, dt);
    destroy_handle(dist_atlas, dt);
    destroy_handle(rays, dt);
    destroy_handle(probe_lo, dt);
    destroy_handle(probe_out, dt);
    auto db = [&](rhi::BufferHandle h) { device.destroy_buffer(h); };
    destroy_handle(probe_state, db);
    destroy_handle(hc_keys, db);
    destroy_handle(hc_data, db);
}

void RtLightingPipeline::Impl::destroy_light_targets(rhi::IRhiDevice& device) {
    auto dt = [&](rhi::TextureHandle h) { device.destroy_texture(h); };
    auto db = [&](rhi::BufferHandle h) { device.destroy_buffer(h); };
    destroy_handle(tile_lights, db);
    destroy_handle(res_init, db);
    for (auto& b : res_final) destroy_handle(b, db);
    for (auto& t : geom) destroy_handle(t, dt);
    for (auto& t : hist) destroy_handle(t, dt);
    for (auto& t : scratch) destroy_handle(t, dt);
    destroy_handle(noisy, dt);
    destroy_handle(light_out, dt);
    tile_capacity = 0;
    light_history_valid = false;
}

Result<PbrExternalLighting> RtLightingPipeline::prepare(rhi::IRhiDevice& device, u32 width, u32 height,
                                                        const ProbeGiSettings& probe_gi,
                                                        const ManyLightsSettings& many_lights) {
    auto& s = *impl_;
    if (!s.initialized) return make_error(ErrorCode::InvalidArgument, "RtLightingPipeline is not initialized.");
    width = (std::max)(width, 1u);
    height = (std::max)(height, 1u);
    const bool resized = width != s.width || height != s.height;
    if (resized) {
        device.wait_idle();
        for (rhi::TextureHandle* t : {&s.probe_out, &s.probe_lo}) {
            if (t->is_valid()) device.destroy_texture(*t);
            *t = {};
        }
        s.destroy_light_targets(device);
        s.width = width;
        s.height = height;
        s.lo_width = (width + rtl::kLowResScale - 1u) / rtl::kLowResScale;
        s.lo_height = (height + rtl::kLowResScale - 1u) / rtl::kLowResScale;
    }
    s.probe_settings = probe_gi;
    s.light_settings = many_lights;
    if (s.software) { // the software path is the probe GI only
        s.probe_settings.method = ProbeGiMethod::Probes;
        s.light_settings.enabled = false;
    }
    auto make_tex = [&](rhi::TextureHandle& h, u32 w, u32 hgt, rhi::Format f, const char* name) -> Result<void> {
        if (h.is_valid()) return {};
        auto t = device.create_texture({.width = w, .height = hgt, .format = f, .uav = true, .debug_name = name});
        if (!t) return std::unexpected(t.error());
        h = *t;
        return {};
    };
    auto make_buf = [&](rhi::BufferHandle& h, u64 bytes, const char* name, bool zero) -> Result<void> {
        if (h.is_valid()) return {};
        auto b = device.create_buffer({.size_bytes = bytes, .storage_buffer = true, .debug_name = name});
        if (!b) return std::unexpected(b.error());
        h = *b;
        if (zero) {
            const std::vector<u8> zeros(static_cast<usize>(bytes), 0u);
            if (auto r = device.upload_buffer(h, zeros); !r) return r;
        }
        return {};
    };
    PbrExternalLighting out{};
    const ProbeGiMethod method = s.probe_settings.method;
    if (probe_gi.enabled && method != s.probe_settings_method) {
        device.wait_idle();
        s.destroy_probe_targets(device); // switching GI method: start from scratch
    }
    s.probe_settings_method = method;
    if (probe_gi.enabled && method == ProbeGiMethod::HashCache) {
        using F = rhi::Format;
        if (auto r = make_buf(s.hc_keys, u64{rtl::kHcCapacity} * 4u, "rtl_hc_keys", true); !r) return std::unexpected(r.error());
        if (auto r = make_buf(s.hc_data, u64{rtl::kHcCapacity} * 32u, "rtl_hc_data", true); !r) return std::unexpected(r.error());
        if (auto r = make_tex(s.probe_lo, s.lo_width, s.lo_height, F::RGBA16_FLOAT, "rtl_probe_gi_lo"); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = make_tex(s.probe_out, width, height, F::RGBA16_FLOAT, "rtl_probe_gi"); !r) {
            return std::unexpected(r.error());
        }
        out.diffuse_irradiance = s.probe_out;
    } else if (probe_gi.enabled) {
        using F = rhi::Format;
        if (auto r = make_tex(s.irr_atlas, rtl::kAtlasCols * rtl::kIrrTile, rtl::kAtlasRows * rtl::kIrrTile,
                              F::RGBA16_FLOAT, "rtl_probe_irradiance");
            !r) return std::unexpected(r.error());
        if (auto r = make_tex(s.dist_atlas, rtl::kAtlasCols * rtl::kDistTile, rtl::kAtlasRows * rtl::kDistTile,
                              F::RG16_FLOAT, "rtl_probe_distance");
            !r) return std::unexpected(r.error());
        if (auto r = make_tex(s.rays, rtl::kMaxRays, rtl::kProbeCount, F::RGBA16_FLOAT, "rtl_probe_rays"); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = make_buf(s.probe_state, u64{rtl::kProbeCount} * 8u, "rtl_probe_state", true); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = make_tex(s.probe_lo, s.lo_width, s.lo_height, F::RGBA16_FLOAT, "rtl_probe_gi_lo"); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = make_tex(s.probe_out, width, height, F::RGBA16_FLOAT, "rtl_probe_gi"); !r) {
            return std::unexpected(r.error());
        }
        out.diffuse_irradiance = s.probe_out;
    } else if (s.irr_atlas.is_valid() || s.hc_keys.is_valid()) {
        device.wait_idle();
        s.destroy_probe_targets(device);
    }
    if (s.light_settings.enabled) {
        using F = rhi::Format;
        const u64 pixels = u64{s.lo_width} * s.lo_height;
        const u32 lw = s.lo_width;
        const u32 lh = s.lo_height;
        const u32 tiles = ((width + rtl::kTileSize - 1) / rtl::kTileSize) * ((height + rtl::kTileSize - 1) / rtl::kTileSize);
        if (auto r = make_buf(s.tile_lights, u64{tiles} * (rtl::kMaxTileLights + 1u) * 4u, "rtl_tile_lights", false); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = make_buf(s.res_init, pixels * 8u, "rtl_res_init", true); !r) return std::unexpected(r.error());
        if (auto r = make_buf(s.res_final[0], pixels * 8u, "rtl_res_a", true); !r) return std::unexpected(r.error());
        if (auto r = make_buf(s.res_final[1], pixels * 8u, "rtl_res_b", true); !r) return std::unexpected(r.error());
        const char* names[2][4] = {{"rtl_geom_a", "rtl_hist_a", "rtl_scratch_a", ""}, {"rtl_geom_b", "rtl_hist_b", "rtl_scratch_b", ""}};
        for (u32 i = 0; i < 2; ++i) {
            if (auto r = make_tex(s.geom[i], lw, lh, F::RGBA16_FLOAT, names[i][0]); !r) return std::unexpected(r.error());
            if (auto r = make_tex(s.hist[i], lw, lh, F::RGBA16_FLOAT, names[i][1]); !r) return std::unexpected(r.error());
            if (auto r = make_tex(s.scratch[i], lw, lh, F::RGBA16_FLOAT, names[i][2]); !r) return std::unexpected(r.error());
        }
        if (auto r = make_tex(s.noisy, lw, lh, F::RGBA16_FLOAT, "rtl_noisy"); !r) return std::unexpected(r.error());
        if (auto r = make_tex(s.light_out, width, height, F::RGBA16_FLOAT, "rtl_many_lights"); !r) return std::unexpected(r.error());
        out.direct_radiance = s.light_out;
    } else if (s.res_init.is_valid()) {
        device.wait_idle();
        s.destroy_light_targets(device);
    }
    if (out.diffuse_irradiance.is_valid() || out.direct_radiance.is_valid()) out.token = "rt_lighting_token";
    return out;
}

void RtLightingPipeline::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    auto& s = *impl_;
    const bool any = s.initialized || s.irr_atlas.is_valid() || s.hc_keys.is_valid() || s.res_init.is_valid();
    if (any) device.wait_idle();
    s.destroy_probe_targets(device);
    s.destroy_light_targets(device);
    for (auto& p : s.psos) destroy_handle(p, [&](rhi::ComputePipelineHandle h) { device.destroy_compute_pipeline(h); });
    for (auto& h : s.shaders) destroy_handle(h, [&](rhi::ShaderHandle x) { device.destroy_shader(x); });
    auto ds = [&](rhi::SamplerHandle h) { device.destroy_sampler(h); };
    destroy_handle(s.point_sampler, ds);
    destroy_handle(s.linear_sampler, ds);
    auto dt = [&](rhi::TextureHandle h) { device.destroy_texture(h); };
    destroy_handle(s.fb_tex, dt);
    destroy_handle(s.fb_r32, dt);
    destroy_handle(s.fb_array, dt);
    destroy_handle(s.fb_cube, dt);
    destroy_handle(s.fb_uav, dt);
    destroy_handle(s.fb_buffer, [&](rhi::BufferHandle h) { device.destroy_buffer(h); });
    s.ubo_arena.destroy(device);
    s.ssbo_arena.destroy(device);
    s.initialized = false;
    s.software = false;
    s.soft = {};
    s.width = s.height = 0;
    s.lo_width = s.lo_height = 0;
    s.has_prev_camera = false;
    s.stats = {};
}

} // namespace yr::render
