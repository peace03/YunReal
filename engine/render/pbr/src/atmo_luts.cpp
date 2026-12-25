// ECR-G07 dynamic sky: public PbrPipeline entry points and the Hillaire 2020 LUTs. Transmittance
// and multi-scattering are rebuilt only when the atmosphere changes; Sky-View and the Aerial
// Perspective froxels every frame. Everything is created on first use (opt-in, zero cost off).
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace yr::render {

namespace pbr_detail {

namespace {

constexpr f32 kCloudWrapM = 72000.0f; // common period of the shape / detail / weather tiles

[[nodiscard]] Vec3 unit_or(const std::array<f32, 3>& v, Vec3 fallback) noexcept {
    const Vec3 x(v[0], v[1], v[2]);
    const f32 len = glm::length(x);
    return (std::isfinite(len) && len > 1e-6f) ? x / len : fallback;
}

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

[[nodiscard]] u64 hash_floats(std::initializer_list<f32> values) noexcept {
    u64 h = 1469598103934665603ull;
    for (const f32 v : values) {
        h = (h ^ std::bit_cast<u32>(v)) * 1099511628211ull;
    }
    return h | 1ull; // never 0 (0 = not built)
}

} // namespace

} // namespace pbr_detail

namespace atmosphere {

AtmosphereGpu make_atmosphere_gpu(const ecs::SkyAtmosphere& sky, const std::array<f32, 3>& sun,
                                  f32 camera_altitude_m) noexcept {
    const f32 bottom = sky.planet_radius_km;
    const f32 alt_km = std::clamp(pbr_detail::finite_or(camera_altitude_m, 0.0f) * 0.001f, 0.05f, 0.95f * sky.atmosphere_height_km);
    const Vec3 l = pbr_detail::unit_or(sun, glm::normalize(Vec3(0.4f, 0.8f, 0.3f)));
    // Moonlit night floor so ambient never collapses to exact black after sunset.
    const f32 elev = std::asin(std::clamp(l.y, -1.0f, 1.0f));
    const f32 night = sky.moon_intensity * moon_weight(elev) * sky.sun_intensity * 0.01f;
    AtmosphereGpu g{};
    g.radii = {bottom, bottom + sky.atmosphere_height_km, bottom + alt_km, sky.mie_anisotropy};
    g.rayleigh = {sky.rayleigh_scattering[0] * 1000.0f, sky.rayleigh_scattering[1] * 1000.0f,
                  sky.rayleigh_scattering[2] * 1000.0f, sky.mie_scattering * 1000.0f};
    g.ozone = {0.650e-3f * sky.ozone_density, 1.881e-3f * sky.ozone_density, 0.085e-3f * sky.ozone_density,
               sky.mie_scattering * 1.11f * 1000.0f};
    g.sun = {l.x, l.y, l.z, sky.sun_intensity};
    g.night = {night * 0.3f, night * 0.4f, night * 0.7f, 0.0f};
    return g;
}

CloudGpu make_cloud_gpu(const AtmosphereFrame& frame, f32 camera_altitude_m) noexcept {
    const ecs::SkyAtmosphere& s = frame.sky;
    CloudGpu c{};
    c.layer = {s.cloud_base_m, s.cloud_thickness_m, s.cloud_coverage, s.cloud_type};
    c.shape[0] = 0.03f * s.cloud_density;
    c.wind = {frame.cloud_offset_m[0], frame.cloud_offset_m[1], s.planet_radius_km * 1000.0f,
              pbr_detail::finite_or(camera_altitude_m, 0.0f)};
    c.sun = {frame.sun_direction[0], frame.sun_direction[1], frame.sun_direction[2], s.cloud_shadow_strength};
    return c;
}

} // namespace atmosphere

Result<void> PbrPipeline::Impl::init_atmosphere(rhi::IRhiDevice& device) {
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());

    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    const B cb{.binding = 0, .kind = K::ConstantBuffer};
    const B trans{.binding = 1, .is_texture = true, .kind = K::TextureSrv};
    const B ms{.binding = 2, .is_texture = true, .kind = K::TextureSrv};
    const B smp{.binding = 3, .kind = K::Sampler};
    const B out2d{.binding = 4, .is_texture = true, .kind = K::TextureUav};
    const B out3d{.binding = 5, .is_texture = true, .kind = K::TextureUav};
    const std::array<const char*, 4> entries{"cs_transmittance", "cs_multi_scatter", "cs_sky_view", "cs_aerial_perspective"};
    const std::array<std::vector<B>, 4> bindings{{
        {cb, out2d},
        {cb, trans, smp, out2d},
        {cb, trans, ms, smp, out2d},
        {cb, trans, ms, smp, out3d},
    }};
    for (usize i = 0; i < entries.size(); ++i) {
        auto cs = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "../atmosphere/atmosphere_luts.slang",
                                                 entries[i], rhi::ShaderStage::Compute, entries[i]);
        if (!cs) return std::unexpected(cs.error());
        atmo.lut_cs[i] = *cs;
        auto pso = device.create_compute_pipeline({.compute_shader = *cs, .bindings = bindings[i], .debug_name = entries[i]});
        if (!pso) return std::unexpected(pso.error());
        atmo.lut_pso[i] = *pso;
    }

    auto make = [&](rhi::TextureHandle& t, u32 w, u32 h, u32 d, const char* name) -> Result<void> {
        auto r = device.create_texture(
            {.width = w, .height = h, .depth = d, .format = rhi::Format::RGBA16_FLOAT, .uav = true, .debug_name = name});
        if (!r) return std::unexpected(r.error());
        t = *r;
        return {};
    };
    auto& f = atmo.frame;
    if (auto r = make(f.transmittance_lut, pbr_detail::kTransmittanceW, pbr_detail::kTransmittanceH, 1u, "atmo_transmittance_lut"); !r) return r;
    if (auto r = make(f.multi_scatter_lut, pbr_detail::kMultiScatterSize, pbr_detail::kMultiScatterSize, 1u, "atmo_multi_scatter_lut"); !r) return r;
    if (auto r = make(f.sky_view_lut, pbr_detail::kSkyViewW, pbr_detail::kSkyViewH, 1u, "atmo_sky_view_lut"); !r) return r;
    constexpr u32 ap = atmosphere::kAerialSlices;
    if (auto r = make(f.aerial_perspective, ap, ap, ap, "atmo_aerial_perspective"); !r) return r;

    if (auto r = init_clouds(device, **compiler, *dir); !r) return r;
    if (auto r = init_sky_ibl(device, **compiler, *dir); !r) return r;
    atmo.shaders_ready = true;
    return {};
}

void PbrPipeline::Impl::destroy_atmosphere(rhi::IRhiDevice& device) {
    auto& a = atmo;
    auto& f = a.frame;
    for (rhi::TextureHandle* t : {&f.transmittance_lut, &f.multi_scatter_lut, &f.sky_view_lut, &f.aerial_perspective,
                                  &f.cloud_shape_noise, &f.cloud_detail_noise, &f.cloud_weather, &f.cloud_shadow,
                                  &a.ibl.irradiance, &a.ibl.env[0], &a.ibl.env[1], &a.ibl.prefilter[0],
                                  &a.ibl.prefilter[1], &a.ibl.brdf_lut}) {
        if (t->is_valid()) device.destroy_texture(*t);
    }
    for (auto* arr : {&a.lut_pso, &a.cloud_pso}) {
        for (auto& p : *arr) {
            if (p.is_valid()) device.destroy_compute_pipeline(p);
        }
    }
    for (auto* arr : {&a.lut_cs, &a.cloud_cs}) {
        for (auto& s : *arr) {
            if (s.is_valid()) device.destroy_shader(s);
        }
    }
    if (a.ibl.sh_pso.is_valid()) device.destroy_compute_pipeline(a.ibl.sh_pso);
    for (rhi::PipelineHandle p : {a.ibl.irr_pso, a.ibl.env_pso}) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    for (rhi::ShaderHandle s : {a.ibl.sh_cs, a.ibl.irr_vs, a.ibl.irr_fs, a.ibl.env_fs}) {
        if (s.is_valid()) device.destroy_shader(s);
    }
    if (a.ibl.sh_buffer.is_valid()) device.destroy_buffer(a.ibl.sh_buffer);
    a = {};
}

Result<void> PbrPipeline::set_atmosphere(rhi::IRhiDevice& device, const AtmosphereSettings& settings) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PbrPipeline must be initialized before set_atmosphere.");
    }
    auto& a = impl_->atmo;
    a.settings = settings;
    const ecs::SkyAtmosphere sky = atmosphere::sanitize(settings.sky);
    auto& f = a.frame;
    f.sky = sky;
    f.dynamic_sky = sky.dynamic_sky;
    f.clouds = sky.cloud_enabled;
    f.atmosphere = sky.dynamic_sky || sky.cloud_enabled;
    if (!f.atmosphere) {
        return {};
    }
    if (!a.shaders_ready) {
        if (auto r = impl_->init_atmosphere(device); !r) {
            impl_->destroy_atmosphere(device);
            return r;
        }
        a.settings = settings;
        f.sky = sky;
        f.dynamic_sky = sky.dynamic_sky;
        f.clouds = sky.cloud_enabled;
        f.atmosphere = true;
    }
    const Vec3 l = pbr_detail::unit_or(settings.sun_direction, glm::normalize(Vec3(0.4f, 0.8f, 0.3f)));
    f.sun_direction = {l.x, l.y, l.z};
    f.time_seconds = pbr_detail::finite_or(settings.time_seconds, 0.0f);
    f.cloud_offset_m = {std::fmod(sky.cloud_wind[0] * f.time_seconds, pbr_detail::kCloudWrapM),
                        std::fmod(sky.cloud_wind[1] * f.time_seconds, pbr_detail::kCloudWrapM)};
    if (!std::isfinite(f.cloud_offset_m[0]) || !std::isfinite(f.cloud_offset_m[1])) {
        f.cloud_offset_m = {0.0f, 0.0f};
    }
    // Shadow map centred where the camera's sun ray crosses the cloud base, snapped to texels.
    const Vec3 cam(pbr_detail::finite_or(settings.camera_position[0], 0.0f),
                   pbr_detail::finite_or(settings.camera_position[1], 0.0f),
                   pbr_detail::finite_or(settings.camera_position[2], 0.0f));
    const f32 texel = atmosphere::kCloudShadowExtentM / static_cast<f32>(atmosphere::kCloudShadowSize);
    const Vec2 shift = Vec2(l.x, l.z) / std::max(l.y, 0.1f) * (sky.cloud_base_m - cam.y);
    const Vec2 centre = glm::floor((Vec2(cam.x, cam.z) + shift) / texel + 0.5f) * texel;
    f.cloud_shadow_params = {centre.x, centre.y, 1.0f / atmosphere::kCloudShadowExtentM,
                             (sky.cloud_enabled && l.y > 0.0f) ? sky.cloud_shadow_strength : 0.0f};
    return {};
}

AtmosphereFrame PbrPipeline::atmosphere_frame() const noexcept {
    if (!impl_ || !impl_->atmo.frame.atmosphere) {
        return {};
    }
    AtmosphereFrame f = impl_->atmo.frame;
    f.sky_sh = f.dynamic_sky ? impl_->atmo.ibl.sh_buffer : rhi::BufferHandle{};
    if (!f.clouds) {
        f.cloud_shape_noise = {};
        f.cloud_detail_noise = {};
        f.cloud_weather = {};
        f.cloud_shadow = {};
    }
    return f;
}

u32 PbrPipeline::last_sky_ibl_jobs() const noexcept {
    return impl_ ? impl_->atmo.ibl.last_jobs : 0u;
}

IblResources PbrPipeline::current_ibl() const noexcept {
    if (!impl_) return {};
    if (impl_->atmo.frame.dynamic_sky) {
        if (auto dyn = impl_->sky_ibl(); dyn.has_value()) return *dyn;
    }
    return impl_->last_ibl;
}

PbrPipeline::SunShadowView PbrPipeline::last_sun_shadow() const noexcept {
    if (!impl_) return {};
    return {.csm = impl_->last_csm, .texel = impl_->last_csm_texel, .prefilter_max_mip = impl_->prefilter_max_mip_for(current_ibl())};
}

Result<void> PbrPipeline::render_atmosphere(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                            const PbrCameraData& camera) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PbrPipeline must be initialized before render_atmosphere.");
    }
    auto& a = impl_->atmo;
    a.ibl.last_jobs = 0;
    if (!a.frame.atmosphere || !a.shaders_ready) {
        return {};
    }
    const auto& f = a.frame;
    pbr_detail::AtmoLutConstantsGpu c{
        .atmo = pbr_detail::make_atmosphere_gpu(f.sky, f.sun_direction, camera.position[1]),
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos_m = {camera.position[0], camera.position[1], camera.position[2], 1.0f},
    };
    auto dispatch = [&](u32 entry, u32 w, u32 h, u32 d, const char* name) -> Result<void> {
        c.dims = {w, h, d, 0u};
        auto cb = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(c));
        if (!cb) return std::unexpected(cb.error());
        cmd_list.set_compute_pipeline(a.lut_pso[entry]);
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        if (entry > 0u) {
            cmd_list.set_texture(0, 1, f.transmittance_lut);
            cmd_list.set_sampler(0, 3, impl_->linear_clamp_sampler);
        }
        if (entry > 1u) cmd_list.set_texture(0, 2, f.multi_scatter_lut);
        if (entry == 3u) {
            cmd_list.set_storage_texture(0, 5, f.aerial_perspective);
        } else {
            const std::array<rhi::TextureHandle, 3> outs{f.transmittance_lut, f.multi_scatter_lut, f.sky_view_lut};
            cmd_list.set_storage_texture(0, 4, outs[entry]);
        }
        cmd_list.dispatch((w + 7u) / 8u, (h + 7u) / 8u, 1u, name);
        return {};
    };
    const ecs::SkyAtmosphere& s = f.sky;
    const u64 key = pbr_detail::hash_floats({s.rayleigh_scattering[0], s.rayleigh_scattering[1], s.rayleigh_scattering[2],
                                             s.mie_scattering, s.planet_radius_km, s.atmosphere_height_km, s.ozone_density});
    if (key != a.static_lut_key) {
        if (auto r = dispatch(0u, pbr_detail::kTransmittanceW, pbr_detail::kTransmittanceH, 1u, "atmo_transmittance_lut"); !r) return r;
        if (auto r = dispatch(1u, pbr_detail::kMultiScatterSize, pbr_detail::kMultiScatterSize, 1u, "atmo_multi_scatter_lut"); !r) return r;
        a.static_lut_key = key;
    }
    if (auto r = dispatch(2u, pbr_detail::kSkyViewW, pbr_detail::kSkyViewH, 1u, "atmo_sky_view_lut"); !r) return r;
    if (f.dynamic_sky) { // clouds-only frames never sample the aerial perspective froxels
        constexpr u32 ap = atmosphere::kAerialSlices;
        if (auto r = dispatch(3u, ap, ap, ap, "atmo_aerial_perspective"); !r) return r;
    }
    if (f.clouds) {
        if (auto r = impl_->record_clouds(device, cmd_list, camera); !r) return r;
    }
    if (f.dynamic_sky) {
        return impl_->record_sky_ibl(device, cmd_list, c.atmo);
    }
    return {};
}

} // namespace yr::render
