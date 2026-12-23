// Phase G3-b: vocal-tract synthesis (see formant.hpp).

#include "yunreal/audio_gen/formant.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::audio_gen {

namespace {

using namespace dsp2;

constexpr u32 kControl = 32;      ///< samples between coefficient updates
constexpr usize kMaxFormants = 12;
constexpr f32 kRefTract = 17.5f;

struct Vowel {
    std::string_view name;
    f32 f1, f2, f3;
};
// Typical adult male values (rounded textbook averages).
constexpr std::array<Vowel, 7> kVowels{{{"a", 730, 1090, 2440}, {"e", 530, 1840, 2480}, {"i", 270, 2290, 3010},
                                        {"o", 570, 840, 2410}, {"u", 300, 870, 2240}, {"schwa", 500, 1500, 2500},
                                        {"m", 250, 1000, 2200}}};

[[nodiscard]] f32 gauss(Rng& rng) { return (white(rng) + white(rng) + white(rng)); } // sigma 1

/// Klatt resonator: unity gain at DC.
struct Resonator {
    f32 a = 1.0f, b = 0.0f, c = 0.0f, y1 = 0.0f, y2 = 0.0f;
    void set(f32 fs, f32 hz, f32 bw) {
        const f32 r = std::exp(-kPi * bw / fs);
        c = -r * r;
        b = 2.0f * r * std::cos(kTwoPi * hz / fs);
        a = 1.0f - b - c;
    }
    [[nodiscard]] f32 run(f32 x) {
        const f32 y = a * x + b * y1 + c * y2;
        y2 = y1;
        y1 = y;
        return y;
    }
};

struct Control {
    f32 f0, f1, f2, f3, voiced, breath, hiss, gain;
};

[[nodiscard]] Control control_of(const VocalKey& k) {
    Control c{k.f0, k.f1, k.f2, k.f3, k.voiced, k.breath, k.hiss, k.gain};
    if (k.f1 <= 0.0f) {
        for (const Vowel& v : kVowels) {
            if (v.name == k.vowel) c.f1 = v.f1, c.f2 = v.f2, c.f3 = v.f3;
        }
    }
    return c;
}

[[nodiscard]] Control mix(const Control& a, const Control& b, f32 t) {
    const auto lin = [t](f32 x, f32 y) { return x + (y - x) * t; };
    const auto log = [t](f32 x, f32 y) { return x * std::pow(y / x, t); };
    return {log(a.f0, b.f0), log(a.f1, b.f1), log(a.f2, b.f2), log(a.f3, b.f3),
            lin(a.voiced, b.voiced), lin(a.breath, b.breath), lin(a.hiss, b.hiss), lin(a.gain, b.gain)};
}

/// Glottal flow derivative of one cycle (closure peak -1) and the flow (0..1).
struct Glottis {
    f32 period = 0.01f;
    f32 amp = 1.0f;
    f32 t = 0.0f;
    bool odd = false;

    void next_cycle(const VocalPreset& p, f32 f0, Rng& rng) {
        t = (std::max)(0.0f, t - period);
        odd = !odd;
        period = (1.0f + std::clamp(p.jitter * gauss(rng), -0.3f, 0.3f)) / f0;
        amp = std::clamp(1.0f + p.shimmer * gauss(rng), 0.1f, 2.0f);
        if (odd) {
            amp *= 1.0f - 0.75f * p.subharmonic;
            period *= 1.0f + 0.08f * p.subharmonic;
        }
    }
    [[nodiscard]] std::pair<f32, f32> eval(f32 open_quotient) const {
        const f32 open = open_quotient * period;
        const f32 tp = open * 0.7f, tn = open * 0.3f, ta = 0.012f * period;
        if (t < tp) {
            const f32 w = kPi * t / tp;
            return {tn / tp * std::sin(w), 0.5f - 0.5f * std::cos(w)};
        }
        if (t < open) {
            const f32 w = 0.5f * kPi * (t - tp) / tn;
            return {-std::sin(w), std::cos(w)};
        }
        return {-std::exp(-(t - open) / ta), 0.0f};
    }
};

} // namespace

Result<audio::PcmSnapshot> render_vocal(const VocalPreset& preset, u32 sample_rate, u64 seed) {
    if (preset.keys.empty() || !(preset.seconds > 0.0f) || preset.seconds > 20.0f || !(preset.tract_cm >= 5.0f) ||
        preset.tract_cm > 300.0f || sample_rate < 8000 || sample_rate > 192000) {
        return make_error(ErrorCode::InvalidArgument, "Vocal preset needs keys, 0 < seconds <= 20, tract_cm 5..300.", preset.name);
    }
    const f32 fs = static_cast<f32>(sample_rate);
    Rng rng(seed * 0x9E3779B97F4A7C15ull + 0x3bu);
    const f32 v = preset.variation;
    const f32 pitch_var = std::exp2(v * 1.5f * white(rng));
    const f32 length_var = 1.0f + 2.0f * v * white(rng);
    const std::array<f32, 3> formant_var{1.0f + v * white(rng), 1.0f + v * white(rng), 1.0f + v * white(rng)};
    const usize frames = static_cast<usize>(preset.seconds * length_var * fs);
    const f32 scale = kRefTract / preset.tract_cm;

    std::vector<Control> keys;
    for (const VocalKey& k : preset.keys) keys.push_back(control_of(k));

    audio::PcmSnapshot pcm{.sample_rate = sample_rate, .channels = 1};
    pcm.samples.resize(frames);
    std::array<Resonator, kMaxFormants> tract;
    usize formants = 0;
    Glottis glottis;
    OnePole tilt, wander, rough;
    Biquad hiss_band, rumble;
    hiss_band.set(fs, preset.hiss_hz, 1.2f, 2);
    rumble.set(fs, 25.0f, 0.7f, 1);
    const f32 tilt_c = OnePole::coef(fs, preset.tilt_hz), slow_c = OnePole::coef(fs / kControl, 3.0f);
    const f32 rough_c = OnePole::coef(fs / kControl, 90.0f);
    f32 growl_phase = rng.next_f32();
    f32 growl_gain = 1.0f;
    Control c = keys.front();
    usize segment = 0;
    f32 peak = 0.0f;

    for (usize n = 0; n < frames; ++n) {
        if (n % kControl == 0) {
            const f32 at = static_cast<f32>(n) / static_cast<f32>(frames);
            while (segment + 1 < keys.size() && at >= preset.keys[segment + 1].at) ++segment;
            if (segment + 1 < keys.size() && at > preset.keys[segment].at) {
                const f32 a = preset.keys[segment].at, b = preset.keys[segment + 1].at;
                const f32 t = std::clamp((at - a) / (std::max)(b - a, 1e-4f), 0.0f, 1.0f);
                c = mix(keys[segment], keys[segment + 1], t * t * (3.0f - 2.0f * t));
            } else {
                c = keys[segment];
            }
            // Slow pitch drift, and the beating of the ventricular folds.
            c.f0 *= pitch_var * (1.0f + 0.25f * wander.lp(white(rng), slow_c));
            const f32 r = rough.lp(white(rng), rough_c);
            growl_phase += preset.growl_hz * (1.0f + 0.8f * r) * kControl / fs;
            growl_phase -= std::floor(growl_phase);
            const f32 fold = 0.5f - 0.5f * std::cos(kTwoPi * growl_phase);
            growl_gain = 1.0f - preset.growl * (0.8f * fold * fold);
            // Tube resonances: the vowel's three, then one per 1 kHz (at 17.5 cm).
            formants = 0;
            for (usize i = 0; i < kMaxFormants; ++i) {
                const f32 base = i == 0 ? c.f1 * formant_var[0] : i == 1 ? c.f2 * formant_var[1] : i == 2 ? c.f3 * formant_var[2]
                                                                 : 3500.0f + 1000.0f * static_cast<f32>(i - 3);
                const f32 hz = base * scale;
                if (hz > fs * 0.42f) break;
                const f32 bw = (50.0f + 0.045f * base) * std::sqrt(scale) * preset.bandwidth;
                tract[formants++].set(fs, hz, bw);
            }
        }
        if (glottis.t >= glottis.period || n == 0) glottis.next_cycle(preset, (std::max)(c.f0, 5.0f), rng);
        const auto [derivative, flow] = glottis.eval(std::clamp(preset.open_quotient, 0.2f, 0.95f));
        glottis.t += 1.0f / fs;
        const f32 noise = white(rng);
        const f32 source = tilt.lp(derivative * glottis.amp * c.voiced * growl_gain, tilt_c)
                           + noise * c.breath * (0.35f + 0.65f * (c.voiced > 0.0f ? flow : 1.0f)) * (0.5f + 0.5f * growl_gain);
        f32 x = source;
        for (usize i = 0; i < formants; ++i) x = tract[i].run(x);
        x += hiss_band.run(noise) * c.hiss * growl_gain;
        x = rumble.run(x) * c.gain;
        pcm.samples[n] = x;
        peak = (std::max)(peak, std::abs(x));
    }
    if (!(peak > 1e-6f) || !std::isfinite(peak)) return make_error(ErrorCode::InvalidArgument, "Vocal preset renders silence.", preset.name);

    const usize fade_in = (std::min)(frames / 4, static_cast<usize>(0.004f * fs)), fade_out = (std::min)(frames / 4, static_cast<usize>(0.03f * fs));
    f32 after = 0.0f;
    for (usize n = 0; n < frames; ++n) {
        f32 x = pcm.samples[n] / peak;
        if (preset.drive > 0.0f) x = std::tanh(x * (1.0f + preset.drive));
        if (n < fade_in) x *= static_cast<f32>(n) / static_cast<f32>(fade_in);
        if (n >= frames - fade_out) x *= static_cast<f32>(frames - 1 - n) / static_cast<f32>(fade_out);
        pcm.samples[n] = x;
        after = (std::max)(after, std::abs(x));
    }
    for (f32& x : pcm.samples) x *= 0.5f / after;
    return pcm;
}

} // namespace yr::audio_gen
