// Phase H-b lens droplets: half-resolution procedural drop map (shaders/postfx/lens_droplets.slang)
// and the tone mapping variant that refracts through it. Pipelines compile on the first frame with
// lens.enabled (so the first drop does not hitch); the map is created and drawn only while something
// is on the lens. Disabled = no pipeline, no texture, no pass, the plain tone mapping pipeline.
#include "postfx_internal.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::postfx_detail {

namespace {

struct alignas(16) LensConstants {
    u32 width = 1;
    u32 height = 1;
    f32 aspect = 1.0f;
    f32 size = 1.0f;
    f32 wet = 0.0f;
    f32 splash = 0.0f;
    f32 dust = 0.0f;
    f32 life = 0.0f;
    f32 flow = 0.0f;
    f32 trickle = 0.0f;
    f32 refraction = 1.0f;
    f32 highlight = 1.0f;
    std::array<f32, 2> gravity{0.0f, 1.0f};
    std::array<f32, 2> splash_uv{0.5f, 0.75f};
    u32 seed = 0;
    u32 dust_seed = 0;
    std::array<f32, 2> pad{};
};
static_assert(sizeof(LensConstants) == 80);

[[nodiscard]] f32 finite_clamp(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

[[nodiscard]] Result<void> compile_lens_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;
    LensDroplets& l = state.lens;
    if (auto r = compile_compute_pipeline(device, **compiler, "shaders/postfx/lens_droplets.slang", "cs_lens_droplets",
                                          {B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                                           B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureUav}},
                                          "PostFxLensDropletsPipe", l.map_cs, l.map_pipe, state.reversed_z);
        !r) {
        return r;
    }
    return compile_tonemap_pipeline(device, **compiler, state, true, l.tonemap_cs, l.tonemap_pipe);
}

} // namespace

void destroy_lens_target(rhi::IRhiDevice& device, PostFxState& state) {
    if (state.lens.map.is_valid()) device.destroy_texture(state.lens.map);
    state.lens.map = {};
}

void destroy_lens_pipelines(rhi::IRhiDevice& device, PostFxState& state) {
    LensDroplets& l = state.lens;
    for (rhi::ComputePipelineHandle* p : {&l.map_pipe, &l.tonemap_pipe}) {
        if (p->is_valid()) device.destroy_compute_pipeline(*p);
        *p = {};
    }
    for (rhi::ShaderHandle* s : {&l.map_cs, &l.tonemap_cs}) {
        if (s->is_valid()) device.destroy_shader(*s);
        *s = {};
    }
}

Result<bool> run_lens_droplets_pass(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, PostFxState& state,
                                    const PostFxSettings& settings) {
    const LensDropletsFrame& f = settings.lens;
    LensDroplets& l = state.lens;
    if (!f.enabled || l.compile_failed) return false;
    if (!l.tonemap_pipe.is_valid()) {
        if (auto r = compile_lens_pipelines(device, state); !r) {
            destroy_lens_pipelines(device, state);
            l.compile_failed = true;
            log_warn("PostFx: lens droplet pipeline compile failed, lens droplets disabled: " + r.error().message);
            return false;
        }
    }
    const f32 wet = finite_clamp(f.wet, 0.0f, 1.0f, 0.0f);
    const f32 splash = finite_clamp(f.splash, 0.0f, 1.0f, 0.0f);
    const f32 dust = finite_clamp(f.dust, 0.0f, 1.0f, 0.0f);
    if (!(wet > 0.0f || splash > 0.0f || dust > 0.0f)) return false;
    const u32 w = std::max(1u, (state.width + 1u) / 2u);
    const u32 h = std::max(1u, (state.height + 1u) / 2u);
    if (!l.map.is_valid()) {
        auto t = device.create_texture({.width = w, .height = h, .format = rhi::Format::RGBA16_FLOAT, .uav = true,
                                        .debug_name = "PostFxLensMap"});
        if (!t) return std::unexpected(t.error());
        l.map = *t;
    }
    const f32 glen = std::hypot(f.gravity[0], f.gravity[1]);
    const bool gravity_ok = std::isfinite(glen) && glen > 1e-4f;
    const LensConstants c{
        .width = w,
        .height = h,
        .aspect = static_cast<f32>(state.width) / static_cast<f32>(state.height),
        .size = finite_clamp(f.size, 0.25f, 4.0f, 1.0f),
        .wet = wet,
        .splash = splash,
        .dust = dust,
        .life = finite_clamp(f.life_s, 0.0f, 1.0e6f, 0.0f),
        .flow = finite_clamp(f.flow, 0.0f, 1.0e6f, 0.0f),
        .trickle = finite_clamp(f.trickle, 0.0f, 1.0f, 0.0f),
        .refraction = finite_clamp(f.refraction, 0.0f, 3.0f, 1.0f),
        .highlight = finite_clamp(f.highlight, 0.0f, 4.0f, 1.0f),
        .gravity = gravity_ok ? std::array<f32, 2>{f.gravity[0] / glen, f.gravity[1] / glen} : std::array<f32, 2>{0.0f, 1.0f},
        .splash_uv = {finite_clamp(f.splash_uv[0], -1.0f, 2.0f, 0.5f), finite_clamp(f.splash_uv[1], -1.0f, 2.0f, 0.75f)},
        .seed = f.splash_seed,
        .dust_seed = f.dust_seed,
    };
    auto ubo = upload_ubo_struct(device, state, c);
    if (!ubo) return std::unexpected(ubo.error());
    cmd.set_compute_pipeline(l.map_pipe);
    cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd.set_storage_texture(0, 1, l.map);
    cmd.dispatch(div_ceil(w, 8u), div_ceil(h, 8u), 1u, "PostFx_LensDroplets");
    return true;
}

} // namespace yr::render::postfx_detail
