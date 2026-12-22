// Item 219 (Phase F1): v2 layer generators. Transient (high-passed burst + pitch-drop click),
// modal (one or more strikes with restitution-shrinking bounce intervals), sub punch (sine with an
// exponential pitch drop), noise body (swept filter, formant band-passes), band-limited tone
// (PolyBLEP, sweep, arpeggio, vibrato, unison, resonant SVF) and the Poisson granular tail
// (pings, small modal shards, noise grains, rising-chirp water drops).

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio_gen::detail2 {

namespace {

using namespace dsp2;

[[nodiscard]] f32 sweep(f32 t, f32 a, f32 b, f32 sweep_s) {
    if (!(b > 0.0f) || !(a > 0.0f)) return a;
    const f32 u = sweep_s > 0.0f ? std::clamp(t / sweep_s, 0.0f, 1.0f) : 1.0f;
    return a * std::pow(b / a, u);
}

[[nodiscard]] usize env_len(const SfxLayer& l, f32 fs) {
    const f32 s = l.length_s > 0.0f ? l.length_s : (l.attack_ms + l.hold_ms + l.decay_ms) * 1e-3f;
    return static_cast<usize>((std::max)(s, 0.001f) * fs);
}

void transient(const SfxLayer& l, f32 fs, Rng& rng, f32* o, usize n) {
    Biquad hp, lp;
    hp.set(fs, l.hp_hz > 0.0f ? l.hp_hz : 2500.0f, 0.7f, 1);
    lp.set(fs, l.lp_hz > 0.0f ? l.lp_hz : 14000.0f, 0.7f, 0);
    f64 ph = 0.0;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 env = ahd(t, l.attack_ms * 1e-3f, l.hold_ms * 1e-3f, l.decay_ms * 1e-3f);
        f32 s = lp.run(hp.run(white(rng)));
        if (l.hz > 0.0f) {
            ph += sweep(t, l.hz, l.end_hz, l.sweep_ms * 1e-3f) / fs;
            s += 1.2f * std::sin(kTwoPi * static_cast<f32>(ph - std::floor(ph)));
        }
        o[i] += s * env;
    }
}

void sub(const SfxLayer& l, f32 fs, f32* o, usize n, const LayerVar* var) {
    f64 ph = var != nullptr ? var->phase : 0.0f;
    Rng rng(var != nullptr ? var->seed : 1);
    SmoothNoise wobble;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        f32 hz = sweep(t, l.hz > 0.0f ? l.hz : 60.0f, l.end_hz, l.sweep_ms * 1e-3f);
        if (var != nullptr) hz *= 1.0f + var->wobble_depth * wobble.run(rng, var->wobble_hz, fs);
        ph += hz / fs;
        o[i] += std::sin(kTwoPi * static_cast<f32>(ph - std::floor(ph))) *
                ahd(t, (std::max)(l.attack_ms, 1.0f) * 1e-3f, l.hold_ms * 1e-3f, l.decay_ms * 1e-3f);
    }
}

void noise(const SfxLayer& l, f32 fs, Rng& rng, f32* o, usize n) {
    Pink pink;
    Svf svf;
    Biquad hp;
    hp.set(fs, l.hp_hz > 0.0f ? l.hp_hz : 20.0f, 0.7f, 1);
    std::vector<Biquad> bands(l.formants.size());
    for (usize k = 0; k < bands.size(); ++k) bands[k].set(fs, l.formants[k][0], l.formants[k][1], 2);
    const f32 len_s = static_cast<f32>(n) / fs;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        f32 s = hp.run(pink.run(white(rng)) * 2.0f);
        if (l.lp_hz > 0.0f) s = svf.run(s, fs, sweep(t, l.lp_hz, l.lp_end_hz, l.sweep_ms > 0.0f ? l.sweep_ms * 1e-3f : len_s), l.q).lp;
        if (!bands.empty()) {
            f32 f = 0.25f * s;
            for (usize k = 0; k < bands.size(); ++k) f += l.formants[k][2] * bands[k].run(s);
            s = f;
        }
        o[i] += s * ahd(t, l.attack_ms * 1e-3f, l.hold_ms * 1e-3f, l.decay_ms * 1e-3f);
    }
}

[[nodiscard]] int wave_of(const std::string& w) {
    if (w == "sine") return 0;
    if (w == "saw") return 1;
    if (w == "square") return 2;
    return 3; // triangle
}

void tone(const SfxLayer& l, f32 fs, f32* o, usize n) {
    const u32 voices = std::clamp(l.unison, 1u, 7u);
    std::vector<BlepOsc> osc(voices);
    for (u32 v = 0; v < voices; ++v) osc[v].phase = static_cast<f32>(v) * 0.37f;
    Svf svf;
    std::vector<Biquad> bands(l.formants.size());
    for (usize k = 0; k < bands.size(); ++k) bands[k].set(fs, l.formants[k][0], l.formants[k][1], 2);
    const int wave = wave_of(l.wave);
    const f32 period = l.repeat_hz > 0.0f ? 1.0f / l.repeat_hz : 0.0f;
    const f32 len_s = static_cast<f32>(n) / fs;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 ts = period > 0.0f ? std::fmod(t, period) : t;
        f32 hz = sweep(ts, l.hz > 0.0f ? l.hz : 440.0f, l.end_hz, l.sweep_ms > 0.0f ? l.sweep_ms * 1e-3f : (period > 0.0f ? period : len_s));
        if (!l.steps.empty() && l.step_ms > 0.0f) {
            hz *= l.steps[(std::min)(static_cast<usize>(t / (l.step_ms * 1e-3f)), l.steps.size() - 1)];
        }
        if (l.vibrato_depth > 0.0f) hz *= 1.0f + l.vibrato_depth * std::sin(kTwoPi * l.vibrato_hz * t);
        f32 s = 0.0f;
        for (u32 v = 0; v < voices; ++v) {
            const f32 spread = voices > 1 ? (static_cast<f32>(v) / static_cast<f32>(voices - 1) - 0.5f) * 2.0f : 0.0f;
            s += osc[v].run(wave, hz * (1.0f + l.detune * spread), fs, l.duty);
        }
        s /= std::sqrt(static_cast<f32>(voices));
        if (l.lp_hz > 0.0f) s = svf.run(s, fs, sweep(t, l.lp_hz, l.lp_end_hz, len_s), l.q).lp;
        if (!bands.empty()) {
            f32 f = 0.5f * s;
            for (usize k = 0; k < bands.size(); ++k) f += l.formants[k][2] * bands[k].run(s);
            s = f;
        }
        o[i] += s * ahd(t, l.attack_ms * 1e-3f, l.hold_ms * 1e-3f, l.decay_ms * 1e-3f);
    }
}

void modal(const SfxLayer& l, f32 fs, Rng& rng, u64 seed, std::vector<f32>& tmp, bool v21) {
    const ModalMaterial* m = find_modal_material(l.material.empty() ? "metal" : l.material);
    if (m == nullptr) return;
    f32 at = 0.0f, gap = l.interval_ms * 1e-3f, strength = l.strength, speed = l.speed;
    for (u32 s = 0; s < (std::max)(l.strikes, 1u); ++s) {
        ModalImpact im{.material = m->name, .speed = speed, .size = l.size, .position = std::clamp(l.position + 0.12f * white(rng), 0.05f, 0.95f),
                       .strength = strength, .modes = l.modes, .seed = seed + s * 131u, .v21 = v21};
        if (auto bank = build_modal_bank(im, fs)) {
            render_modal_bank(*bank, *m, fs, im.seed, tmp, static_cast<usize>(at * fs));
        }
        at += gap * (0.85f + 0.3f * rng.next_f32());
        gap *= l.restitution;
        strength *= l.restitution * (0.9f + 0.2f * rng.next_f32());
        speed *= l.restitution;
        if (gap < 0.004f || strength < 0.02f) break;
    }
}

void grains(const SfxLayer& l, f32 fs, Rng& rng, u64 seed, std::vector<f32>& tmp, usize n, bool v21) {
    const f32 len_s = static_cast<f32>(n) / fs;
    const ModalMaterial* m = l.grain == "modal" ? find_modal_material(l.material.empty() ? "stone" : l.material) : nullptr;
    f32 t = 0.0f;
    u32 count = 0;
    const f32 lo = std::log((std::max)(l.min_hz, 20.0f)), hi = std::log((std::max)(l.max_hz, l.min_hz + 1.0f));
    while (count < 4000) {
        const f32 rate = l.rate_hz * (l.rate_decay_s > 0.0f ? std::exp(-t / l.rate_decay_s) : 1.0f);
        if (rate < 0.05f) break;
        t += -std::log((std::max)(rng.next_f32(), 1e-6f)) / rate;
        if (t >= len_s) break;
        ++count;
        const usize at = static_cast<usize>(t * fs);
        const f32 hz = std::exp(lo + (hi - lo) * rng.next_f32());
        // A decaying rate (debris settling) also fades the grains; a steady rate (rain) does not.
        const f32 gain = std::pow(10.0f, -18.0f * rng.next_f32() / 20.0f) *
                         (l.rate_decay_s > 0.0f ? ahd(t, 0.0f, 0.0f, (std::max)(len_s, 0.01f) * 1.4f) : 1.0f);
        const f32 dur = l.grain_ms * 1e-3f * (0.6f + 0.8f * rng.next_f32());
        if (m != nullptr) {
            const f32 size = m->ref_size_m * m->base_hz / hz;
            ModalImpact im{.material = m->name, .speed = 1.0f + 3.0f * rng.next_f32(), .size = size,
                           .position = rng.next_f32(), .strength = 0.15f + 0.6f * gain, .modes = 12, .seed = seed + count * 7u, .v21 = v21};
            if (auto bank = build_modal_bank(im, fs)) {
                for (f32& d : bank->decay) d = (std::max)(d, 3.0f / (std::max)(dur, 1e-3f));
                bank->seconds = (std::min)(bank->seconds, (std::max)(dur * 2.5f, 0.02f));
                render_modal_bank(*bank, *m, fs, im.seed, tmp, at);
            }
            continue;
        }
        const usize gn = (std::min)(static_cast<usize>(dur * 2.5f * fs), n > at ? n - at : 0);
        if (l.grain == "noise") {
            Biquad bp;
            bp.set(fs, hz, 1.2f, 2);
            for (usize i = 0; i < gn; ++i) {
                const f32 u = static_cast<f32>(i) / fs;
                tmp[at + i] += gain * 2.0f * bp.run(white(rng)) * ahd(u, (std::max)(0.0005f, 0.2f * dur), 0.0f, dur);
            }
        } else { // ping | drop: a damped sine; drops chirp upward (bubble, Minnaert resonance rising)
            const f32 chirp = l.grain == "drop" ? 1.0f + 0.6f * rng.next_f32() : 1.0f;
            f64 ph = 0.0;
            for (usize i = 0; i < gn; ++i) {
                const f32 u = static_cast<f32>(i) / fs;
                ph += hz * (1.0f + (chirp - 1.0f) * (std::min)(u / (std::max)(dur, 1e-3f), 1.0f)) / fs;
                tmp[at + i] += gain * std::sin(kTwoPi * static_cast<f32>(ph - std::floor(ph))) * ahd(u, 0.0003f, 0.0f, dur);
            }
        }
    }
}

} // namespace

void render_layer(const SfxLayer& l, f32 fs, Rng& rng, u64 seed, std::vector<f32>& out, const LayerVar* var) {
    const usize start = static_cast<usize>((std::max)(l.at_s, 0.0f) * fs);
    if (start >= out.size()) return;
    const usize avail = out.size() - start;
    const usize n = (std::min)(env_len(l, fs), avail);
    thread_local std::vector<f32> tmp;
    tmp.assign(avail, 0.0f);
    if (l.type == "transient") transient(l, fs, rng, tmp.data(), n);
    else if (l.type == "sub") sub(l, fs, tmp.data(), n, var);
    else if (l.type == "noise") noise(l, fs, rng, tmp.data(), n);
    else if (l.type == "tone") tone(l, fs, tmp.data(), n);
    else if (l.type == "modal") modal(l, fs, rng, seed, tmp, var != nullptr);
    else if (l.type == "grains") grains(l, fs, rng, seed, tmp, n, var != nullptr);
    else if (l.type == "friction") render_friction(l, fs, rng, tmp, 0, n);
    else if (l.type == "scrape") render_scrape(l, fs, rng, tmp, 0, n);
    else if (l.type == "flow") render_flow(l, fs, rng, tmp, 0, n);
    // Each layer is normalised to its own peak = level, so recipe levels are relative peaks.
    f32 peak = 0.0f;
    const usize m = (std::min)(tmp.size(), avail);
    for (usize i = 0; i < m; ++i) peak = (std::max)(peak, std::abs(tmp[i]));
    if (!(peak > 1e-9f)) return;
    const f32 g = l.level / peak;
    for (usize i = 0; i < m; ++i) out[start + i] += tmp[i] * g;
}

} // namespace yr::audio_gen::detail2
