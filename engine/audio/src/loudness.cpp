// BS.1770-4 loudness and true peak (moved from the WAV gate, item 215; own implementation).
#include "yunreal/audio/loudness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace yr::audio {

namespace {

struct Biquad {
    f64 b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    f64 z1 = 0, z2 = 0;
    f64 run(f64 x) {
        const f64 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// BS.1770 K-weighting designed for any rate (pre-filter shelf + RLB high-pass).
[[nodiscard]] std::array<Biquad, 2> k_weighting(f64 fs) {
    std::array<Biquad, 2> f{};
    {
        const f64 g = 3.99984385397, fc = 1681.974450955533, q = 0.7071752369554196;
        const f64 a = std::pow(10.0, g / 40.0), w0 = 2.0 * std::numbers::pi * fc / fs;
        const f64 alpha = std::sin(w0) / (2.0 * q), cw = std::cos(w0), sa = 2.0 * std::sqrt(a) * alpha;
        const f64 a0 = (a + 1) - (a - 1) * cw + sa;
        f[0].b0 = a * ((a + 1) + (a - 1) * cw + sa) / a0;
        f[0].b1 = -2 * a * ((a - 1) + (a + 1) * cw) / a0;
        f[0].b2 = a * ((a + 1) + (a - 1) * cw - sa) / a0;
        f[0].a1 = 2 * ((a - 1) - (a + 1) * cw) / a0;
        f[0].a2 = ((a + 1) - (a - 1) * cw - sa) / a0;
    }
    {
        const f64 fc = 38.13547087602444, q = 0.5003270373238773;
        const f64 w0 = 2.0 * std::numbers::pi * fc / fs, alpha = std::sin(w0) / (2.0 * q), cw = std::cos(w0);
        const f64 a0 = 1 + alpha;
        f[1].b0 = (1 + cw) / 2 / a0;
        f[1].b1 = -(1 + cw) / a0;
        f[1].b2 = (1 + cw) / 2 / a0;
        f[1].a1 = -2 * cw / a0;
        f[1].a2 = (1 - alpha) / a0;
    }
    return f;
}

} // namespace

f32 integrated_lufs(std::span<const f32> samples, u32 ch, u32 rate) {
    const usize frames = ch > 0 ? samples.size() / ch : 0;
    std::vector<f64> z(frames, 0.0); // sum over channels of K-weighted squares
    for (u32 c = 0; c < (std::min)(ch, 2u); ++c) {
        auto k = k_weighting(rate);
        for (usize i = 0; i < frames; ++i) {
            const f64 y = k[1].run(k[0].run(samples[i * ch + c]));
            z[i] += y * y;
        }
    }
    const usize block = static_cast<usize>(0.4 * rate);
    const usize hop = block / 4;
    std::vector<f64> blocks;
    if (frames < block) {
        f64 s = 0.0;
        for (f64 v : z) s += v;
        if (frames > 0) blocks.push_back(s / static_cast<f64>(frames));
    } else {
        for (usize start = 0; start + block <= frames; start += hop) {
            f64 s = 0.0;
            for (usize i = start; i < start + block; ++i) s += z[i];
            blocks.push_back(s / static_cast<f64>(block));
        }
    }
    const auto lufs = [](f64 ms) { return -0.691 + 10.0 * std::log10((std::max)(ms, 1e-20)); };
    f64 sum = 0.0;
    usize n = 0;
    for (f64 b : blocks) {
        if (lufs(b) > -70.0) { sum += b; ++n; }
    }
    if (n == 0) return -120.0f;
    const f64 rel = lufs(sum / static_cast<f64>(n)) - 10.0;
    sum = 0.0;
    n = 0;
    for (f64 b : blocks) {
        if (lufs(b) > -70.0 && lufs(b) > rel) { sum += b; ++n; }
    }
    return n == 0 ? -120.0f : static_cast<f32>(lufs(sum / static_cast<f64>(n)));
}

f32 true_peak(std::span<const f32> samples, u32 channels, u32 oversample, u32 taps) {
    const u32 over = std::clamp(oversample, 2u, 16u), n = std::clamp(taps, 4u, 128u) & ~1u;
    const i64 half = n / 2;
    std::vector<f64> h(static_cast<usize>(over) * n);
    for (u32 p = 1; p < over; ++p) {
        const f64 frac = static_cast<f64>(p) / over;
        for (u32 t = 0; t < n; ++t) {
            const f64 x = static_cast<f64>(static_cast<i64>(t) - half + 1) - frac; // distance to the tap
            const f64 sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
            h[static_cast<usize>(p) * n + t] = sinc * (0.5 + 0.5 * std::cos(std::numbers::pi * x / static_cast<f64>(half)));
        }
    }
    const i64 frames = channels > 0 ? static_cast<i64>(samples.size() / channels) : 0;
    f64 peak = 0.0;
    for (i64 i = 0; i < frames; ++i) {
        for (u32 c = 0; c < channels; ++c) {
            peak = (std::max)(peak, static_cast<f64>(std::abs(samples[static_cast<usize>(i) * channels + c])));
            if (i + half >= frames || i < half) continue;
            const f32* x = &samples[static_cast<usize>(i - half + 1) * channels + c];
            for (u32 p = 1; p < over; ++p) {
                f64 acc = 0.0;
                for (u32 t = 0; t < n; ++t) acc += h[static_cast<usize>(p) * n + t] * x[static_cast<usize>(t) * channels];
                peak = (std::max)(peak, std::abs(acc));
            }
        }
    }
    return static_cast<f32>(peak);
}

} // namespace yr::audio
