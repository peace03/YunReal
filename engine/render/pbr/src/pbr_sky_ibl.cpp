// ECR-G07 dynamic IBL for dynamic_sky: diffuse from the Sky-SH every frame (32^2 irradiance cube,
// E / pi), specular from a front / back pair of env (128) + prefilter (256, 6 mips) cubes. The back
// set is rebuilt kSkyIblJobsPerFrame jobs per frame (6 env faces, then 36 prefilter mip faces) and
// swapped in when complete; the first frame, a parameter change or a sun jump > 10 deg rebuild it
// in one go (an intended spike). Fixed allocations, never wait_idle.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>

namespace yr::render {

namespace {

/// Parameters whose change forces a full (42-job) specular refresh. sun_intensity is left out (the
/// irradiance-alpha luminance ratio rescales the specular set) and cloud_coverage is quantized to
/// quarter steps (finer, continuous drifts are picked up by the next round-robin cycle).
[[nodiscard]] u64 sky_ibl_key(const ecs::SkyAtmosphere& s) noexcept {
    u64 h = 1469598103934665603ull;
    for (const f32 v : {s.rayleigh_scattering[0], s.rayleigh_scattering[1], s.rayleigh_scattering[2], s.mie_scattering,
                        s.mie_anisotropy, s.planet_radius_km, s.atmosphere_height_km, s.ozone_density,
                        s.cloud_enabled ? std::round(s.cloud_coverage * 4.0f) : -1.0f}) {
        h = (h ^ std::bit_cast<u32>(v)) * 1099511628211ull;
    }
    return h | 1ull;
}

constexpr f32 kFullRefreshCos = 0.98480775f; // cos(10 deg)
/// 9 L2 coefficients + [9] front-set sky DC, [10] back-set (cycle) sky DC, [11] x: specular scale.
constexpr u32 kShBufferBytes = 12u * 16u;

} // namespace

Result<void> PbrPipeline::Impl::init_sky_ibl(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                             const std::filesystem::path& shader_dir) {
    auto& s = atmo.ibl;
    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    auto compile = [&](rhi::ShaderHandle& dst, std::string_view file, std::string_view entry, rhi::ShaderStage stage) -> Result<void> {
        auto r = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, file, entry, stage, entry);
        if (!r) return std::unexpected(r.error());
        dst = *r;
        return {};
    };
    if (auto r = compile(s.sh_cs, "sky_sh.slang", "cs_sky_sh", rhi::ShaderStage::Compute); !r) return r;
    if (auto r = compile(s.irr_vs, "sky_sh.slang", "vs_main", rhi::ShaderStage::Vertex); !r) return r;
    if (auto r = compile(s.irr_fs, "sky_sh.slang", "fs_irradiance", rhi::ShaderStage::Fragment); !r) return r;
    if (auto r = compile(s.env_fs, "ibl_env.slang", "fs_sky", rhi::ShaderStage::Fragment); !r) return r;

    auto sh = device.create_compute_pipeline({
        .compute_shader = s.sh_cs,
        .bindings = {B{.binding = 0, .kind = K::ConstantBuffer}, B{.binding = 1, .is_texture = true, .kind = K::TextureSrv},
                     B{.binding = 2, .kind = K::Sampler}, B{.binding = 3, .kind = K::StorageBufferUav}},
        .debug_name = "sky_sh_project",
    });
    if (!sh) return std::unexpected(sh.error());
    s.sh_pso = *sh;
    auto graphics = [&](rhi::ShaderHandle vs, rhi::ShaderHandle fs, std::vector<B> bindings, const char* name) {
        return device.create_graphics_pipeline({
            .vertex_shader = vs,
            .fragment_shader = fs,
            .bindings = std::move(bindings),
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = name,
        });
    };
    auto irr = graphics(s.irr_vs, s.irr_fs,
                        {B{.binding = 0, .kind = K::ConstantBuffer}, B{.binding = 4, .kind = K::StorageBufferSrv}},
                        "sky_sh_irradiance_pso");
    if (!irr) return std::unexpected(irr.error());
    s.irr_pso = *irr;
    auto env = graphics(ibl_env_vs, s.env_fs,
                        {B{.binding = 0, .kind = K::ConstantBuffer}, B{.binding = 1, .is_texture = true, .kind = K::TextureSrv},
                         B{.binding = 2, .kind = K::Sampler}},
                        "sky_ibl_env_pso");
    if (!env) return std::unexpected(env.error());
    s.env_pso = *env;

    auto buf = device.create_buffer({.size_bytes = kShBufferBytes, .storage_buffer = true, .debug_name = "sky_sh_coefficients"});
    if (!buf) return std::unexpected(buf.error());
    s.sh_buffer = *buf;
    auto cube = [&](rhi::TextureHandle& t, u32 size, u32 mips, const char* name) -> Result<void> {
        auto r = device.create_texture({.width = size, .height = size, .mip_levels = mips, .format = rhi::Format::RGBA16_FLOAT,
                                        .render_target = true, .debug_name = name, .array_size = 6, .is_cubemap = true});
        if (!r) return std::unexpected(r.error());
        t = *r;
        return {};
    };
    if (auto r = cube(s.irradiance, pbr_detail::kSkyIblIrradianceSize, 1u, "sky_ibl_irradiance"); !r) return r;
    for (u32 i = 0; i < 2u; ++i) {
        if (auto r = cube(s.env[i], pbr_detail::kSkyIblEnvSize, 1u, "sky_ibl_env"); !r) return r;
        if (auto r = cube(s.prefilter[i], pbr_detail::kSkyIblPrefilterSize, pbr_detail::kSkyIblPrefilterMips, "sky_ibl_prefilter"); !r) return r;
    }
    auto brdf = device.create_texture({.width = 128u, .height = 128u, .format = rhi::Format::RG16_FLOAT, .uav = true,
                                       .debug_name = "sky_ibl_brdf_lut"});
    if (!brdf) return std::unexpected(brdf.error());
    s.brdf_lut = *brdf;
    s.cycle_key = 0;
    return {};
}

std::optional<IblResources> PbrPipeline::Impl::sky_ibl() const noexcept {
    const auto& s = atmo.ibl;
    if (!s.front_valid) return std::nullopt;
    return IblResources{.env_cubemap = s.env[s.front],
                        .irradiance_cubemap = s.irradiance,
                        .prefilter_cubemap = s.prefilter[s.front],
                        .brdf_lut = s.brdf_lut,
                        .is_custom_hdri = false};
}

Result<void> PbrPipeline::Impl::record_sky_ibl(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                               const pbr_detail::AtmosphereGpu& gpu) {
    auto& s = atmo.ibl;
    const auto& f = atmo.frame;
    const f32 overcast = f.clouds ? f.sky.cloud_coverage : 0.0f;

    // Round-robin schedule of this frame (decided first: the SH pass records the cycle's sky level).
    const u64 key = sky_ibl_key(f.sky);
    const Vec3 sun(f.sun_direction[0], f.sun_direction[1], f.sun_direction[2]);
    const Vec3 cycle_sun(s.cycle_sun[0], s.cycle_sun[1], s.cycle_sun[2]);
    const bool full = !s.front_valid || key != s.cycle_key || glm::dot(sun, cycle_sun) < kFullRefreshCos;
    const bool cycle_start = full || s.next_job == 0u;
    if (cycle_start) {
        s.next_job = 0u;
        s.cycle_key = key;
        s.cycle_sun = f.sun_direction;
    }
    const u32 budget = full ? pbr_detail::kSkyIblJobCount : atmosphere::kSkyIblJobsPerFrame;
    const bool completes = s.next_job + budget >= pbr_detail::kSkyIblJobCount;

    // 1. Diffuse: SH projection + 6 irradiance faces, every frame. The irradiance alpha carries the
    // current / front-set sky luminance ratio so the specular IBL follows the sky between swaps.
    pbr_detail::SkyShConstantsGpu shc{.atmo = gpu, .constant_radiance = atmo.settings.sh_constant_radiance,
                                      .cloud = {overcast, 0.0f, 0.0f, 0.0f},
                                      .face = {0u, (cycle_start ? 1u : 0u) | (completes ? 2u : 0u), 0u, 0u}};
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(shc));
    if (!cb) return std::unexpected(cb.error());
    cmd_list.set_compute_pipeline(s.sh_pso);
    cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd_list.set_texture(0, 1, f.sky_view_lut);
    cmd_list.set_sampler(0, 2, linear_clamp_sampler);
    cmd_list.set_storage_buffer(0, 3, s.sh_buffer, 0, kShBufferBytes);
    cmd_list.dispatch(1u, 1u, 1u, "sky_sh_project");
    for (u32 face = 0; face < 6u; ++face) {
        shc.face[0] = face;
        auto fcb = ubo_arena.upload(device, pbr_detail::as_bytes(shc));
        if (!fcb) return std::unexpected(fcb.error());
        cmd_list.begin_render_pass({
            .color_targets = {s.irradiance},
            .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
            .width = pbr_detail::kSkyIblIrradianceSize,
            .height = pbr_detail::kSkyIblIrradianceSize,
            .debug_name = "sky_sh_irradiance_face",
            .color_mip_level = 0,
            .color_array_slice = face,
        });
        cmd_list.set_pipeline(s.irr_pso);
        cmd_list.set_uniform_buffer(0, 0, fcb->buffer, fcb->offset_bytes, fcb->size_bytes);
        cmd_list.set_storage_buffer(0, 4, s.sh_buffer, 0, kShBufferBytes);
        cmd_list.draw({.vertex_count = 3});
        cmd_list.end_render_pass();
    }

    // 2. Specular: round-robin jobs on the back set.
    if (!s.front_valid) {
        // BRDF LUT once (the dynamic set never depends on a bake_ibl call).
        pbr_detail::IblBrdfConstantsGpu bc{.width = 128u, .height = 128u, .sample_count = 128u};
        auto bcb = ubo_arena.upload(device, pbr_detail::as_bytes(bc));
        if (!bcb) return std::unexpected(bcb.error());
        cmd_list.set_compute_pipeline(ibl_brdf_pso);
        cmd_list.set_uniform_buffer(0, 0, bcb->buffer, bcb->offset_bytes, bcb->size_bytes);
        cmd_list.set_storage_texture(0, 1, s.brdf_lut, 0, 0);
        cmd_list.dispatch(16u, 16u, 1u, "sky_ibl_brdf_lut");
    }
    const u32 back = s.front_valid ? 1u - s.front : s.front;
    // Sun used by the whole cycle, so every face of one set agrees.
    pbr_detail::IblEnvConstantsGpu env_c{.atmo = gpu, .cloud = {overcast, 0.0f, 0.0f, 0.0f}};
    env_c.atmo.sun = {s.cycle_sun[0], s.cycle_sun[1], s.cycle_sun[2], gpu.sun[3]};
    u32 jobs = 0;
    while (jobs < budget && s.next_job < pbr_detail::kSkyIblJobCount) {
        const u32 job = s.next_job++;
        ++jobs;
        if (job < 6u) {
            env_c.face_index = job;
            auto ecb = ubo_arena.upload(device, pbr_detail::as_bytes(env_c));
            if (!ecb) return std::unexpected(ecb.error());
            cmd_list.begin_render_pass({
                .color_targets = {s.env[back]},
                .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
                .width = pbr_detail::kSkyIblEnvSize,
                .height = pbr_detail::kSkyIblEnvSize,
                .debug_name = "sky_ibl_env_face",
                .color_mip_level = 0,
                .color_array_slice = job,
            });
            cmd_list.set_pipeline(s.env_pso);
            cmd_list.set_uniform_buffer(0, 0, ecb->buffer, ecb->offset_bytes, ecb->size_bytes);
            cmd_list.set_texture(0, 1, f.sky_view_lut);
            cmd_list.set_sampler(0, 2, linear_clamp_sampler);
            cmd_list.draw({.vertex_count = 3});
            cmd_list.end_render_pass();
            continue;
        }
        const u32 mip = (job - 6u) / 6u;
        const u32 face = (job - 6u) % 6u;
        const u32 dim = (std::max)(pbr_detail::kSkyIblPrefilterSize >> mip, 1u);
        const pbr_detail::IblPrefilterConstantsGpu pc{
            .face_index = face,
            .roughness = static_cast<f32>(mip) / static_cast<f32>(pbr_detail::kSkyIblPrefilterMips - 1u),
            .sample_count = mip == 0u ? 32u : 128u,
            .env_resolution = static_cast<f32>(pbr_detail::kSkyIblEnvSize),
        };
        auto pcb = ubo_arena.upload(device, pbr_detail::as_bytes(pc));
        if (!pcb) return std::unexpected(pcb.error());
        cmd_list.begin_render_pass({
            .color_targets = {s.prefilter[back]},
            .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
            .width = dim,
            .height = dim,
            .debug_name = "sky_ibl_prefilter_face",
            .color_mip_level = mip,
            .color_array_slice = face,
        });
        cmd_list.set_pipeline(ibl_prefilter_pso);
        cmd_list.set_uniform_buffer(0, 0, pcb->buffer, pcb->offset_bytes, pcb->size_bytes);
        cmd_list.set_texture(0, 1, s.env[back]);
        cmd_list.set_sampler(0, 2, linear_clamp_sampler);
        cmd_list.draw({.vertex_count = 3});
        cmd_list.end_render_pass();
    }
    s.last_jobs = jobs;
    if (s.next_job >= pbr_detail::kSkyIblJobCount) {
        s.front = back;
        s.front_valid = true;
        s.next_job = 0u;
    }
    return {};
}

} // namespace yr::render
