// ECR-G07 cloud inputs owned by the PBR pipeline: 128^3 shape / 32^3 detail noise (compute, once),
// the 512^2 weather map (when coverage / type change) and the per-frame 512^2 cloud shadow map that
// deferred lighting, water and volumetric fog multiply into their direct sun term.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <bit>

namespace yr::render {

namespace {

constexpr u32 kNoiseSeed = 0x5EEDu;

} // namespace

Result<void> PbrPipeline::Impl::init_clouds(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                            const std::filesystem::path& shader_dir) {
    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    const B cb{.binding = 0, .kind = K::ConstantBuffer};
    const B out3d{.binding = 5, .is_texture = true, .kind = K::TextureUav};
    const std::array<const char*, 4> entries{"cs_shape_noise", "cs_detail_noise", "cs_weather", "cs_cloud_shadow"};
    const std::array<std::vector<B>, 4> bindings{{
        {cb, out3d},
        {cb, out3d},
        {cb, {.binding = 6, .is_texture = true, .kind = K::TextureUav}},
        {cb,
         {.binding = 1, .is_texture = true, .kind = K::TextureSrv},
         {.binding = 2, .is_texture = true, .kind = K::TextureSrv},
         {.binding = 3, .is_texture = true, .kind = K::TextureSrv},
         {.binding = 4, .kind = K::Sampler},
         {.binding = 7, .is_texture = true, .kind = K::TextureUav}},
    }};
    for (usize i = 0; i < entries.size(); ++i) {
        auto cs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "../clouds/cloud_noise.slang", entries[i],
                                                 rhi::ShaderStage::Compute, entries[i]);
        if (!cs) return std::unexpected(cs.error());
        atmo.cloud_cs[i] = *cs;
        auto pso = device.create_compute_pipeline({.compute_shader = *cs, .bindings = bindings[i], .debug_name = entries[i]});
        if (!pso) return std::unexpected(pso.error());
        atmo.cloud_pso[i] = *pso;
    }
    auto make = [&](rhi::TextureHandle& t, u32 w, u32 h, u32 d, rhi::Format fmt, const char* name) -> Result<void> {
        auto r = device.create_texture({.width = w, .height = h, .depth = d, .format = fmt, .uav = true, .debug_name = name});
        if (!r) return std::unexpected(r.error());
        t = *r;
        return {};
    };
    auto& f = atmo.frame;
    constexpr u32 shape = pbr_detail::kCloudShapeSize;
    constexpr u32 detail = pbr_detail::kCloudDetailSize;
    constexpr u32 weather = pbr_detail::kCloudWeatherSize;
    constexpr u32 shadow = atmosphere::kCloudShadowSize;
    if (auto r = make(f.cloud_shape_noise, shape, shape, shape, rhi::Format::RGBA8_UNORM, "cloud_shape_noise"); !r) return r;
    if (auto r = make(f.cloud_detail_noise, detail, detail, detail, rhi::Format::RGBA8_UNORM, "cloud_detail_noise"); !r) return r;
    if (auto r = make(f.cloud_weather, weather, weather, 1u, rhi::Format::RGBA8_UNORM, "cloud_weather"); !r) return r;
    return make(f.cloud_shadow, shadow, shadow, 1u, rhi::Format::R16_FLOAT, "cloud_shadow");
}

Result<void> PbrPipeline::Impl::record_clouds(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                              const PbrCameraData& camera) {
    const auto& f = atmo.frame;
    pbr_detail::CloudGenConstantsGpu c{
        .cloud = pbr_detail::make_cloud_gpu(f, camera.position[1]),
        .shadow = {f.cloud_shadow_params[0], f.cloud_shadow_params[1], atmosphere::kCloudShadowExtentM, 0.0f},
    };
    auto bind = [&](u32 entry, u32 x, u32 y, u32 z) -> Result<void> {
        c.dims = {x, y, z, kNoiseSeed};
        auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
        if (!cb) return std::unexpected(cb.error());
        cmd_list.set_compute_pipeline(atmo.cloud_pso[entry]);
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        return {};
    };
    if (!atmo.noise_built) {
        constexpr u32 shape = pbr_detail::kCloudShapeSize;
        constexpr u32 detail = pbr_detail::kCloudDetailSize;
        if (auto r = bind(0u, shape, shape, shape); !r) return r;
        cmd_list.set_storage_texture(0, 5, f.cloud_shape_noise);
        cmd_list.dispatch(shape / 4u, shape / 4u, shape / 4u, "cloud_shape_noise");
        if (auto r = bind(1u, detail, detail, detail); !r) return r;
        cmd_list.set_storage_texture(0, 5, f.cloud_detail_noise);
        cmd_list.dispatch(detail / 4u, detail / 4u, detail / 4u, "cloud_detail_noise");
        atmo.noise_built = true;
    }
    const u64 weather_key = ((static_cast<u64>(std::bit_cast<u32>(f.sky.cloud_coverage)) << 32u) |
                             std::bit_cast<u32>(f.sky.cloud_type)) ^ 0x8000000000000001ull;
    if (weather_key != atmo.weather_key) {
        constexpr u32 weather = pbr_detail::kCloudWeatherSize;
        if (auto r = bind(2u, weather, weather, 1u); !r) return r;
        cmd_list.set_storage_texture(0, 6, f.cloud_weather);
        cmd_list.dispatch(weather / 8u, weather / 8u, 1u, "cloud_weather");
        atmo.weather_key = weather_key;
    }
    constexpr u32 shadow = atmosphere::kCloudShadowSize;
    if (auto r = bind(3u, shadow, shadow, 1u); !r) return r;
    cmd_list.set_texture(0, 1, f.cloud_shape_noise);
    cmd_list.set_texture(0, 2, f.cloud_detail_noise);
    cmd_list.set_texture(0, 3, f.cloud_weather);
    cmd_list.set_sampler(0, 4, linear_repeat_sampler);
    cmd_list.set_storage_texture(0, 7, f.cloud_shadow);
    cmd_list.dispatch(shadow / 8u, shadow / 8u, 1u, "cloud_shadow_map");
    return {};
}

} // namespace yr::render
