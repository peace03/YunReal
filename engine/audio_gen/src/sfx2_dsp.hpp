#pragma once

// Item 219 (Phase F1): small DSP building blocks of the v2 SFX renderer (own code): RBJ biquads,
// a state-variable filter, PolyBLEP oscillators, envelopes and noise. Header-only, no allocation.

#include "yunreal/core/rng.hpp"
#include "yunreal/core/types.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::audio_gen::dsp2 {

inline constexpr f32 kPi = std::numbers::pi_v<f32>;
inline constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;

[[nodiscard]] inline f32 db_to_gain(f32 db) { return std::pow(10.0f, db / 20.0f); }
[[nodiscard]] inline f32 white(Rng& rng) { return 2.0f * rng.next_f32() - 1.0f; }

/// RBJ cookbook biquad (transposed direct form II).
struct Biquad {
    f32 b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    f32 z1 = 0.0f, z2 = 0.0f;

    void set(f32 fs, f32 hz, f32 q, int kind) { // 0 lowpass, 1 highpass, 2 bandpass (0 dB peak)
        hz = std::clamp(hz, 10.0f, fs * 0.45f);
        q = (std::max)(q, 0.05f);
        const f32 w = kTwoPi * hz / fs, cw = std::cos(w), alpha = std::sin(w) / (2.0f * q);
        const f32 a0 = 1.0f + alpha;
        if (kind == 0) {
            b0 = (1.0f - cw) * 0.5f / a0; b1 = (1.0f - cw) / a0; b2 = b0;
        } else if (kind == 1) {
            b0 = (1.0f + cw) * 0.5f / a0; b1 = -(1.0f + cw) / a0; b2 = b0;
        } else {
            b0 = alpha / a0; b1 = 0.0f; b2 = -alpha / a0;
        }
        a1 = -2.0f * cw / a0;
        a2 = (1.0f - alpha) / a0;
    }
    [[nodiscard]] f32 run(f32 x) {
        const f32 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

/// Chamberlin-free TPT state-variable filter (stable under fast cutoff sweeps).
struct Svf {
    f32 ic1 = 0.0f, ic2 = 0.0f;
    /// Returns {low, band, high}.
    struct Out { f32 lp, bp, hp; };
    [[nodiscard]] Out run(f32 x, f32 fs, f32 hz, f32 q) {
        const f32 g = std::tan(kPi * std::clamp(hz, 10.0f, fs * 0.45f) / fs);
        const f32 k = 1.0f / (std::max)(q, 0.05f);
        const f32 a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const f32 v3 = x - ic2;
        const f32 v1 = a1 * ic1 + a2 * v3;
        const f32 v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return {v2, v1, x - k * v1 - v2};
    }
};

struct OnePole {
    f32 y = 0.0f;
    [[nodiscard]] f32 lp(f32 x, f32 coef) { return y += coef * (x - y); }
    [[nodiscard]] static f32 coef(f32 fs, f32 hz) { return 1.0f - std::exp(-kTwoPi * (std::max)(hz, 1.0f) / fs); }
};

/// PolyBLEP correction for a discontinuity at phase 0 (t in [0,1), dt = hz / fs).
[[nodiscard]] inline f32 poly_blep(f32 t, f32 dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

/// Band-limited oscillator: 0 sine, 1 saw, 2 square (duty), 3 triangle (integrated square).
struct BlepOsc {
    f32 phase = 0.0f;
    f32 tri = 0.0f;
    [[nodiscard]] f32 run(int wave, f32 hz, f32 fs, f32 duty = 0.5f) {
        const f32 dt = std::clamp(hz / fs, 1e-6f, 0.45f);
        f32 s = 0.0f;
        if (wave == 0) {
            s = std::sin(kTwoPi * phase);
        } else if (wave == 1) {
            s = 2.0f * phase - 1.0f - poly_blep(phase, dt);
        } else {
            f32 t2 = phase + (1.0f - duty);
            t2 -= std::floor(t2);
            s = (phase < duty ? 1.0f : -1.0f) + poly_blep(phase, dt) - poly_blep(t2, dt);
            if (wave == 3) { // leaky integration of the band-limited square
                tri = dt * 4.0f * s + (1.0f - 0.002f) * tri;
                s = tri;
            }
        }
        phase += dt;
        phase -= std::floor(phase);
        return s;
    }
};

/// Attack (linear) / hold / exponential decay to -60 dB over decay_s.
[[nodiscard]] inline f32 ahd(f32 t, f32 attack_s, f32 hold_s, f32 decay_s) {
    if (t < 0.0f) return 0.0f;
    if (t < attack_s) return t / (std::max)(attack_s, 1e-6f);
    t -= attack_s;
    if (t < hold_s) return 1.0f;
    t -= hold_s;
    return std::exp(-6.9078f * t / (std::max)(decay_s, 1e-5f));
}

/// Pink-ish noise (Paul Kellet's economy filter, public domain formula).
struct Pink {
    f32 b0 = 0.0f, b1 = 0.0f, b2 = 0.0f;
    [[nodiscard]] f32 run(f32 w) {
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        return (b0 + b1 + b2 + w * 0.1848f) * 0.25f;
    }
};

/// Smooth random walk in [-1, 1] at about `hz` (turbulence, gusts, wobble).
struct SmoothNoise {
    f32 a = 0.0f, b = 0.0f, t = 1.0f;
    [[nodiscard]] f32 run(Rng& rng, f32 hz, f32 fs) {
        t += hz / fs;
        if (t >= 1.0f) {
            t -= std::floor(t);
            a = b;
            b = white(rng);
        }
        const f32 s = t * t * (3.0f - 2.0f * t);
        return a + (b - a) * s;
    }
};

} // namespace yr::audio_gen::dsp2
