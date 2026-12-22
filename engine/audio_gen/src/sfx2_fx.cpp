// Item 219 (Phase F1): v2 effect chain, in order:
//  1. Subharmonic: the low band's positive zero crossings toggle a flip-flop (octave down), shaped
//     by the band's envelope and low-passed back to a sine-like sub.
//  2. Saturation: y = tanh(d (x + b)) - tanh(d b), normalised; the input is first brought to a unit
//     peak so `drive` means the same for every recipe (d <= 4 keeps tanh short of a flat top).
//  3. 3-band compressor: Linkwitz-Riley-style crossovers (two cascaded Butterworth sections),
//     per-band peak follower (3 ms attack, 90 ms release) and static ratio above the threshold.
//  4. Early reflections: shoebox image sources of order 1 and 2 (6 + 18 taps) between a fixed
//     source and listener, delay = distance / 343 m/s, gain = (1 - absorption)^order * d0 / d, each
//     order through its own air / wall low-pass.

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio_gen::detail2 {

namespace {

using namespace dsp2;

[[nodiscard]] f32 peak_of(const std::vector<f32>& v) {
    f32 p = 0.0f;
    for (const f32 s : v) p = (std::max)(p, std::abs(s));
    return p;
}

void normalise(std::vector<f32>& v, f32 to) {
    const f32 p = peak_of(v);
    if (p > 1e-9f) {
        const f32 g = to / p;
        for (f32& s : v) s *= g;
    }
}

void subharmonic(const SfxFx& fx, f32 fs, std::vector<f32>& io) {
    Biquad lp1, lp2, out1, out2;
    lp1.set(fs, fx.sub_lp_hz, 0.7071f, 0);
    lp2.set(fs, fx.sub_lp_hz, 0.7071f, 0);
    out1.set(fs, fx.sub_lp_hz * 0.6f, 0.7071f, 0);
    out2.set(fs, fx.sub_lp_hz * 0.6f, 0.7071f, 0);
    f32 prev = 0.0f, env = 0.0f, flip = 1.0f;
    const f32 att = OnePole::coef(fs, 200.0f), rel = OnePole::coef(fs, 8.0f);
    std::vector<f32> sub(io.size());
    for (usize i = 0; i < io.size(); ++i) {
        const f32 low = lp2.run(lp1.run(io[i]));
        if (prev <= 0.0f && low > 0.0f) flip = -flip;
        prev = low;
        const f32 a = std::abs(low);
        env += (a > env ? att : rel) * (a - env);
        sub[i] = out2.run(out1.run(flip * env));
    }
    const f32 ps = peak_of(sub), pi = peak_of(io);
    if (ps < 1e-9f) return;
    const f32 g = fx.subharmonic * pi / ps;
    for (usize i = 0; i < io.size(); ++i) io[i] += g * sub[i];
}

void saturate(const SfxFx& fx, std::vector<f32>& io) {
    normalise(io, 1.0f);
    const f32 d = std::clamp(fx.drive, 0.1f, 4.0f), b = std::clamp(fx.bias, -0.5f, 0.5f);
    const f32 off = std::tanh(d * b);
    for (f32& s : io) s = std::tanh(d * (s + b)) - off;
}

void compress(const SfxFx& fx, f32 fs, std::vector<f32>& io) {
    normalise(io, 1.0f);
    Biquad l1, l2, h1, h2, m1, m2, t1, t2;
    l1.set(fs, fx.xover_low_hz, 0.7071f, 0); l2.set(fs, fx.xover_low_hz, 0.7071f, 0);
    h1.set(fs, fx.xover_low_hz, 0.7071f, 1); h2.set(fs, fx.xover_low_hz, 0.7071f, 1);
    m1.set(fs, fx.xover_high_hz, 0.7071f, 0); m2.set(fs, fx.xover_high_hz, 0.7071f, 0);
    t1.set(fs, fx.xover_high_hz, 0.7071f, 1); t2.set(fs, fx.xover_high_hz, 0.7071f, 1);
    f32 env[3]{};
    const f32 att = OnePole::coef(fs, 1.0f / (2.0f * kPi * 0.003f)), rel = OnePole::coef(fs, 1.0f / (2.0f * kPi * 0.09f));
    const f32 thr = fx.comp_threshold_db, slope = 1.0f - 1.0f / (std::max)(fx.comp_ratio, 1.0f);
    for (f32& s : io) {
        const f32 low = l2.run(l1.run(s));
        const f32 rest = h2.run(h1.run(s));
        const f32 band[3] = {low, m2.run(m1.run(rest)), t2.run(t1.run(rest))};
        f32 y = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const f32 a = std::abs(band[k]);
            env[k] += (a > env[k] ? att : rel) * (a - env[k]);
            const f32 db = 20.0f * std::log10((std::max)(env[k], 1e-6f));
            const f32 gr = db > thr ? (thr - db) * slope : 0.0f;
            y += band[k] * db_to_gain(gr);
        }
        s = y;
    }
}

void early_reflections(const SfxFx& fx, f32 fs, std::vector<f32>& io, Rng* var) {
    const f32 lx = std::clamp(fx.room[0], 1.5f, 60.0f), ly = std::clamp(fx.room[1], 1.5f, 30.0f), lz = std::clamp(fx.room[2], 1.5f, 60.0f);
    const f32 src[3] = {0.35f * lx, 0.45f * ly, 0.40f * lz}, lis[3] = {0.62f * lx, 0.50f * ly, 0.57f * lz};
    const f32 dims[3] = {lx, ly, lz};
    auto dist = [&](const f32* p) { return std::sqrt((p[0] - lis[0]) * (p[0] - lis[0]) + (p[1] - lis[1]) * (p[1] - lis[1]) + (p[2] - lis[2]) * (p[2] - lis[2])); };
    const f32 d0 = dist(src);
    struct Tap { usize delay; f32 gain; int order; };
    std::vector<Tap> taps;
    for (int nx = -2; nx <= 2; ++nx) {
        for (int ny = -2; ny <= 2; ++ny) {
            for (int nz = -2; nz <= 2; ++nz) {
                const int order = std::abs(nx) + std::abs(ny) + std::abs(nz);
                if (order == 0 || order > 2) continue;
                const int n[3] = {nx, ny, nz};
                f32 p[3];
                for (int a = 0; a < 3; ++a) {
                    // Image of the source: even index n -> s + n L, odd -> (n + 1) L - s.
                    p[a] = (n[a] % 2 == 0) ? src[a] + static_cast<f32>(n[a]) * dims[a]
                                           : static_cast<f32>(n[a] + 1) * dims[a] - src[a];
                }
                const f32 d = dist(p);
                const f32 g = std::pow(1.0f - std::clamp(fx.room_absorption, 0.0f, 0.95f), static_cast<f32>(order)) * d0 / d;
                Tap tap{static_cast<usize>((d - d0) / 343.0f * fs), g, order};
                if (var != nullptr) { // v2.1: +-0.2..1.5 ms delay jitter and random polarity
                    const f32 ms = (var->next_f32() < 0.5f ? -1.0f : 1.0f) * (0.2f + 1.3f * var->next_f32());
                    tap.delay = static_cast<usize>((std::max)((d - d0) / 343.0f + ms * 1e-3f, 0.0f) * fs);
                    if (var->next_f32() < 0.5f) tap.gain = -tap.gain;
                }
                taps.push_back(tap);
            }
        }
    }
    usize max_delay = 0;
    for (const Tap& t : taps) max_delay = (std::max)(max_delay, t.delay);
    const usize n = io.size();
    std::vector<f32> o1(n), o2(n);
    OnePole a1, a2;
    const f32 c1 = OnePole::coef(fs, 7000.0f), c2 = OnePole::coef(fs, 3500.0f);
    for (usize i = 0; i < n; ++i) {
        o1[i] = a1.lp(io[i], c1);
        o2[i] = a2.lp(o1[i], c2);
    }
    io.resize(n + max_delay, 0.0f);
    std::vector<f32> wet(n + max_delay, 0.0f);
    for (const Tap& t : taps) {
        const std::vector<f32>& src_sig = t.order == 1 ? o1 : o2;
        for (usize i = 0; i < n; ++i) wet[i + t.delay] += t.gain * src_sig[i];
    }
    const f32 pw = peak_of(wet), pd = peak_of(io);
    if (pw < 1e-9f) return;
    const f32 g = fx.room_wet * pd / pw;
    for (usize i = 0; i < io.size(); ++i) io[i] += g * wet[i];
}

} // namespace

void apply_fx(const SfxFx& fx, f32 fs, std::vector<f32>& io, Rng* var) {
    if (io.empty()) return;
    if (fx.subharmonic > 0.0f) subharmonic(fx, fs, io);
    if (fx.drive > 0.0f) saturate(fx, io);
    if (fx.compress) compress(fx, fs, io);
    if (fx.room_wet > 0.0f) early_reflections(fx, fs, io, var);
}

} // namespace yr::audio_gen::detail2
