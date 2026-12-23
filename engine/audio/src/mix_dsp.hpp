#pragma once

// Small DSP blocks of the bus mixer: no allocation after construction, one instance per stream.

#include "yunreal/audio/mixer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include <xmmintrin.h>

namespace yr::audio::dsp {

inline f32 db_to_gain(f32 db) { return std::pow(10.0f, db * 0.05f); }
inline f32 gain_to_db(f32 g) { return g > 1e-6f ? 20.0f * std::log10(g) : -120.0f; }

/// One-pole step towards a target that covers 90% of the way in `ms` when applied every `frames`.
inline f32 approach(f32 ms, u32 frames, f32 rate) {
    return ms > 0.0f ? 1.0f - std::exp(-2.302585f * static_cast<f32>(frames) / (rate * ms * 0.001f)) : 1.0f;
}

/// Flushes denormals while the render thread mixes (decaying filters would otherwise get slow).
struct ScopedFlushDenormals {
    u32 saved = _mm_getcsr();
    ScopedFlushDenormals() { _mm_setcsr(saved | 0x8040u); }
    ~ScopedFlushDenormals() { _mm_setcsr(saved); }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;
};

/// xorshift64*: per-sound random stream.
struct FastRng {
    u64 s = 0x9E3779B97F4A7C15ull;
    explicit FastRng(u64 seed = 1) {
        // splitmix64 scramble, never zero
        u64 z = seed + 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        s = (z ^ (z >> 31)) | 1ull;
    }
    f32 unit() { // [0, 1)
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return static_cast<f32>((s * 0x2545F4914F6CDD1Dull) >> 40) * (1.0f / 16777216.0f);
    }
    f32 bipolar() { return unit() * 2.0f - 1.0f; }
};

/// Topology-preserving Butterworth state variable filter (12 dB/oct), stable under modulation.
struct SvfCoeffs {
    f32 a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = std::numbers::sqrt2_v<f32>;
    void set(f32 hz, f32 rate) {
        const f32 g = std::tan(std::numbers::pi_v<f32> * std::clamp(hz, 10.0f, 0.48f * rate) / rate);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};
struct SvfState {
    f32 ic1 = 0.0f, ic2 = 0.0f;
    f32 lowpass(const SvfCoeffs& c, f32 x) {
        const f32 v3 = x - ic2, v1 = c.a1 * ic1 + c.a2 * v3, v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return v2;
    }
    f32 highpass(const SvfCoeffs& c, f32 x) {
        const f32 v3 = x - ic2, v1 = c.a1 * ic1 + c.a2 * v3, v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return x - c.k * v1 - v2;
    }
};

/// Stereo soft clip + look-ahead true-peak limiter. The gain is the sliding minimum of what every
/// 8x oversampled peak inside the look-ahead needs, smoothed by a moving average of the same length,
/// so it is fully down when the peak leaves the delay line.
class TruePeakLimiter {
public:
    TruePeakLimiter() = default;
    void init(f32 rate, f32 max_lookahead_ms = 5.0f);
    void configure(const LimiterDesc& desc);
    void process(f32* stereo, u32 frames);
    [[nodiscard]] u32 latency() const noexcept { return window_ + kDetectorDelay; }
    [[nodiscard]] f32 min_gain() const noexcept { return min_gain_; } ///< of the last process()

private:
    static constexpr u32 kTaps = 32, kPhases = 8, kDetectorDelay = kTaps / 2;
    f32 detect(f32 l, f32 r);
    f32 loud_ = 0.3f;     ///< below it no reconstructed peak can reach the ceiling
    f32 fir_gain_ = 3.0f; ///< worst case |output| / |input| of the interpolator
    u32 quiet_ = kTaps;   ///< frames since the last sample above loud_
    LimiterDesc desc_{};
    f32 rate_ = 48000.0f, ceiling_ = 0.891f, knee_ = 1.0f, release_ = 0.001f;
    alignas(16) std::array<std::array<f32, kTaps>, kPhases> fir_{};
    std::array<std::array<f32, kTaps * 2>, 2> hist_{};
    u32 hist_pos_ = 0;
    std::vector<f32> delay_; ///< stereo ring
    std::vector<f32> need_;  ///< required gain ring
    std::vector<f32> box_;   ///< smoothed minimum ring
    u32 capacity_ = 0, window_ = 72, pos_ = 0;
    f32 env_ = 1.0f, min_gain_ = 1.0f;
    f64 box_sum_ = 0.0;
};

} // namespace yr::audio::dsp
