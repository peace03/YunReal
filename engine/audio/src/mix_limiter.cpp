#include "mix_dsp.hpp"

namespace yr::audio::dsp {

void TruePeakLimiter::init(f32 rate, f32 max_lookahead_ms) {
    rate_ = rate;
    capacity_ = 1;
    while (capacity_ < static_cast<u32>(max_lookahead_ms * 0.001f * rate) + kTaps * 2) capacity_ *= 2;
    delay_.assign(static_cast<usize>(capacity_) * 2, 0.0f);
    need_.assign(capacity_, 1.0f);
    box_.assign(capacity_, 1.0f);
    for (u32 p = 0; p < kPhases; ++p) {
        const f32 frac = static_cast<f32>(p) / static_cast<f32>(kPhases);
        f32 sum = 0.0f;
        for (u32 t = 0; t < kTaps; ++t) {
            const f32 x = static_cast<f32>(t) - static_cast<f32>(kTaps / 2 - 1) - frac;
            const f32 px = std::numbers::pi_v<f32> * x;
            const f32 sinc = std::abs(x) < 1e-6f ? 1.0f : std::sin(px) / px;
            fir_[p][t] = sinc * (0.5f + 0.5f * std::cos(px / static_cast<f32>(kTaps / 2)));
            sum += fir_[p][t];
        }
        f32 gain = 0.0f;
        for (f32& c : fir_[p]) gain += std::abs(c /= sum);
        fir_gain_ = p == 0 ? gain : (std::max)(fir_gain_, gain);
    }
    configure(LimiterDesc{});
}

void TruePeakLimiter::configure(const LimiterDesc& desc) {
    desc_ = desc;
    // 0.2 dB below the ceiling covers the detector's residual error (0.17 dB at 8x) and the gain ramp.
    ceiling_ = db_to_gain(std::clamp(desc.ceiling_dbtp, -24.0f, 0.0f) - 0.2f);
    loud_ = ceiling_ / fir_gain_;
    knee_ = db_to_gain(std::clamp(desc.soft_knee_db, -12.0f, 12.0f));
    release_ = 1.0f - std::exp(-2.302585f / (rate_ * std::clamp(desc.release_ms, 5.0f, 2000.0f) * 0.001f));
    const u32 window = std::clamp(static_cast<u32>(desc.lookahead_ms * 0.001f * rate_), 16u, capacity_ - kTaps * 2);
    if (window != window_ || box_sum_ == 0.0) {
        window_ = window;
        std::ranges::fill(box_, env_);
        box_sum_ = static_cast<f64>(env_) * window_;
    }
}

f32 TruePeakLimiter::detect(f32 l, f32 r) {
    // Doubled history: the last kTaps samples are always contiguous.
    hist_pos_ = (hist_pos_ + 1) % kTaps;
    const std::array<f32, 2> x{l, r};
    for (usize c = 0; c < 2; ++c) hist_[c][hist_pos_] = hist_[c][hist_pos_ + kTaps] = x[c];
    quiet_ = (std::max)(std::abs(l), std::abs(r)) > loud_ ? 0 : quiet_ + 1;
    if (quiet_ >= kTaps) {
        quiet_ = kTaps;
        return 0.0f;
    }
    f32 peak = 0.0f;
    for (usize c = 0; c < 2; ++c) {
        const f32* h = &hist_[c][hist_pos_ + 1]; // oldest .. newest
        for (const auto& phase : fir_) {
            __m128 acc = _mm_setzero_ps();
            for (u32 t = 0; t < kTaps; t += 4) acc = _mm_add_ps(acc, _mm_mul_ps(_mm_loadu_ps(h + t), _mm_loadu_ps(&phase[t])));
            acc = _mm_add_ps(acc, _mm_movehl_ps(acc, acc));
            peak = (std::max)(peak, std::abs(_mm_cvtss_f32(_mm_add_ss(acc, _mm_shuffle_ps(acc, acc, 1)))));
        }
    }
    return peak;
}

void TruePeakLimiter::process(f32* s, u32 frames) {
    const u32 mask = capacity_ - 1;
    min_gain_ = 1.0f;
    for (u32 i = 0; i < frames; ++i) {
        f32 l = s[i * 2], r = s[i * 2 + 1];
        if (!std::isfinite(l)) l = 0.0f; // a broken voice must not latch the gain
        if (!std::isfinite(r)) r = 0.0f;
        if (desc_.soft_clip) {
            const auto clip = [k = knee_](f32 x) {
                const f32 a = std::abs(x);
                return a <= k ? x : std::copysign(k + k * std::tanh((a - k) / k), x);
            };
            l = clip(l);
            r = clip(r);
        }
        pos_ = (pos_ + 1) & mask;
        delay_[pos_ * 2] = l;
        delay_[pos_ * 2 + 1] = r;
        const f32 peak = detect(l, r);
        need_[pos_] = desc_.enabled && peak > ceiling_ ? ceiling_ / peak : 1.0f;
        f32 low = 1.0f;
        for (u32 k = 0; k <= window_; ++k) low = (std::min)(low, need_[(pos_ - k) & mask]);
        env_ = low < env_ ? low : env_ + (low - env_) * release_;
        box_sum_ += static_cast<f64>(env_) - box_[(pos_ - window_) & mask];
        box_[pos_] = env_;
        const f32 g = (std::min)(static_cast<f32>(box_sum_ / window_), 1.0f);
        min_gain_ = (std::min)(min_gain_, g);
        const u32 out = (pos_ - latency()) & mask;
        s[i * 2] = delay_[out * 2] * g;
        s[i * 2 + 1] = delay_[out * 2 + 1] * g;
    }
}

} // namespace yr::audio::dsp
