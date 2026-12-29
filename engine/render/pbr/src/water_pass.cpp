// ECR-G05/G06 ocean pass: one instanced draw of the culled camera-centered clipmap patches over
// hdr_lit, with depth test + depth write against the real depth buffer. The shader reads snapshots
// of the opaque depth and hdr_lit taken right before the draw.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace yr::render {

namespace {

/// Refraction UV offset cap (m), independent of the absorption path cap (max_depth_m).
constexpr f32 kRefractionCapM = 1.5f;

[[nodiscard]] f32 finite_max(f32 v, f32 lo, f32 fallback) noexcept {
    return std::isfinite(v) ? std::max(v, lo) : fallback;
}

[[nodiscard]] f64 shore_omega_t(const water::GerstnerWave& g, f32 t) noexcept {
    return std::fmod(static_cast<f64>(g.omega) * static_cast<f64>(t), 2.0 * std::numbers::pi);
}

/// Normal offset (m) of the G06 RT reflection rays (RT-GI uses the same bias).
constexpr f32 kRtNormalBias = 0.02f;

/// Bindings 0-14 of every water graphics PSO (shaders/pbr/water_surface.slang).
[[nodiscard]] std::vector<rhi::ResourceBindingDesc> water_base_bindings() {
    std::vector<rhi::ResourceBindingDesc> bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .kind = rhi::BindingKind::StorageBufferSrv},
    };
    for (u32 b = 2; b <= 9; ++b) {
        bindings.push_back({.set = 0, .binding = b, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    }
    for (u32 b = 10; b <= 12; ++b) {
        bindings.push_back({.set = 0, .binding = b, .kind = rhi::BindingKind::Sampler});
    }
    bindings.push_back({.set = 0, .binding = 13, .kind = rhi::BindingKind::ConstantBuffer}); // ECR-G07 cloud shadow
    bindings.push_back({.set = 0, .binding = 14, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    bindings.push_back({.set = 0, .binding = 20, .is_texture = true, .kind = rhi::BindingKind::TextureSrv}); // foam mask
    bindings.push_back({.set = 0, .binding = 21, .is_texture = true, .kind = rhi::BindingKind::TextureSrv}); // 2.5-B3 persistent foam
    bindings.push_back({.set = 0, .binding = 22, .is_texture = true, .kind = rhi::BindingKind::TextureSrv}); // interactive ripples
    return bindings;
}

[[nodiscard]] rhi::GraphicsPipelineDesc water_pso_desc(rhi::ShaderHandle vs, rhi::ShaderHandle fs,
                                                       std::vector<rhi::ResourceBindingDesc> bindings,
                                                       bool reversed_z, const char* name) {
    return {
        .vertex_shader = vs,
        .fragment_shader = fs,
        .vertex_attributes = {{.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT, .offset_bytes = 0,
                               .buffer_slot = 0}},
        .bindings = std::move(bindings),
        .vertex_stride_bytes = sizeof(f32) * 2u,
        .color_formats = {rhi::Format::RGBA16_FLOAT},
        .depth_format = rhi::Format::D32_FLOAT,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = name,
        .depth_compare = reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
    };
}

} // namespace

namespace pbr_detail {

std::array<std::array<f32, 4>, 2> water_region(const PbrWaterData& w) noexcept {
    std::array<std::array<f32, 4>, 2> r{};
    const auto& b = w.bounds_xz;
    if (std::isfinite(b[0]) && std::isfinite(b[1]) && std::isfinite(b[2]) && std::isfinite(b[3]) && b[2] > b[0] &&
        b[3] > b[1]) {
        r[0] = b;
    }
    const auto& d = w.disc_xz_radius;
    const f32 soft = finite_max(w.edge_softness_m, 0.0f, 1.0f);
    if (std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2]) && d[2] > 0.0f) {
        r[1] = {d[0], d[1], d[2], soft};
    } else {
        r[1] = {0.0f, 0.0f, 0.0f, soft};
    }
    return r;
}

bool water_bounded(const PbrWaterData& w) noexcept {
    const auto r = water_region(w);
    return r[0][2] > r[0][0] || r[1][2] > 0.0f;
}

f32 wrapped_water_time(f32 t) noexcept {
    if (!std::isfinite(t)) {
        return 0.0f;
    }
    const f32 r = std::fmod(t, water::kRepeatSeconds);
    return r < 0.0f ? r + water::kRepeatSeconds : r;
}

std::array<std::array<f32, 4>, 2> water_wet_constants(const std::optional<PbrWaterData>& water) noexcept {
    if (!water.has_value()) {
        return {};
    }
    const PbrWaterData& w = *water;
    const water::GerstnerWave g = water::build_gerstner_waves(w)[0];
    const f32 t = wrapped_water_time(w.time_seconds);
    return {{{w.sea_level_y, finite_max(w.wet_band_m, 0.0f, 0.0f), finite_max(w.wet_runup_m, 0.0f, 0.0f),
              std::clamp(finite_max(w.wet_darken, 0.0f, 0.0f), 0.0f, 1.0f)},
             {g.dir.x * g.k, g.dir.y * g.k, static_cast<f32>(shore_omega_t(g, t)),
              std::clamp(finite_max(w.wet_roughness_drop, 0.0f, 0.0f), 0.0f, 1.0f)}}};
}

WaterFxConstantsGpu water_fx_constants(const std::optional<PbrWaterData>& primary,
                                       std::span<const PbrWaterData> extra, bool fft_ready,
                                       const WaterRippleState* ripple) noexcept {
    WaterFxConstantsGpu c{};
    u32 n = 0;
    u32 index = 0; // set_waters order
    const auto add = [&](const PbrWaterData& w, bool fft_bound) {
        const f32 ripple_light =
            ripple != nullptr && index == ripple->stepped_body ? std::min(finite_max(w.ripple_caustics, 0.0f, 0.0f), 4.0f) : 0.0f;
        ++index;
        if (n >= kMaxWaterBodies || !std::isfinite(w.sea_level_y) ||
            !(finite_max(w.caustics_intensity, 0.0f, 0.0f) > 0.0f || ripple_light > 0.0f)) {
            return;
        }
        WaterFxBodyGpu& b = c.bodies[n++];
        if (ripple_light > 0.0f) {
            c.ripple0 = {static_cast<f32>(static_cast<f64>(ripple->corner[0]) * ripple->cell),
                         static_cast<f32>(static_cast<f64>(ripple->corner[1]) * ripple->cell),
                         1.0f / (ripple->cell * static_cast<f32>(ripple->side)), static_cast<f32>(n)};
            c.ripple1 = {ripple->slant.x, ripple->slant.y,
                         1.0f / std::clamp(finite_max(w.ripple_caustics_depth_m, 0.05f, 1.0f), 0.05f, 20.0f), ripple_light};
        }
        const auto waves = water::build_gerstner_waves(w);
        const auto lengths = water::fft_cascade_lengths(w);
        const bool fft = fft_bound && w.wave_mode == WaterWaveMode::Fft;
        b.caustics = {w.sea_level_y, finite_max(w.caustics_intensity, 0.0f, 0.0f),
                      1.0f / finite_max(w.caustics_scale_m, 0.05f, 6.0f), finite_max(w.caustics_max_depth_m, 0.0f, 0.0f)};
        b.absorption = {finite_max(w.absorption_rgb[0], 0.0f, 0.0f), finite_max(w.absorption_rgb[1], 0.0f, 0.0f),
                        finite_max(w.absorption_rgb[2], 0.0f, 0.0f), wrapped_water_time(w.time_seconds)};
        b.wind = {waves[0].dir.x, waves[0].dir.y, fft ? 1.0f : 0.0f, 0.0f};
        b.fft = {lengths[0], lengths[1], lengths[2], 0.0f};
        const auto region = water_region(w);
        b.rect = region[0];
        b.disc = region[1];
        for (u32 i = 0; i < water::kMaxWaves; ++i) {
            const auto& g = waves[i];
            b.waves[2u * i] = {g.dir.x, g.dir.y, g.k, g.amplitude};
            b.waves[2u * i + 1u] = {g.omega, g.phase, g.steepness, 0.0f};
        }
    };
    if (primary.has_value()) add(*primary, fft_ready); // only the primary's FFT texture is bound
    for (const PbrWaterData& w : extra) add(w, false);
    c.count = {static_cast<f32>(n), 0.0f, 0.0f, 0.0f};
    return c;
}

} // namespace pbr_detail

Result<void> PbrPipeline::Impl::init_water(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                           const std::filesystem::path& shader_dir) {
    auto& w = water;
    for (auto [dst, entry, stage, name] :
         {std::tuple{&w.vs, "vs_main", rhi::ShaderStage::Vertex, "pbr_water_vs"},
          std::tuple{&w.fs, "fs_main", rhi::ShaderStage::Fragment, "pbr_water_fs"}}) {
        auto res = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "water_surface.slang", entry, stage, name,
                                                  desc.reversed_z);
        if (!res) return std::unexpected(res.error());
        *dst = *res;
    }
    auto pso = device.create_graphics_pipeline(
        water_pso_desc(w.vs, w.fs, water_base_bindings(), desc.reversed_z, "pbr_water_pso"));
    if (!pso) return std::unexpected(pso.error());
    w.pso = *pso;

    // Bound while the waves are Gerstner so FFT never changes the descriptor layout (>= 2 slices
    // keeps it a Texture2DArray view).
    auto fallback = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA16_FLOAT,
                                           .debug_name = "pbr_water_fft_fallback", .array_size = 2});
    if (!fallback) return std::unexpected(fallback.error());
    w.fallback_fft = *fallback;
    const std::array<u8, 8> zero{};
    for (u32 s = 0; s < 2; ++s) {
        if (auto r = device.upload_texture_slice(w.fallback_fft, zero, 0, s); !r) return r;
    }
    if (auto r = init_water_ripple(device, compiler, shader_dir); !r) return r;
    return init_water_fft(device, compiler, shader_dir);
}

void PbrPipeline::Impl::destroy_water(rhi::IRhiDevice& device) {
    destroy_water_fft(device);
    destroy_water_ripple(device);
    destroy_water_splash(device);
    destroy_water_variant(device, pbr_detail::kWaterVariantPlanar);
    destroy_water_variant(device, pbr_detail::kWaterVariantRt);
    auto& w = water;
    for (auto* m : {&w.meniscus[0], &w.meniscus[1], &w.meniscus[2], &w.wet}) {
        if (m->pso.is_valid()) device.destroy_pipeline(m->pso);
        if (m->vs.is_valid()) device.destroy_shader(m->vs);
        if (m->fs.is_valid()) device.destroy_shader(m->fs);
    }
    if (w.pso.is_valid()) device.destroy_pipeline(w.pso);
    for (rhi::ShaderHandle* s : {&w.vs, &w.fs}) {
        if (s->is_valid()) device.destroy_shader(*s);
    }
    for (rhi::TextureHandle* t : {&w.depth_copy, &w.fallback_fft}) {
        if (t->is_valid()) device.destroy_texture(*t);
    }
    w = {};
}

Result<void> PbrPipeline::Impl::compile_water_variant(rhi::IRhiDevice& device, u32 variant) {
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto& v = water.variants[variant];
    const bool planar = variant == pbr_detail::kWaterVariantPlanar;
    auto fs = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "water_surface.slang", "fs_main",
                                             rhi::ShaderStage::Fragment, planar ? "pbr_water_planar_fs" : "pbr_water_rt_fs",
                                             desc.reversed_z, {planar ? "WATER_PLANAR" : "WATER_RT"});
    if (!fs) return std::unexpected(fs.error());
    v.fs = *fs;
    auto bindings = water_base_bindings();
    bindings.push_back({.set = 0, .binding = 15, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    auto pso = device.create_graphics_pipeline(water_pso_desc(water.vs, v.fs, std::move(bindings), desc.reversed_z,
                                                              planar ? "pbr_water_planar_pso" : "pbr_water_rt_pso"));
    if (!pso) return std::unexpected(pso.error());
    v.pso = *pso;

    using K = rhi::BindingKind;
    struct Job {
        const char* file;
        const char* entry;
        const char* define;
    };
    std::vector<Job> jobs;
    std::vector<rhi::ResourceBindingDesc> cs_bindings;
    if (planar) {
        jobs = {{"water_planar.slang", "cs_clear", nullptr},
                {"water_planar.slang", "cs_project", nullptr},
                {"water_planar.slang", "cs_resolve", nullptr}};
        cs_bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                       {.binding = 1, .is_texture = true, .kind = K::TextureSrv},
                       {.binding = 2, .is_texture = true, .kind = K::TextureSrv},
                       {.binding = 3, .is_texture = true, .kind = K::TextureUav},
                       {.binding = 4, .is_texture = true, .kind = K::TextureUav},
                       {.binding = 5, .kind = K::Sampler}};
    } else {
        jobs = {{"water_surface.slang", "cs_rt_trace", "WATER_RT_TRACE"}};
        cs_bindings = {{.binding = 0, .kind = K::ConstantBuffer}};
        for (u32 b : {2u, 4u, 5u, 7u, 8u, 9u, 22u}) {
            cs_bindings.push_back({.binding = b, .is_texture = true, .kind = K::TextureSrv});
        }
        for (u32 b : {10u, 11u, 12u}) {
            cs_bindings.push_back({.binding = b, .kind = K::Sampler});
        }
        cs_bindings.push_back({.binding = 16, .kind = K::AccelStruct});
        cs_bindings.push_back({.binding = 17, .kind = K::StorageBufferSrv});
        cs_bindings.push_back({.binding = 18, .kind = K::ConstantBuffer});
        cs_bindings.push_back({.binding = 19, .is_texture = true, .kind = K::TextureUav});
    }
    for (usize i = 0; i < jobs.size(); ++i) {
        std::vector<std::string> defines;
        if (jobs[i].define != nullptr) defines.emplace_back(jobs[i].define);
        auto cs = pbr_detail::compile_pbr_shader(device, **compiler, *dir, jobs[i].file, jobs[i].entry,
                                                 rhi::ShaderStage::Compute, jobs[i].entry, desc.reversed_z,
                                                 std::move(defines));
        if (!cs) return std::unexpected(cs.error());
        v.cs[i] = *cs;
        auto cps = device.create_compute_pipeline({.compute_shader = v.cs[i], .bindings = cs_bindings,
                                                   .debug_name = jobs[i].entry});
        if (!cps) return std::unexpected(cps.error());
        v.cps[i] = *cps;
    }
    return {};
}

void PbrPipeline::Impl::destroy_water_variant(rhi::IRhiDevice& device, u32 variant) {
    auto& v = water.variants[variant];
    if (v.pso.is_valid()) device.destroy_pipeline(v.pso);
    if (v.fs.is_valid()) device.destroy_shader(v.fs);
    for (auto& p : v.cps) {
        if (p.is_valid()) device.destroy_compute_pipeline(p);
    }
    for (auto& c : v.cs) {
        if (c.is_valid()) device.destroy_shader(c);
    }
    for (auto& t : v.targets) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    const bool failed = v.failed;
    v = {};
    v.failed = failed;
}

rhi::PipelineHandle PbrPipeline::Impl::water_meniscus_pipeline(rhi::IRhiDevice& device, u32 variant) {
    auto& m = water.meniscus[variant];
    if (m.pso.is_valid() || m.failed) return m.pso;
    const auto compile = [&]() -> Result<void> {
        auto dir = pbr_detail::resolve_pbr_shader_dir();
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        std::vector<std::string> defines{"WATER_MENISCUS"};
        auto bindings = water_base_bindings();
        if (variant != pbr_detail::kWaterVariantNone) {
            defines.emplace_back(variant == pbr_detail::kWaterVariantPlanar ? "WATER_PLANAR" : "WATER_RT");
            bindings.push_back({.set = 0, .binding = 15, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
        }
        auto fs = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "water_surface.slang", "fs_main",
                                                 rhi::ShaderStage::Fragment, "pbr_water_meniscus_fs", desc.reversed_z,
                                                 std::move(defines));
        if (!fs) return std::unexpected(fs.error());
        m.fs = *fs;
        auto pso = device.create_graphics_pipeline(
            water_pso_desc(water.vs, m.fs, std::move(bindings), desc.reversed_z, "pbr_water_meniscus_pso"));
        if (!pso) return std::unexpected(pso.error());
        m.pso = *pso;
        return {};
    };
    if (auto r = compile(); !r) {
        m.failed = true;
        log_warn("Water meniscus pipeline compile failed, drawing without it: " + r.error().message);
    }
    return m.pso;
}

rhi::PipelineHandle PbrPipeline::Impl::water_wet_pipeline(rhi::IRhiDevice& device) {
    auto& m = water.wet;
    if (m.pso.is_valid() || m.failed) return m.pso;
    const auto compile = [&]() -> Result<void> {
        auto dir = pbr_detail::resolve_pbr_shader_dir();
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        for (auto [dst, entry, stage] : {std::tuple{&m.vs, "vs_wet", rhi::ShaderStage::Vertex},
                                         std::tuple{&m.fs, "fs_wet", rhi::ShaderStage::Fragment}}) {
            auto res = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "water_surface.slang", entry, stage, entry,
                                                      desc.reversed_z, {"WATER_MENISCUS"});
            if (!res) return std::unexpected(res.error());
            *dst = *res;
        }
        auto pso = device.create_graphics_pipeline({
            .vertex_shader = m.vs,
            .fragment_shader = m.fs,
            .bindings = water_base_bindings(),
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_water_wet_pso",
            .blend_enable = true,
            .blend_equation = rhi::BlendEquation::Premultiplied,
        });
        if (!pso) return std::unexpected(pso.error());
        m.pso = *pso;
        return {};
    };
    if (auto r = compile(); !r) {
        m.failed = true;
        log_warn("Water wet band pipeline compile failed, drawing without it: " + r.error().message);
    }
    return m.pso;
}

u32 PbrPipeline::Impl::select_water_variant(rhi::IRhiDevice& device, const PbrCameraData& camera,
                                            const PbrWaterData& w, PbrRayScene& scene) {
    u32 variant = pbr_detail::kWaterVariantNone;
    if (w.reflection_mode == WaterReflectionMode::Planar) {
        // A camera under the sea has no mirror image above it: SSR.
        if (camera.position[1] > w.sea_level_y) variant = pbr_detail::kWaterVariantPlanar;
    } else if (w.reflection_mode == WaterReflectionMode::Rt) {
        if (!device.capabilities().ray_query_supported) {
            if (!water.warned_rt) {
                log_warn("WaterSurface.reflection_mode rt needs ray query; using ssr.");
                water.warned_rt = true;
            }
        } else {
            // No/empty RT scene (still loading, no meshes, or RT-GI setup failed, which the runtime
            // warns about) is transient or reported elsewhere: fall back to ssr silently this frame.
            if (water.ray_scene) scene = water.ray_scene();
            if (scene.tlas.is_valid() && scene.instances.is_valid()) variant = pbr_detail::kWaterVariantRt;
        }
    }
    if (variant == pbr_detail::kWaterVariantNone) return variant;
    auto& v = water.variants[variant];
    if (v.failed) return pbr_detail::kWaterVariantNone;
    if (!v.pso.is_valid()) {
        auto r = water.inject_variant_failure
                     ? Result<void>(make_error(ErrorCode::InvalidArgument, "injected water reflection compile failure"))
                     : compile_water_variant(device, variant);
        if (!r) {
            destroy_water_variant(device, variant);
            v.failed = true;
            log_warn(std::string("Water ") + (variant == pbr_detail::kWaterVariantPlanar ? "planar" : "rt") +
                     " reflection pipeline compile failed, using ssr: " + r.error().message);
            return pbr_detail::kWaterVariantNone;
        }
    }
    return variant;
}

bool PbrPipeline::Impl::water_body_drawable(const PbrWaterData& w) const noexcept {
    return water.pso.is_valid() && std::isfinite(w.clipmap_cell_m) && w.clipmap_cell_m > 0.0f &&
           w.clipmap_levels > 0u && std::isfinite(w.sea_level_y);
}

bool PbrPipeline::Impl::water_drawable() const noexcept {
    if (water.data.has_value() && water_body_drawable(*water.data)) return true;
    return std::ranges::any_of(water.extra, [this](const PbrWaterData& w) { return water_body_drawable(w); });
}

Result<void> PbrPipeline::Impl::render_water(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                             const PbrCameraData& camera, const PbrLightData& lights,
                                             const IblResources& ibl, rhi::TextureHandle depth,
                                             rhi::TextureHandle hdr_lit, u32 width, u32 height) {
    water.last_patch_count = 0;
    if (auto r = update_water_ripple(device, cmd_list, camera, lights); !r) return r; // no-op after deferred lighting
    if (water.data.has_value() && water_body_drawable(*water.data)) {
        if (auto r = render_water_body(device, cmd_list, camera, lights, ibl, depth, hdr_lit, width, height,
                                       *water.data, water.fft);
            !r) return r;
    }
    // Never shrunk here (the textures may be in flight); destroy_water_fft frees them.
    if (water.extra_fft.size() < water.extra.size()) water.extra_fft.resize(water.extra.size());
    for (usize i = 0; i < water.extra.size(); ++i) {
        if (!water_body_drawable(water.extra[i])) continue;
        if (auto r = render_water_body(device, cmd_list, camera, lights, ibl, depth, hdr_lit, width, height,
                                       water.extra[i], water.extra_fft[i]);
            !r) return r;
    }
    return render_water_splash(device, cmd_list, camera, lights, ibl, depth, hdr_lit, width, height);
}

Result<void> PbrPipeline::Impl::render_water_body(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                  const PbrCameraData& camera, const PbrLightData& lights,
                                                  const IblResources& ibl, rhi::TextureHandle depth,
                                                  rhi::TextureHandle hdr_lit, u32 width, u32 height,
                                                  const PbrWaterData& w, pbr_detail::WaterFftState& fft_tex) {
    const bool bounded = pbr_detail::water_bounded(w);
    const auto region = pbr_detail::water_region(w);
    // World XZ AABB of the region (rect and/or disc).
    std::array<f32, 4> box{-std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(),
                           std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    if (region[0][2] > region[0][0]) box = region[0];
    if (region[1][2] > 0.0f) {
        box = {std::max(box[0], region[1][0] - region[1][2]), std::max(box[1], region[1][1] - region[1][2]),
               std::min(box[2], region[1][0] + region[1][2]), std::min(box[3], region[1][1] + region[1][2])};
    }
    // Bounded bodies: patches (or pushed skirt footprints) off the region collapse to degenerate
    // triangles under the vertex clamp, so they are not drawn at all.
    const auto overlaps = [&](f32 x0, f32 z0, f32 x1, f32 z1, Vec2 o) {
        return !bounded || (o.x + x1 >= box[0] && o.x + x0 <= box[2] && o.y + z1 >= box[1] && o.y + z0 <= box[3]);
    };
    const u32 levels = std::clamp(w.clipmap_levels, 1u, terrain::kMaxLevels);
    const f32 cell = w.clipmap_cell_m;
    const f32 coarse = cell * static_cast<f32>(1u << (levels - 1u));
    // Clipmap local frame: snapped to the coarsest level's 2-cell grid, so every level's snap is
    // identical in world space (no swimming) and local coordinates stay small.
    const Vec2 cam(camera.position[0], camera.position[2]);
    const f32 margin = static_cast<f32>(terrain::kLevelCells) * coarse;
    const Vec2 origin = water::clipmap_frame_origin(cam, cell, levels);
    const Vec2 cam_local = cam - origin;
    const auto waves = water::build_gerstner_waves(w);
    f32 amp = 0.0f;
    for (const auto& g : waves) amp += g.amplitude;
    const terrain::ClipmapBounds bounds{.origin = Vec3(origin.x, w.sea_level_y, origin.y),
                                        .extent = Vec2(2.0f * margin),
                                        .min_height = -(2.0f * amp + 1.0f),
                                        .max_height = 2.0f * amp + 1.0f};
    // Horizon skirt: the vertex shader pushes the coarsest level's outer edge `push` meters out.
    const f32 outer_x = terrain::level_origin(cam_local.x, coarse);
    const f32 outer_z = terrain::level_origin(cam_local.y, coarse);
    const f32 half_span = 0.5f * static_cast<f32>(terrain::kLevelCells) * coarse;
    const f32 push = std::max(0.6f * camera.far_plane - half_span, 0.0f);
    const Mat4 view_proj = pbr_detail::mat4_from_array(camera.view_proj);
    const auto all = terrain::build_clipmap_patches(cam_local, cell, levels);
    std::vector<terrain::ClipmapPatch> inner;
    std::vector<terrain::ClipmapPatch> skirts;
    for (const auto& p : all) {
        const bool edge = p.level + 1u == levels &&
                          (p.origin_x <= outer_x + 1e-3f || p.origin_z <= outer_z + 1e-3f ||
                           p.origin_x + static_cast<f32>(p.quads_x) * p.cell >= outer_x + 2.0f * half_span - 1e-3f ||
                           p.origin_z + static_cast<f32>(p.quads_z) * p.cell >= outer_z + 2.0f * half_span - 1e-3f);
        if (edge && push > 0.0f) {
            skirts.push_back(p);
        } else if (overlaps(p.origin_x, p.origin_z, p.origin_x + static_cast<f32>(p.quads_x) * p.cell,
                            p.origin_z + static_cast<f32>(p.quads_z) * p.cell, origin)) {
            inner.push_back(p);
        }
    }
    auto kept = terrain::cull_and_sort_patches(inner, view_proj, bounds, cam_local);
    // Skirt patches are culled by their pushed footprint (their unpushed AABB can be off screen while
    // the horizon they stretch to is in view, e.g. from high above), then drawn last (farthest).
    const terrain::ClipmapBounds skirt_bounds{.origin = bounds.origin - Vec3(push, 0.0f, push),
                                              .extent = bounds.extent + Vec2(2.0f * push),
                                              .min_height = bounds.min_height,
                                              .max_height = bounds.max_height};
    for (const auto& p : skirts) {
        f32 x0 = p.origin_x, z0 = p.origin_z;
        f32 x1 = x0 + static_cast<f32>(p.quads_x) * p.cell, z1 = z0 + static_cast<f32>(p.quads_z) * p.cell;
        x0 -= x0 <= outer_x + 1e-3f ? push : 0.0f;
        z0 -= z0 <= outer_z + 1e-3f ? push : 0.0f;
        x1 += x1 >= outer_x + 2.0f * half_span - 1e-3f ? push : 0.0f;
        z1 += z1 >= outer_z + 2.0f * half_span - 1e-3f ? push : 0.0f;
        if (!overlaps(x0, z0, x1, z1, origin)) continue;
        // Footprint proxy in skirt_bounds' frame (shifted by push; culling clamps to [0, extent]).
        const terrain::ClipmapPatch proxy{.origin_x = x0 + push, .origin_z = z0 + push, .cell = std::max(x1 - x0, z1 - z0) / 32.0f,
                                          .level = p.level, .quads_x = 32u, .quads_z = 32u};
        if (!terrain::cull_and_sort_patches(std::span(&proxy, 1u), view_proj, skirt_bounds, cam_local).empty()) {
            kept.push_back(p);
        }
    }
    if (kept.empty()) {
        return {};
    }
    std::vector<pbr_detail::TerrainPatchGpu> patches;
    patches.reserve(kept.size());
    for (const auto& p : kept) {
        patches.push_back({.origin_cell_level = {p.origin_x, p.origin_z, p.cell, static_cast<f32>(p.level)},
                           .quads = {p.quads_x, p.quads_z, 0u, 0u}});
    }

    // FFT waves: compute passes before the snapshots; textures bound at the fixed slots 8/9.
    const bool fft = w.wave_mode == WaterWaveMode::Fft;
    const bool persist_foam = fft && std::isfinite(w.foam_decay_s) && w.foam_decay_s > 0.0f;
    if (fft) {
        if (auto r = update_water_fft(device, cmd_list, w, fft_tex); !r) return r;
    }
    const auto fft_lengths = water::fft_cascade_lengths(w);
    const auto fft_waves = water::fft_cascade_wavelengths(w);

    const UVec2 depth_extent = device.texture_extent(depth);
    if (auto r = snapshot_texture(device, cmd_list, scene_color_copy, hdr_lit, width, height, rhi::Format::RGBA16_FLOAT,
                                  "pbr_scene_color_copy");
        !r) return r;
    if (auto r = snapshot_texture(device, cmd_list, water.depth_copy, depth, std::max(depth_extent.x, 1u),
                                  std::max(depth_extent.y, 1u), rhi::Format::D32_FLOAT, "pbr_water_depth_copy");
        !r) return r;

    Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    const Vec3 l_to_sun = (std::isfinite(sun_len) && sun_len > 1e-5f) ? (-sun_ray / sun_len)
                                                                       : glm::normalize(Vec3(-0.4f, 0.8f, -0.3f));
    const f32 sun_scale = std::max(0.0f, lights.sun.intensity_lux) / 30000.0f;
    const bool has_ibl = ibl.irradiance_cubemap.is_valid() && ibl.prefilter_cubemap.is_valid();
    const f32 mask_w = w.shore_foam_mask_rect[2];
    const f32 mask_d = w.shore_foam_mask_rect[3];
    const bool foam_mask = w.shore_foam_mask_tex.is_valid() && std::isfinite(w.shore_foam_mask_rect[0]) &&
                           std::isfinite(w.shore_foam_mask_rect[1]) && std::isfinite(mask_w) && std::isfinite(mask_d) &&
                           mask_w > 0.0f && mask_d > 0.0f;
    const auto& rp = water.ripple;
    const bool ripple = rp.active && rp.ready && &w == ripple_body();
    const u32 flags = (has_ibl ? pbr_detail::kWaterFlagIbl : 0u) | (foam_mask ? pbr_detail::kWaterFlagFoamMask : 0u) |
                      (w.foam_tex.is_valid() ? pbr_detail::kWaterFlagFoamTex : 0u) |
                      (w.detail_normal_tex.is_valid() ? pbr_detail::kWaterFlagDetailNormal : 0u) |
                      (bounded ? pbr_detail::kWaterFlagBounded : 0u) |
                      (persist_foam ? pbr_detail::kWaterFlagFoamPersist : 0u) | (ripple ? pbr_detail::kWaterFlagRipple : 0u);
    const f32 t = pbr_detail::wrapped_water_time(w.time_seconds);
    const bool ssr = w.reflection_mode != WaterReflectionMode::Ibl;
    PbrRayScene ray_scene{};
    const u32 variant = select_water_variant(device, camera, w, ray_scene);
    const auto wet = pbr_detail::water_wet_constants(std::optional<PbrWaterData>(w));
    const auto absorb = [&](usize i) { return finite_max(w.absorption_rgb[i], 0.0f, 0.0f); };
    const f32 scatter_strength = finite_max(w.scatter_strength, 0.0f, 0.0f);
    pbr_detail::WaterConstantsGpu c{
        .view_proj = camera.view_proj,
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos_near = {camera.position[0], camera.position[1], camera.position[2], camera.near_plane},
        .sun_dir_far = {l_to_sun.x, l_to_sun.y, l_to_sun.z, camera.far_plane},
        .sun_radiance_time = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale,
                              lights.sun.color[2] * sun_scale, t},
        .screen = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height),
                   prefilter_max_mip_for(ibl), std::bit_cast<f32>(flags)},
        .grid = {origin.x, origin.y, w.sea_level_y, push},
        .grid_lod = {cam_local.x, cam_local.y, terrain::kMorphStartCells, terrain::kMorphEndCells},
        .outer_square = {outer_x, outer_z, outer_x + 2.0f * half_span, outer_z + 2.0f * half_span},
        .absorption = {absorb(0), absorb(1), absorb(2), finite_max(w.max_depth_m, 0.01f, 60.0f)},
        .scatter = {w.scatter_color[0] * scatter_strength, w.scatter_color[1] * scatter_strength,
                    w.scatter_color[2] * scatter_strength, finite_max(w.edge_fade_m, 0.0f, 0.15f)},
        .foam = {finite_max(w.shore_foam_depth_m, 0.0f, 0.0f), finite_max(w.shore_foam_intensity, 0.0f, 0.0f),
                 std::isfinite(w.crest_foam_threshold) ? w.crest_foam_threshold : 0.0f,
                 finite_max(w.crest_foam_intensity, 0.0f, 0.0f)},
        .shore = {wet[1][0], wet[1][1], wet[1][2], static_cast<f32>(levels - 1u)},
        .reflection = {ssr ? 1.0f : 0.0f, finite_max(w.reflection_strength, 0.0f, 1.0f),
                       static_cast<f32>(camera.frame_index % 1024u), kRefractionCapM},
        .fft = {fft_lengths[0], fft_lengths[1], fft_lengths[2], fft ? 1.0f : 0.0f},
        .fft_params = {std::clamp(finite_max(w.choppiness, 0.0f, 0.0f), 0.0f, 2.0f), fft_waves[0],
                       fft_waves[1], fft_waves[2]},
        .foam_mask = foam_mask ? std::array<f32, 4>{w.shore_foam_mask_rect[0], w.shore_foam_mask_rect[1], 1.0f / mask_w,
                                                    1.0f / mask_d}
                               : std::array<f32, 4>{},
        .bounds = region[0],
        .disc = region[1],
        .sky_params = pbr_detail::sky_params_of(camera),
        .ocean = {fft ? std::clamp(finite_max(w.detiling, 0.0f, 0.0f), 0.0f, 1.0f) : 0.0f,
                  finite_max(w.shallow_depth_m, 0.0f, 0.0f), finite_max(w.ssr_max_distance_m, 0.0f, 0.0f),
                  water::whitecap_threshold_shift(w)},
        .ripple = ripple ? std::array<f32, 4>{static_cast<f32>(static_cast<f64>(rp.corner[0]) * rp.cell),
                                              static_cast<f32>(static_cast<f64>(rp.corner[1]) * rp.cell),
                                              1.0f / (rp.cell * static_cast<f32>(rp.side)), rp.cell}
                         : std::array<f32, 4>{},
        .meniscus = {std::min(finite_max(w.meniscus_strength, 0.0f, 0.0f), 4.0f),
                     std::clamp(finite_max(w.meniscus_width_m, 0.001f, 0.008f), 0.001f, 0.1f),
                     2.0f / (std::max(std::abs(camera.proj[5]), 1e-3f) * static_cast<f32>(height)), 0.0f},
    };
    for (u32 i = 0; i < water::kMaxWaves; ++i) {
        const auto& g = waves[i];
        c.waves[2u * i] = {g.dir.x, g.dir.y, g.k, g.amplitude};
        c.waves[2u * i + 1u] = {g.omega, g.phase, g.steepness, 0.0f};
    }
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    const auto cloud_c = pbr_detail::cloud_shadow_constants(atmo.frame);
    auto cloud_cb = ubo_arena.upload(device, pbr_detail::as_bytes(cloud_c));
    if (!cloud_cb) return std::unexpected(cloud_cb.error());
    auto inst = instance_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(patches.data()),
                                                                  patches.size() * sizeof(patches[0])));
    if (!inst) return std::unexpected(inst.error());

    // G06 Planar / Rt: full-resolution reflection target(s) filled by compute before the draw.
    rhi::TextureHandle reflection_tex{};
    if (variant != pbr_detail::kWaterVariantNone) {
        auto& v = water.variants[variant];
        const bool planar = variant == pbr_detail::kWaterVariantPlanar;
        const std::array<rhi::Format, 2> formats{planar ? rhi::Format::R32_UINT : rhi::Format::RGBA16_FLOAT,
                                                 rhi::Format::RGBA16_FLOAT};
        for (usize i = 0; i < (planar ? 2u : 1u); ++i) {
            rhi::TextureHandle& target = v.targets[i];
            if (target.is_valid()) {
                const UVec2 ext = device.texture_extent(target);
                if (ext.x != width || ext.y != height) {
                    retired_scene_copies.push_back({target, device.completed_submission_count() + 2u}); // may be in flight
                    target = {};
                }
            }
            if (!target.is_valid()) {
                auto tex = device.create_texture({.width = width, .height = height, .format = formats[i], .uav = true,
                                                  .debug_name = planar ? (i == 0 ? "pbr_water_planar_key"
                                                                                 : "pbr_water_planar_color")
                                                                       : "pbr_water_rt_reflection"});
                if (!tex) return std::unexpected(tex.error());
                target = *tex;
            }
        }
        const u32 gx = (width + 7u) / 8u;
        const u32 gy = (height + 7u) / 8u;
        if (planar) {
            const pbr_detail::WaterPlanarConstantsGpu pc{.view_proj = camera.view_proj,
                                                         .inv_view_proj = camera.inv_view_proj,
                                                         .plane = {w.sea_level_y, camera.near_distance(), 0.0f, 0.0f}};
            auto pcb = ubo_arena.upload(device, pbr_detail::as_bytes(pc));
            if (!pcb) return std::unexpected(pcb.error());
            constexpr std::array<const char*, 3> names{"pbr_water_planar_clear", "pbr_water_planar_project",
                                                       "pbr_water_planar_resolve"};
            for (usize i = 0; i < names.size(); ++i) {
                cmd_list.set_compute_pipeline(v.cps[i]);
                cmd_list.set_uniform_buffer(0, 0, pcb->buffer, pcb->offset_bytes, pcb->size_bytes);
                cmd_list.set_texture(0, 1, water.depth_copy);
                cmd_list.set_texture(0, 2, scene_color_copy);
                cmd_list.set_storage_texture(0, 3, v.targets[0]);
                cmd_list.set_storage_texture(0, 4, v.targets[1]);
                cmd_list.set_sampler(0, 5, point_clamp_sampler);
                cmd_list.dispatch(gx, gy, 1u, names[i]);
            }
            reflection_tex = v.targets[1];
        } else {
            const pbr_detail::WaterRtConstantsGpu rc{
                .params = {finite_max(ray_scene.max_distance, 0.01f, 100.0f), finite_max(ray_scene.max_radiance, 1e-3f, 64.0f),
                           kRtNormalBias, 0.0f}};
            auto rcb = ubo_arena.upload(device, pbr_detail::as_bytes(rc));
            if (!rcb) return std::unexpected(rcb.error());
            cmd_list.set_compute_pipeline(v.cps[0]);
            cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
            cmd_list.set_texture(0, 2, water.depth_copy);
            cmd_list.set_texture(0, 4, has_ibl ? ibl.prefilter_cubemap : fallback_cube_tex);
            cmd_list.set_texture(0, 5, has_ibl ? ibl.irradiance_cubemap : fallback_cube_tex);
            cmd_list.set_texture(0, 7, w.detail_normal_tex.is_valid() ? w.detail_normal_tex : fallback_normal_tex);
            cmd_list.set_texture(0, 8, fft ? fft_tex.disp : water.fallback_fft);
            cmd_list.set_texture(0, 9, fft ? fft_tex.slope : water.fallback_fft);
            cmd_list.set_texture(0, 22, ripple ? rp.field : fallback_black_tex);
            cmd_list.set_sampler(0, 10, linear_repeat_sampler);
            cmd_list.set_sampler(0, 11, linear_clamp_sampler);
            cmd_list.set_sampler(0, 12, point_clamp_sampler);
            cmd_list.set_accel_struct(0, 16, ray_scene.tlas);
            cmd_list.set_storage_buffer(0, 17, ray_scene.instances, ray_scene.instances_offset_bytes,
                                        ray_scene.instances_size_bytes);
            cmd_list.set_uniform_buffer(0, 18, rcb->buffer, rcb->offset_bytes, rcb->size_bytes);
            cmd_list.set_storage_texture(0, 19, v.targets[0]);
            cmd_list.dispatch(gx, gy, 1u, "pbr_water_rt_trace");
            reflection_tex = v.targets[0];
        }
    }

    const u32 drawn = reflection_tex.is_valid() ? variant : pbr_detail::kWaterVariantNone;
    rhi::PipelineHandle pso = drawn != pbr_detail::kWaterVariantNone ? water.variants[drawn].pso : water.pso;
    if (c.meniscus[0] > 0.0f) {
        if (const auto with_line = water_meniscus_pipeline(device, drawn); with_line.is_valid()) pso = with_line;
    }

    const auto bind = [&] {
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        cmd_list.set_storage_buffer(0, 1, inst->buffer, inst->offset_bytes, inst->size_bytes);
        cmd_list.set_texture(0, 2, water.depth_copy);
        cmd_list.set_texture(0, 3, scene_color_copy);
        cmd_list.set_texture(0, 4, has_ibl ? ibl.prefilter_cubemap : fallback_cube_tex);
        cmd_list.set_texture(0, 5, has_ibl ? ibl.irradiance_cubemap : fallback_cube_tex);
        cmd_list.set_texture(0, 6, w.foam_tex.is_valid() ? w.foam_tex : fallback_white_tex);
        cmd_list.set_texture(0, 7, w.detail_normal_tex.is_valid() ? w.detail_normal_tex : fallback_normal_tex);
        cmd_list.set_texture(0, 8, fft ? fft_tex.disp : water.fallback_fft);
        cmd_list.set_texture(0, 9, fft ? fft_tex.slope : water.fallback_fft);
        cmd_list.set_sampler(0, 10, linear_repeat_sampler);
        cmd_list.set_sampler(0, 11, linear_clamp_sampler);
        cmd_list.set_sampler(0, 12, point_clamp_sampler);
        cmd_list.set_uniform_buffer(0, 13, cloud_cb->buffer, cloud_cb->offset_bytes, cloud_cb->size_bytes);
        cmd_list.set_texture(0, 14, pbr_detail::cloud_shadow_on(atmo.frame) ? atmo.frame.cloud_shadow : fallback_white_tex);
        cmd_list.set_texture(0, 20, foam_mask ? w.shore_foam_mask_tex : fallback_white_tex);
        cmd_list.set_texture(0, 21, persist_foam ? fft_tex.slope_div : water.fallback_fft);
        cmd_list.set_texture(0, 22, ripple ? rp.field : fallback_black_tex);
    };
    if (c.meniscus[0] > 0.0f && camera.position[1] > w.sea_level_y) {
        if (const auto band = water_wet_pipeline(device); band.is_valid()) {
            cmd_list.begin_render_pass({
                .color_targets = {hdr_lit},
                .clear_colors = {{.should_clear = false}},
                .clear_depth = false,
                .width = width,
                .height = height,
                .debug_name = "pbr_water_wet",
            });
            cmd_list.set_pipeline(band);
            bind();
            cmd_list.draw({.vertex_count = 3});
            cmd_list.end_render_pass();
        }
    }

    cmd_list.begin_render_pass({
        .color_targets = {hdr_lit},
        .clear_colors = {{.should_clear = false}},
        .depth_target = depth,
        .clear_depth = false,
        .width = width,
        .height = height,
        .debug_name = "pbr_water",
    });
    cmd_list.set_pipeline(pso);
    bind();
    if (reflection_tex.is_valid()) {
        cmd_list.set_texture(0, 15, reflection_tex);
    }
    cmd_list.set_vertex_buffer(0, terrain.patch_vb, 0);
    cmd_list.set_index_buffer(terrain.patch_ib, 0, true);
    cmd_list.draw_indexed({.index_count = terrain.patch_index_count, .instance_count = static_cast<u32>(patches.size())});
    cmd_list.end_render_pass();
    water.last_patch_count += static_cast<u32>(patches.size());
    return {};
}

void PbrPipeline::set_water(std::optional<PbrWaterData> water) {
    impl_->water.data = std::move(water);
    impl_->water.extra.clear();
}

void PbrPipeline::set_waters(std::vector<PbrWaterData> bodies) {
    if (bodies.size() > kMaxWaterBodies) bodies.resize(kMaxWaterBodies);
    if (bodies.empty()) {
        set_water(std::nullopt);
        return;
    }
    impl_->water.data = bodies.front();
    bodies.erase(bodies.begin());
    impl_->water.extra = std::move(bodies);
}

u32 PbrPipeline::last_water_patch_count() const noexcept {
    return impl_ ? impl_->water.last_patch_count : 0u;
}

rhi::PipelineHandle PbrPipeline::water_pipeline() const noexcept {
    return impl_ ? impl_->water.pso : rhi::PipelineHandle{};
}

void PbrPipeline::set_water_ray_scene(std::function<PbrRayScene()> provider) {
    impl_->water.ray_scene = std::move(provider);
}

bool PbrPipeline::water_reflection_pipeline_ready(WaterReflectionMode mode) const noexcept {
    if (!impl_) return false;
    if (mode == WaterReflectionMode::Planar) return impl_->water.variants[pbr_detail::kWaterVariantPlanar].pso.is_valid();
    if (mode == WaterReflectionMode::Rt) return impl_->water.variants[pbr_detail::kWaterVariantRt].pso.is_valid();
    return impl_->water.pso.is_valid();
}

void PbrPipeline::set_water_reflection_compile_failure_for_testing(bool fail) noexcept {
    if (impl_) impl_->water.inject_variant_failure = fail;
}

} // namespace yr::render
