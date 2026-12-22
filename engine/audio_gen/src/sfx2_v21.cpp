// Item 226 (Phase F1.5): the v2.1 options. All of it is behind ModalImpact::v21 / render_sfx_v2(v21).
//  - One-shot modal render: modes masked by a stronger neighbour on the ERB scale end early (short
//    fade), modes below 900 Hz / 2.4 kHz run at 1/8 / 1/4 rate and are upsampled (8-tap polyphase;
//    the low-rate phasors start before t = 0, so the onset stays exact).
//  - Sparse tables (casing, bell_bar: fewer than 16 modes): detuned pairs (0.5-6 Hz beating), an
//    attack with cross FM and asymmetric tanh, 2-4 micro bounces with clicks, all-pass diffuser.
//  - Recipe variation: low-discrepancy pitch / density / band jitter, onset offsets, sub phase and
//    wobble, all-pass dispersion, tail peak / notch colouring.

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>

namespace yr::audio_gen::detail2 {

void upsample_add(const f32* src, const f32 (*taps)[8], u32 factor, f32* dst, usize count) {
    for (usize n = 0; n < count; ++n) {
        const f32* s = src + n / factor;
        const f32* h = taps[n % factor];
        for (u32 t = 0; t < 8; ++t) dst[n] += h[t] * s[t];
    }
}

void modal2_block(ModeRun* runs, usize count, u32 chunks, f32* out) {
    for (usize m = 0; m < count; ++m) {
        ModeRun& r = runs[m];
        const u32 end = (std::min)(r.chunks, chunks);
        for (u32 c = 0; c < end; ++c) {
            for (int j = 0; j < 8; ++j) {
                out[c * 8 + j] += r.zr[j];
                const f32 y = r.wr * r.zi[j] - r.wi * r.zr[j];
                r.zr[j] = r.zi[j];
                r.zi[j] = y;
            }
        }
    }
}

namespace {

using namespace dsp2;

constexpr u32 kSparseModes = 16;
constexpr u32 kFadeChunks = 24;  ///< masked modes fade over 192 samples of their own rate
constexpr u32 kPrime8 = 6, kPrime4 = 4; ///< low-rate samples rendered before t = 0

struct Taps {
    f32 h[8][8]{};
};

/// Kaiser-windowed sinc; phase p interpolates at position 3 + p / factor of the eight inputs.
[[nodiscard]] Taps make_taps(u32 factor) {
    const auto bessel = [](f64 x) {
        f64 sum = 1.0, term = 1.0;
        for (int k = 1; k < 24; ++k) {
            term *= (x * x) / (4.0 * k * k);
            sum += term;
        }
        return sum;
    };
    constexpr f64 kBeta = 6.0, pi = std::numbers::pi;
    Taps out;
    for (u32 p = 0; p < factor; ++p) {
        f64 h[8], sum = 0.0;
        for (u32 t = 0; t < 8; ++t) {
            const f64 x = static_cast<f64>(t) - 3.0 - static_cast<f64>(p) / factor;
            const f64 sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(pi * x) / (pi * x);
            const f64 u = x / 4.0;
            h[t] = sinc * bessel(kBeta * std::sqrt((std::max)(0.0, 1.0 - u * u))) / bessel(kBeta);
            sum += h[t];
        }
        for (u32 t = 0; t < 8; ++t) out.h[p][t] = static_cast<f32>(h[t] / sum);
    }
    return out;
}

struct Mode {
    f32 hz, decay, amp;
};

/// Life in samples: down to the -70 dB floor, or until a stronger, slower mode masks it for good
/// (threshold -20 dB at the masker, falling 25 dB/ERB below it and 10 dB/ERB above it).
[[nodiscard]] std::vector<f32> mode_lives(const std::vector<Mode>& modes, f32 fs, f32 frames, std::vector<u8>& masked) {
    f32 amax = 0.0f;
    for (const Mode& m : modes) amax = (std::max)(amax, m.amp);
    const f32 floor = amax * 3.2e-4f;
    std::vector<f32> erb(modes.size()), life(modes.size()), lg(modes.size());
    for (usize i = 0; i < modes.size(); ++i) {
        erb[i] = 21.4f * std::log10(1.0f + 0.00437f * modes[i].hz);
        lg[i] = std::log((std::max)(modes[i].amp, 1e-12f));
    }
    constexpr f32 kNeperPerDb = 0.11512925f;
    masked.assign(modes.size(), 0);
    for (usize i = 0; i < modes.size(); ++i) {
        const Mode& m = modes[i];
        const f32 end = m.amp > floor ? (std::min)(frames, std::log(m.amp / floor) / m.decay * fs) : 0.0f;
        f32 mask_s = std::numeric_limits<f32>::max();
        for (usize j = 0; j < modes.size(); ++j) {
            const Mode& k = modes[j];
            if (j == i || k.decay > m.decay) continue;
            const f32 dz = erb[i] - erb[j];
            // ln(amp_i / threshold): positive = not masked yet.
            const f32 over = lg[i] - lg[j] + kNeperPerDb * (20.0f + (dz > 0.0f ? 10.0f * dz : -25.0f * dz));
            if (over <= 0.0f) {
                mask_s = 0.0f;
                break;
            }
            if (m.decay > k.decay) mask_s = (std::min)(mask_s, over / (m.decay - k.decay));
        }
        const f32 limit = mask_s < end / fs ? mask_s * fs : end;
        masked[i] = limit < end && limit > 0.0f;
        life[i] = limit;
    }
    return life;
}

/// A phasor at rate fs / factor, started `prime` low-rate samples before t = 0.
struct Voice {
    ModeRun run;
    u32 fade = 0;
};

[[nodiscard]] Voice make_voice(const Mode& m, f32 fs, u32 factor, u32 prime, f32 life, bool masked) {
    const f64 w = 2.0 * std::numbers::pi * m.hz / fs, d = static_cast<f64>(m.decay) / fs;
    const f64 step = static_cast<f64>(factor), start = -static_cast<f64>(prime) * step;
    f64 zr = m.amp * std::exp(-d * start) * std::cos(w * start);
    f64 zi = m.amp * std::exp(-d * start) * std::sin(w * start);
    const f64 pr = std::exp(-d * step) * std::cos(w * step), pi = std::exp(-d * step) * std::sin(w * step);
    Voice v{};
    for (int k = 0; k < 16; ++k) {
        (k < 8 ? v.run.zr : v.run.zi)[k % 8] = static_cast<f32>(zi);
        const f64 nr = zr * pr - zi * pi;
        zi = zr * pi + zi * pr;
        zr = nr;
    }
    const f64 r8 = std::exp(-d * step * 8.0);
    v.run.wr = static_cast<f32>(2.0 * r8 * std::cos(w * step * 8.0));
    v.run.wi = static_cast<f32>(r8 * r8);
    const u32 total = life > 0.0f ? static_cast<u32>(std::ceil((static_cast<f32>(prime) + life / static_cast<f32>(factor) + 8.0f) / 8.0f)) : 0u;
    v.fade = masked ? (std::min)(kFadeChunks, total) : 0u;
    v.run.chunks = total - v.fade;
    return v;
}

/// Adds every voice into bus (whole chunks only), then the fading ends of the masked ones.
void render_bus(std::vector<Voice>& voices, std::vector<f32>& bus) {
    const u32 cap = static_cast<u32>(bus.size() / 8);
    std::ranges::sort(voices, std::greater{}, [](const Voice& v) { return v.run.chunks; });
    std::vector<ModeRun> runs;
    runs.reserve(voices.size());
    for (Voice& v : voices) {
        v.run.chunks = (std::min)(v.run.chunks, cap);
        runs.push_back(v.run);
    }
    if (cpu_has_avx2_fma()) {
        modal2_block_avx2(runs.data(), runs.size(), cap, bus.data());
    } else {
        modal2_block(runs.data(), runs.size(), cap, bus.data());
    }
    for (usize k = 0; k < runs.size(); ++k) {
        ModeRun& r = runs[k];
        const u32 fade = (std::min)(voices[k].fade, cap - r.chunks);
        if (fade == 0) continue;
        f32* o = bus.data() + static_cast<usize>(r.chunks) * 8;
        const f32 step = 1.0f / static_cast<f32>(fade * 8);
        f32 gain = 1.0f;
        for (u32 c = 0; c < fade; ++c, o += 8, gain -= 8.0f * step) {
            for (int j = 0; j < 8; ++j) {
                o[j] += r.zr[j] * (gain - step * static_cast<f32>(j));
                const f32 y = r.wr * r.zi[j] - r.wi * r.zr[j];
                r.zr[j] = r.zi[j];
                r.zi[j] = y;
            }
        }
    }
}

void upsample(const std::vector<f32>& src, const Taps& taps, u32 factor, std::vector<f32>& dst, usize count) {
    // src[1 ..] is aligned with dst[0] (kPrime4 / kPrime8 are chosen for this offset).
    if (cpu_has_avx2_fma()) {
        upsample_add_avx2(src.data() + 1, taps.h, factor, dst.data(), count);
    } else {
        upsample_add(src.data() + 1, taps.h, factor, dst.data(), count);
    }
}

[[nodiscard]] usize round8(usize n) { return (n + 7) / 8 * 8; }

void synth(const std::vector<Mode>& modes, f32 fs, usize frames, std::vector<f32>& out) {
    static const Taps t2 = make_taps(2), t4 = make_taps(4);
    std::vector<u8> masked;
    const std::vector<f32> life = mode_lives(modes, fs, static_cast<f32>(frames), masked);
    std::vector<Voice> full, quarter, eighth;
    for (usize i = 0; i < modes.size(); ++i) {
        if (life[i] <= 0.0f) continue;
        const bool low8 = modes[i].hz < 0.15f * fs / 8.0f, low4 = modes[i].hz < 0.2f * fs / 4.0f;
        const u32 factor = low8 ? 8u : low4 ? 4u : 1u;
        const u32 prime = low8 ? kPrime8 : low4 ? kPrime4 : 0u;
        Voice v = make_voice(modes[i], fs, factor, prime, life[i], masked[i] != 0);
        (low8 ? eighth : low4 ? quarter : full).push_back(v);
    }
    const usize n = round8(frames);
    out.assign(n, 0.0f);
    render_bus(full, out);
    if (quarter.empty() && eighth.empty()) return;
    thread_local std::vector<f32> b4, b8;
    b4.assign(round8(n / 4 + 16), 0.0f);
    render_bus(quarter, b4);
    if (!eighth.empty()) {
        b8.assign(round8(b4.size() / 2 + 16), 0.0f);
        render_bus(eighth, b8);
        upsample(b8, t2, 2, b4, b4.size());
    }
    upsample(b4, t4, 4, out, n);
}

/// Attack FM + asymmetric saturation, micro bounces with clicks and a diffuser for sparse tables.
void enrich(const std::vector<Mode>& modes, f32 fs, Rng& rng, std::vector<f32>& io) {
    f32 peak = 0.0f;
    for (const f32 s : io) peak = (std::max)(peak, std::abs(s));
    if (!(peak > 1e-9f)) return;
    const usize n = io.size();
    std::vector<Mode> top = modes;
    std::ranges::sort(top, std::greater{}, &Mode::amp);
    top.resize((std::min)(top.size(), static_cast<usize>(6)));
    // Attack (first 15 ms): cross-FM sidebands (strong modes modulate each other), asymmetric tanh.
    const usize attack = (std::min)(n, static_cast<usize>(0.015f * fs));
    const f32 drive = 2.5f, bias = 0.3f, off = std::tanh(drive * bias);
    for (usize i = 0; i < attack; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        f32 fm = 0.0f;
        for (usize k = 0; k + 1 < top.size(); k += 2) {
            const f32 c = kTwoPi * top[k].hz * t, md = kTwoPi * top[k + 1].hz * t;
            fm += top[k].amp * (std::sin(c + 3.0f * std::exp(-t / 0.004f) * std::sin(md)) - std::sin(c));
        }
        const f32 x = io[i] + fm * std::exp(-t / 0.005f);
        const f32 sat = (std::tanh(drive * (x / peak + bias)) - off) * peak;
        io[i] = x + std::exp(-t / 0.005f) * (sat - x);
    }
    // Micro bounces (2..4) and a broadband click at the strike and at every bounce.
    const std::vector<f32> dry = io;
    Biquad hp;
    hp.set(fs, 3000.0f, 0.7f, 1);
    const auto click = [&](usize at, f32 gain) {
        const usize len = static_cast<usize>(0.004f * fs);
        for (usize i = 0; i < len && at + i < n; ++i) {
            io[at + i] += gain * peak * hp.run(white(rng)) * std::exp(-static_cast<f32>(i) / (0.0007f * fs));
        }
    };
    click(0, 0.45f);
    f32 at = 0.0f, gap = 0.014f + 0.016f * rng.next_f32(), gain = 0.4f;
    const u32 bounces = 2u + static_cast<u32>(rng.next_f32() * 2.999f);
    for (u32 b = 0; b < bounces; ++b) {
        at += gap;
        const usize from = static_cast<usize>(at * fs);
        for (usize i = from; i < n; ++i) io[i] += gain * dry[i - from];
        click(from, 0.6f * gain);
        gap *= 0.55f + 0.15f * rng.next_f32();
        gain *= 0.55f;
    }
    // Diffuser: three Schroeder all-passes, mixed with the direct sound.
    std::vector<f32> wet = io;
    for (const usize delay : {static_cast<usize>(37), static_cast<usize>(113), static_cast<usize>(241)}) {
        std::vector<f32> line(delay, 0.0f);
        for (usize i = 0, at_line = 0; i < n; ++i, at_line = at_line + 1 == delay ? 0 : at_line + 1) {
            f32& z = line[at_line];
            const f32 v = wet[i] - 0.6f * z;
            wet[i] = 0.6f * v + z;
            z = v;
        }
    }
    for (usize i = 0; i < n; ++i) io[i] = 0.65f * io[i] + 0.35f * wet[i];
    // The biased saturation and the clicks add DC and low thumps a small bright object cannot radiate.
    f32 lowest = top.front().hz;
    for (const Mode& m : modes) lowest = (std::min)(lowest, m.hz);
    Biquad block1, block2;
    block1.set(fs, 0.5f * lowest, 0.7071f, 1);
    block2.set(fs, 0.5f * lowest, 0.7071f, 1);
    for (f32& s : io) s = block2.run(block1.run(s));
}

/// Kronecker low-discrepancy value in [-1, 1] for dimension `dim` of seed `seed`.
[[nodiscard]] f32 kronecker(u64 seed, u32 dim) {
    static constexpr u32 kPrimes[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53,
                                      59, 61, 67, 71, 73, 79, 83, 89, 97, 101, 103, 107, 109, 113, 127, 131};
    f64 whole = 0.0;
    const f64 alpha = std::modf(std::sqrt(static_cast<f64>(kPrimes[dim % 32])), &whole);
    const f64 u = std::modf(0.5 + static_cast<f64>(seed % 100003u) * alpha + 0.37 * (dim / 32), &whole);
    return static_cast<f32>(2.0 * u - 1.0);
}

struct Allpass {
    f32 b0, b1, a1, a2, z1 = 0.0f, z2 = 0.0f;
    Allpass(f32 fs, f32 hz, f32 q) {
        const f32 w = kTwoPi * hz / fs, alpha = std::sin(w) / (2.0f * q), a0 = 1.0f + alpha;
        b0 = (1.0f - alpha) / a0;
        b1 = -2.0f * std::cos(w) / a0;
        a1 = b1;
        a2 = b0;
    }
    [[nodiscard]] f32 run(f32 x) {
        const f32 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = x - a2 * y;
        return y;
    }
};

} // namespace

void render_modal_v21(const ModalBank& bank, const ModalMaterial& material, f32 fs, u64 seed, std::vector<f32>& out) {
    const usize frames = static_cast<usize>(bank.seconds * fs);
    const bool sparse = !material.table.empty() && material.table.size() < kSparseModes;
    Rng rng(seed * 0x94D049BB133111EBull + 0x226u);
    std::vector<Mode> modes;
    modes.reserve(bank.hz.size() * 2);
    for (usize k = 0; k < bank.hz.size(); ++k) {
        if (!sparse) {
            modes.push_back({bank.hz[k], bank.decay[k], bank.amp[k]});
            continue;
        }
        const f32 split = 0.5f + 5.5f * rng.next_f32();
        modes.push_back({bank.hz[k] - 0.5f * split, bank.decay[k], 0.62f * bank.amp[k]});
        modes.push_back({bank.hz[k] + 0.5f * split, bank.decay[k] * 1.08f, 0.48f * bank.amp[k]});
    }
    synth(modes, fs, frames, out);
    out.resize(frames);
    const std::vector<f32> noise = contact_noise(bank, material, fs, seed, frames);
    for (usize i = 0; i < noise.size(); ++i) out[i] += noise[i];
    if (sparse) enrich(modes, fs, rng, out);
    const usize fade = (std::min)(frames, static_cast<usize>(0.005f * fs));
    for (usize i = frames - fade; i < frames; ++i) out[i] *= static_cast<f32>(frames - 1 - i) / static_cast<f32>(fade);
}

void vary_recipe_v21(SfxPresetV2& p, u64 seed, std::vector<LayerVar>& vars) {
    vars.clear();
    u32 dim = 0;
    const auto next = [&](f32 amount) { return 1.0f + amount * kronecker(seed, dim++); };
    // Punch recipes (those with a sub layer: hit, explosion, gunshot ...). Two short low pulses always
    // correlate, so the random noise body carries more of the sound: longer, brighter, wider formants,
    // above the sub band; the sine punch is turned down (values swept for seed-to-seed correlation).
    const bool punch = std::ranges::any_of(p.layers, [](const SfxLayer& l) { return l.type == "sub"; });
    for (usize i = 0; i < p.layers.size(); ++i) {
        SfxLayer& l = p.layers[i];
        if (punch && l.type == "noise") {
            l.level *= 3.0f;
            l.decay_ms = (std::min)(l.decay_ms * 6.0f, (std::max)(l.decay_ms, 1000.0f * p.seconds)); // at most -60 dB across the clip
            l.lp_hz *= 4.0f;
            l.lp_end_hz *= 4.0f;
            l.hp_hz = (std::max)(l.hp_hz, 250.0f);
            for (auto& f : l.formants) f[1] *= 0.4f;
        }
        if (punch && l.type == "sub") {
            l.level *= 0.5f;
            l.decay_ms *= 0.6f;
        }
        if (punch && l.type == "modal") l.level *= 0.6f;
        l.hz *= next(0.15f);
        l.end_hz *= next(0.15f);
        l.sweep_ms *= next(punch && l.type == "sub" ? 0.5f : 0.15f);
        l.size *= next(0.15f);
        l.rate_hz *= next(0.15f);
        l.lp_hz *= next(0.12f);
        l.lp_end_hz *= next(0.12f);
        for (auto& f : l.formants) f[0] *= next(0.15f);
        l.at_s += 0.0003f + 0.0027f * (0.5f + 0.5f * kronecker(seed, dim++));
        LayerVar v;
        v.phase = 0.5f + 0.5f * kronecker(seed, dim++);
        v.wobble_hz = 14.0f * next(0.5f);
        v.wobble_depth = 0.35f;
        v.seed = (seed == 0 ? 1 : seed) * 0xD6E8FEB86659FD93ull + i * 0x2545F4914F6CDD1Dull + 7;
        vars.push_back(v);
    }
}

void colour_layer_v21(const SfxLayer& l, f32 fs, Rng& rng, std::vector<f32>& io) {
    const bool low = l.type == "sub";
    const f32 lo = low ? 35.0f : 120.0f, hi = low ? 160.0f : 9000.0f;
    for (int k = 0; k < 3; ++k) {
        Allpass ap(fs, lo * std::pow(hi / lo, rng.next_f32()), 0.5f + rng.next_f32());
        for (f32& s : io) s = ap.run(s);
    }
    if (l.role != "tail") return;
    const u32 bands = 1u + static_cast<u32>(rng.next_f32() * 1.999f);
    for (u32 b = 0; b < bands; ++b) {
        // Peak / notch: x + g * bandpass(x), g in [-0.9, 0.9].
        Biquad bp;
        bp.set(fs, 500.0f * std::pow(16.0f, rng.next_f32()), 1.5f + rng.next_f32(), 2);
        const f32 g = 1.8f * rng.next_f32() - 0.9f;
        for (f32& s : io) s += g * bp.run(s);
    }
}

} // namespace yr::audio_gen::detail2
