// ECR-G05 FFT spectrum waves: the initial spectrum h0 is built on the CPU (deterministic, uploaded
// only when its parameters change); every frame three compute passes evolve it to h(k, t), run the
// 256-point inverse FFT along rows then columns in groupshared memory and resolve displacement and
// slope into two RGBA16F Texture2DArrays the water shader samples (same bindings as Gerstner mode).
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

namespace yr::render {

namespace water {

namespace {

constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;
constexpr f32 kCascadeRatio = 7.3f;
constexpr f32 kBandStartCycles = 6.0f; // cascade c > 0 owns |k| >= 6 cycles per tile

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

[[nodiscard]] u32 mix32(u32 x) noexcept {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

/// Standard normal pair (Box-Muller) from a texel id.
[[nodiscard]] Vec2 gaussian2(u32 seed, u32 id) noexcept {
    const u32 a = mix32(seed * 0x9e3779b9u ^ mix32(id));
    const u32 b = mix32(a ^ 0x85ebca6bu);
    const f32 u1 = (static_cast<f32>(a >> 8u) + 1.0f) * (1.0f / 16777217.0f);
    const f32 u2 = static_cast<f32>(b >> 8u) * (1.0f / 16777216.0f);
    const f32 r = std::sqrt(-2.0f * std::log(u1));
    return Vec2(r * std::cos(kTwoPi * u2), r * std::sin(kTwoPi * u2));
}

/// Directional wavenumber spectrum (unnormalized): JONSWAP-shaped, or Phillips (Tessendorf 2001,
/// L = 1 / (sqrt 2 kp), small waves below L / 1000 suppressed).
[[nodiscard]] f32 spectrum(Vec2 k, f32 kp, Vec2 wind, f32 spread_exp, bool phillips) noexcept {
    const f32 kl = glm::length(k);
    if (kl < 1e-6f) {
        return 0.0f;
    }
    f32 radial = 0.0f;
    if (phillips) {
        const f32 big_l = 1.0f / (std::numbers::sqrt2_v<f32> * kp);
        const f32 small_l = big_l * 1e-3f;
        radial = std::exp(-1.0f / (kl * big_l * kl * big_l) - kl * kl * small_l * small_l) / (kl * kl * kl * kl);
    } else {
        const f32 r = std::sqrt(kl / kp) - 1.0f;
        const f32 sigma = kl <= kp ? 0.07f : 0.09f;
        const f32 peak = std::pow(3.3f, std::exp(-(r * r) / (2.0f * sigma * sigma)));
        radial = std::exp(-1.25f * (kp / kl) * (kp / kl)) / (kl * kl * kl * kl) * peak;
    }
    // cos^2s(half angle to the wind): a smooth single-lobe spreading, 0 straight upwind.
    const f32 half_cos = std::sqrt(std::max(0.5f * (1.0f + glm::dot(k / kl, wind)), 0.0f));
    return radial * std::pow(half_cos, 2.0f * spread_exp);
}

} // namespace

std::array<f32, kFftCascades> fft_cascade_lengths(const PbrWaterData& w) noexcept {
    const f32 l0 = std::clamp(4.0f * finite_or(sea_state(w).wavelength_m, 40.0f), 16.0f, 4000.0f);
    return {l0, l0 / kCascadeRatio, l0 / (kCascadeRatio * kCascadeRatio)};
}

std::array<f32, kFftCascades> fft_cascade_wavelengths(const PbrWaterData& w) noexcept {
    const auto lengths = fft_cascade_lengths(w);
    const f32 dominant = std::max(finite_or(sea_state(w).wavelength_m, 40.0f), 0.1f);
    return {std::min(dominant, lengths[0]), lengths[1] / kBandStartCycles, lengths[2] / kBandStartCycles};
}

std::vector<f32> build_fft_h0(const PbrWaterData& w) {
    constexpr u32 n = kFftSize;
    const auto lengths = fft_cascade_lengths(w);
    const SeaState state = sea_state(w);
    const bool phillips = w.wave_spectrum == WaterSpectrum::Phillips;
    const f32 kp = kTwoPi / std::max(finite_or(state.wavelength_m, 40.0f), 0.1f);
    const f32 dir = finite_or(w.wind_dir_deg, 0.0f) * (std::numbers::pi_v<f32> / 180.0f);
    const Vec2 wind(std::cos(dir), std::sin(dir));
    const f32 spread = std::clamp(finite_or(w.wind_spread, 0.7f), 0.0f, 1.0f);
    const f32 spread_exp = 1.0f + 24.0f * (1.0f - spread) * (1.0f - spread);
    std::vector<f32> out(static_cast<usize>(kFftCascades) * n * n * 4u, 0.0f);
    f64 energy = 0.0;
    for (u32 c = 0; c < kFftCascades; ++c) {
        const f32 dk = kTwoPi / lengths[c];
        const f32 k_lo = c == 0u ? 0.0f : kBandStartCycles * dk;
        const f32 k_hi = c + 1u < kFftCascades ? kBandStartCycles * kTwoPi / lengths[c + 1u]
                                                : std::numeric_limits<f32>::max();
        for (u32 y = 0; y < n; ++y) {
            for (u32 x = 0; x < n; ++x) {
                const Vec2 k = Vec2(static_cast<f32>(x) - 0.5f * n, static_cast<f32>(y) - 0.5f * n) * dk;
                const f32 kl = glm::length(k);
                if (kl < k_lo || kl >= k_hi) continue;
                const f32 amp = std::sqrt(spectrum(k, kp, wind, spread_exp, phillips)) * dk;
                const Vec2 g = gaussian2(w.wave_seed, (c * n + y) * n + x) * amp;
                f32* t = &out[((static_cast<usize>(c) * n + y) * n + x) * 4u];
                t[0] = g.x;
                t[1] = g.y;
                energy += static_cast<f64>(g.x) * g.x + static_cast<f64>(g.y) * g.y;
            }
        }
    }
    // Time-averaged height variance is 2 sum |h0|^2; Hs = 4 sigma.
    const f32 hs = std::max(finite_or(state.hs_m, 0.0f), 0.0f);
    const f32 scale = energy > 0.0 ? static_cast<f32>((0.25 * hs) / std::sqrt(2.0 * energy)) : 0.0f;
    for (u32 c = 0; c < kFftCascades; ++c) {
        for (u32 y = 0; y < n; ++y) {
            for (u32 x = 0; x < n; ++x) {
                f32* t = &out[((static_cast<usize>(c) * n + y) * n + x) * 4u];
                t[0] *= scale;
                t[1] *= scale;
            }
        }
        for (u32 y = 0; y < n; ++y) {
            for (u32 x = 0; x < n; ++x) {
                const f32* m = &out[((static_cast<usize>(c) * n + ((n - y) & (n - 1u))) * n + ((n - x) & (n - 1u))) * 4u];
                f32* t = &out[((static_cast<usize>(c) * n + y) * n + x) * 4u];
                t[2] = m[0];
                t[3] = -m[1];
            }
        }
    }
    return out;
}

} // namespace water

namespace {

[[nodiscard]] u64 spectrum_key(const PbrWaterData& w) noexcept {
    u64 h = 1469598103934665603ull;
    const auto mix = [&h](const void* p, usize size) {
        const auto* b = static_cast<const u8*>(p);
        for (usize i = 0; i < size; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    for (f32 v : {w.wave_height_m, w.wave_length_m, w.wind_dir_deg, w.wind_spread, w.wind_speed_mps, w.fetch_km}) {
        mix(&v, sizeof(v));
    }
    mix(&w.wave_seed, sizeof(w.wave_seed));
    mix(&w.wave_spectrum, sizeof(w.wave_spectrum));
    return h == 0u ? 1u : h;
}

} // namespace

Result<void> PbrPipeline::Impl::init_water_fft(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                               const std::filesystem::path& shader_dir) {
    auto& f = water.fft;
    using K = rhi::BindingKind;
    const std::array<const char*, 3> files{"water_fft_spectrum.slang", "water_fft_butterfly.slang",
                                           "water_fft_resolve.slang"};
    const std::array<std::vector<rhi::ResourceBindingDesc>, 3> bindings{{
        {{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .is_texture = true, .kind = K::TextureSrv},
         {.binding = 2, .is_texture = true, .kind = K::TextureUav}, {.binding = 3, .is_texture = true, .kind = K::TextureUav}},
        {{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .is_texture = true, .kind = K::TextureUav},
         {.binding = 2, .is_texture = true, .kind = K::TextureUav}},
        {{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .is_texture = true, .kind = K::TextureUav},
         {.binding = 2, .is_texture = true, .kind = K::TextureUav}, {.binding = 3, .is_texture = true, .kind = K::TextureUav},
         {.binding = 4, .is_texture = true, .kind = K::TextureUav}, {.binding = 5, .is_texture = true, .kind = K::TextureUav}},
    }};
    for (usize i = 0; i < files.size(); ++i) {
        auto cs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, files[i], "cs_main",
                                                 rhi::ShaderStage::Compute, files[i], desc.reversed_z);
        if (!cs) return std::unexpected(cs.error());
        f.cs[i] = *cs;
        auto pso = device.create_compute_pipeline({.compute_shader = f.cs[i], .bindings = bindings[i],
                                                   .debug_name = files[i]});
        if (!pso) return std::unexpected(pso.error());
        f.pso[i] = *pso;
    }
    return {};
}

void PbrPipeline::Impl::destroy_water_fft_textures(rhi::IRhiDevice& device, pbr_detail::WaterFftState& f) {
    for (rhi::TextureHandle* t : {&f.h0, &f.spec0, &f.spec1, &f.disp, &f.slope, &f.slope_div}) {
        if (t->is_valid()) device.destroy_texture(*t);
        *t = {};
    }
    f.h0_key = 0;
    f.resolved = false;
}

void PbrPipeline::Impl::destroy_water_fft(rhi::IRhiDevice& device) {
    auto& f = water.fft;
    for (auto& p : f.pso) {
        if (p.is_valid()) device.destroy_compute_pipeline(p);
    }
    for (auto& s : f.cs) {
        if (s.is_valid()) device.destroy_shader(s);
    }
    destroy_water_fft_textures(device, f);
    for (auto& e : water.extra_fft) destroy_water_fft_textures(device, e);
    water.extra_fft.clear();
    f = {};
}

Result<void> PbrPipeline::Impl::update_water_fft(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                 const PbrWaterData& w, pbr_detail::WaterFftState& f) {
    const auto& pso = water.fft.pso; // shared pipelines; `f` owns only this body's textures
    constexpr u32 n = water::kFftSize;
    constexpr u32 layers = water::kFftCascades;
    if (!f.h0.is_valid()) {
        // Created on first FFT use only (~10 MB that Gerstner scenes never pay for).
        const auto make = [&](rhi::TextureHandle& t, rhi::Format fmt, bool uav, const char* name) -> Result<void> {
            auto r = device.create_texture(
                {.width = n, .height = n, .format = fmt, .uav = uav, .debug_name = name, .array_size = layers});
            if (!r) return std::unexpected(r.error());
            t = *r;
            return {};
        };
        if (auto r = make(f.h0, rhi::Format::RGBA32_FLOAT, false, "pbr_water_fft_h0"); !r) return r;
        if (auto r = make(f.spec0, rhi::Format::RGBA32_FLOAT, true, "pbr_water_fft_spec0"); !r) return r;
        if (auto r = make(f.spec1, rhi::Format::RGBA32_FLOAT, true, "pbr_water_fft_spec1"); !r) return r;
        if (auto r = make(f.disp, rhi::Format::RGBA16_FLOAT, true, "pbr_water_fft_disp"); !r) return r;
        if (auto r = make(f.slope, rhi::Format::RGBA16_FLOAT, true, "pbr_water_fft_slope"); !r) return r;
        if (auto r = make(f.slope_div, rhi::Format::RGBA16_FLOAT, true, "pbr_water_fft_slope_div"); !r) return r;
        f.h0_key = 0;
    }
    bool spectrum_rebuilt = false;
    if (const u64 key = spectrum_key(w); key != f.h0_key) {
        spectrum_rebuilt = true;
        const std::vector<f32> h0 = water::build_fft_h0(w);
        const usize slice_floats = static_cast<usize>(n) * n * 4u;
        for (u32 c = 0; c < layers; ++c) {
            const std::span<const u8> bytes(reinterpret_cast<const u8*>(h0.data() + c * slice_floats),
                                            slice_floats * sizeof(f32));
            if (auto r = device.upload_texture_slice(f.h0, bytes, 0, c); !r) return r;
        }
        f.h0_key = key;
    }
    const auto lengths = water::fft_cascade_lengths(w);
    const f32 now = pbr_detail::wrapped_water_time(w.time_seconds);
    // 2.5-B3 foam persistence: keep factor exp(-dt / decay) of the per-cascade Jacobian minimum. A new
    // spectrum, the first frame or a clock jump (> 0.25 s, or backwards past the loop) resets it.
    f32 persist = -1.0f;
    if (std::isfinite(w.foam_decay_s) && w.foam_decay_s > 0.0f) {
        f32 dt = f.foam_time < 0.0f ? -1.0f : now - f.foam_time;
        if (dt < 0.0f && f.foam_time >= 0.0f) dt += water::kRepeatSeconds; // wrapped loop
        // dt == 0 (paused clock) keeps the foam as it is.
        persist = (spectrum_rebuilt || dt < 0.0f || dt > 0.25f) ? 0.0f : std::exp(-dt / w.foam_decay_s);
        f.foam_time = now;
    } else {
        f.foam_time = -1.0f;
    }
    pbr_detail::WaterFftConstantsGpu c{
        .lengths_time = {lengths[0], lengths[1], lengths[2], now},
        .params = {std::isfinite(w.wave_speed_scale) ? std::max(w.wave_speed_scale, 0.0f) : 1.0f, 0.0f,
                   std::clamp(std::isfinite(w.choppiness) ? std::max(w.choppiness, 0.0f) : 0.0f, 0.0f, 2.0f), persist},
        .weather = {std::isfinite(w.amplitude_scale) ? std::clamp(w.amplitude_scale, 0.0f, 4.0f) : 1.0f, 0.0f, 0.0f, 0.0f},
    };
    constexpr u32 all = std::numeric_limits<u32>::max();
    auto bind_cb = [&]() -> Result<void> {
        auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
        if (!cb) return std::unexpected(cb.error());
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        return {};
    };
    // h0 -> h(k, t) and its derivative spectra, packed two real fields per complex channel.
    cmd_list.set_compute_pipeline(pso[0]);
    if (auto r = bind_cb(); !r) return r;
    cmd_list.set_texture(0, 1, f.h0);
    cmd_list.set_storage_texture(0, 2, f.spec0, 0, all);
    cmd_list.set_storage_texture(0, 3, f.spec1, 0, all);
    cmd_list.dispatch(n / 16u, n / 16u, layers, "pbr_water_fft_spectrum");
    // In-place inverse FFT: one thread group per row, then per column, of every cascade.
    for (u32 axis = 0; axis < 2u; ++axis) {
        c.params[1] = static_cast<f32>(axis);
        cmd_list.set_compute_pipeline(pso[1]);
        if (auto r = bind_cb(); !r) return r;
        cmd_list.set_storage_texture(0, 1, f.spec0, 0, all);
        cmd_list.set_storage_texture(0, 2, f.spec1, 0, all);
        cmd_list.dispatch(n, 1u, layers, axis == 0u ? "pbr_water_fft_rows" : "pbr_water_fft_columns");
    }
    cmd_list.set_compute_pipeline(pso[2]);
    if (auto r = bind_cb(); !r) return r;
    cmd_list.set_storage_texture(0, 1, f.spec0, 0, all);
    cmd_list.set_storage_texture(0, 2, f.spec1, 0, all);
    cmd_list.set_storage_texture(0, 3, f.disp, 0, all);
    cmd_list.set_storage_texture(0, 4, f.slope, 0, all);
    cmd_list.set_storage_texture(0, 5, f.slope_div, 0, all);
    cmd_list.dispatch(n / 16u, n / 16u, layers, "pbr_water_fft_resolve");
    f.resolved = true;
    return {};
}

} // namespace yr::render
