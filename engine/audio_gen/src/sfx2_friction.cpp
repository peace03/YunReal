// Item 219 (Phase F1): friction and flow generators.
//  - Stick-slip (creaking hinge / rusty door): a contact mass on a spring dragged by the moving
//    part, against a Stribeck friction curve mu(v) = mu_d + (mu_s - mu_d) exp(-|v| / v_s). It sticks
//    while the spring force stays under mu_s N and slips otherwise; mu_s varies per release (rust).
//    The contact velocity drives a bank of resonators (the door / hinge modes) and a digital
//    waveguide tube (delay line with a loss filter in the loop).
//  - Scrape: a rough surface read at the sliding speed (noise low-passed at v / lambda plus
//    Poisson catches) exciting a metal waveguide and plate resonators.
//  - Flow (high-pressure steam, strong wind): aeolian / jet tones at the Strouhal frequency
//    f = St U / D for each obstacle or nozzle size, band-passed turbulence modulated by a random
//    walk, level ~ U^(law / 2) (jet noise power ~ U^8, Lighthill).

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio_gen::detail2 {

namespace {

using namespace dsp2;

/// Driven two-pole resonators (modes of the excited object).
struct ResonatorBank {
    std::vector<f32> c1, c2, g, y1, y2;
    void build(const ModalMaterial& m, f32 size, u32 count, f32 fs, Rng& rng) {
        const f32 scale = std::pow(m.ref_size_m / (std::max)(size, 0.01f), m.size_exponent);
        for (const FormulaMode& md : formula_modes(m, count, 0.3f, false, &rng)) {
            const f32 hz = m.base_hz * scale * md.ratio;
            if (hz < 30.0f || hz > fs * 0.45f) continue;
            const f32 r = std::exp(-material_decay(m, hz) * 3.0f / fs); // driven: shorter ring
            c1.push_back(2.0f * r * std::cos(kTwoPi * hz / fs));
            c2.push_back(-r * r);
            g.push_back(md.gain * (1.0f - r));
        }
        y1.assign(c1.size(), 0.0f);
        y2.assign(c1.size(), 0.0f);
    }
    [[nodiscard]] f32 run(f32 x) {
        f32 s = 0.0f;
        for (usize k = 0; k < c1.size(); ++k) {
            const f32 y = c1[k] * y1[k] + c2[k] * y2[k] + g[k] * x;
            y2[k] = y1[k];
            y1[k] = y;
            s += y;
        }
        return s;
    }
};

/// Digital waveguide: a delay loop of one period with a one-zero loss filter and feedback.
struct Waveguide {
    std::vector<f32> line;
    usize pos = 0;
    f32 frac = 0.0f, fb = 0.9f, lp = 0.0f, damp = 0.35f;
    void build(f32 fs, f32 hz, f32 feedback, f32 damping) {
        const f32 len = fs / std::clamp(hz, 30.0f, fs * 0.25f);
        line.assign(static_cast<usize>(len) + 2, 0.0f);
        frac = len - std::floor(len);
        fb = std::clamp(feedback, 0.0f, 0.995f);
        damp = damping;
    }
    [[nodiscard]] f32 run(f32 x) {
        if (line.empty()) return 0.0f;
        const f32 a = line[(pos + 1) % line.size()], b = line[(pos + 2) % line.size()];
        const f32 out = a + (b - a) * (1.0f - frac);
        lp += (1.0f - damp) * (out - lp);
        line[pos] = x + fb * lp;
        pos = (pos + 1) % line.size();
        return out;
    }
};

[[nodiscard]] f32 lerp_speed(const SfxLayer& l, f32 u) {
    return l.velocity + (l.end_velocity - l.velocity) * u;
}

} // namespace

void render_friction(const SfxLayer& l, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count) {
    const ModalMaterial* m = find_modal_material(l.material.empty() ? "wood" : l.material);
    ResonatorBank bank;
    if (m != nullptr) bank.build(*m, l.size > 0.0f ? l.size : m->ref_size_m, l.modes == 0 ? 24 : l.modes, fs, rng);
    Waveguide tube;
    if (l.tube_hz > 0.0f) tube.build(fs, l.tube_hz, l.tube_feedback, 0.3f);
    SmoothNoise hand;
    // Contact mass on a spring, sub-stepped 2x for stability.
    const f32 mass = 0.004f, k = l.stiffness, c = 2.0f * 0.02f * std::sqrt(k * mass);
    const f32 dt = 0.5f / fs;
    f32 x = 0.0f, v = 0.0f, drive = 0.0f, mu_s = l.mu_static;
    bool stuck = true;
    const f32 n_force = l.normal;
    Biquad hp;
    hp.set(fs, 40.0f, 0.7f, 1);
    const f32 len_s = static_cast<f32>(count) / fs;
    for (usize i = 0; i < count; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 vb = (std::max)(0.0f, lerp_speed(l, t / (std::max)(len_s, 1e-3f)) * (1.0f + 0.35f * hand.run(rng, 3.0f, fs)));
        f32 vel_out = 0.0f;
        for (int sub = 0; sub < 2; ++sub) {
            drive += vb * dt;
            const f32 spring = k * (drive - x) - c * v;
            if (stuck) {
                if (std::abs(spring) > mu_s * n_force) {
                    stuck = false;
                    mu_s = l.mu_static * (1.0f + 0.25f * white(rng)); // rust patches: next threshold
                }
            }
            if (!stuck) {
                const f32 mu = l.mu_dynamic + (mu_s - l.mu_dynamic) * std::exp(-std::abs(v) / (std::max)(l.stribeck, 1e-4f));
                const f32 fric = (v >= 0.0f ? 1.0f : -1.0f) * mu * n_force;
                const f32 v_new = v + (spring - fric) / mass * dt;
                if (v * v_new <= 0.0f && std::abs(spring) <= mu_s * n_force) {
                    v = 0.0f; // velocity crossed zero with the spring under the static limit: stick
                    stuck = true;
                } else {
                    v = v_new;
                }
                x += v * dt;
            }
            vel_out += v * 0.5f;
        }
        const f32 e = hp.run(vel_out);
        const f32 body = bank.run(e);
        const f32 pipe = tube.run(e * 0.5f);
        out[start + i] += body + 0.8f * pipe + 0.05f * e;
    }
    // Overall envelope: fade in / out so the creak starts and stops with the motion.
    const usize fade = (std::min)(count / 3, static_cast<usize>(0.03f * fs));
    for (usize i = 0; i < fade; ++i) {
        const f32 g = static_cast<f32>(i) / static_cast<f32>(fade);
        out[start + i] *= g;
        out[start + count - 1 - i] *= g;
    }
}

void render_scrape(const SfxLayer& l, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count) {
    const ModalMaterial* m = find_modal_material(l.material.empty() ? "metal" : l.material);
    ResonatorBank bank;
    if (m != nullptr) bank.build(*m, l.size > 0.0f ? l.size : m->ref_size_m, l.modes == 0 ? 32 : l.modes, fs, rng);
    Waveguide bar;
    bar.build(fs, l.tube_hz > 0.0f ? l.tube_hz : 520.0f, l.tube_feedback, 0.12f);
    Svf rough;
    SmoothNoise hand;
    const f32 lambda = 2.0e-4f; // roughness wavelength (m)
    const f32 burr_decay = std::exp(-1.0f / (0.0003f * fs));
    OnePole burr_lp; // rounded burr onsets: a raw step reads as a click after compression
    const f32 burr_coef = OnePole::coef(fs, 2500.0f);
    Biquad dc; // the burr steps are one-signed: keep the excitation zero-mean
    dc.set(fs, 60.0f, 0.7f, 1);
    f32 burr = 0.0f;
    const f32 len_s = static_cast<f32>(count) / fs;
    for (usize i = 0; i < count; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 v = (std::max)(0.01f, lerp_speed(l, t / (std::max)(len_s, 1e-3f)) * (1.0f + 0.3f * hand.run(rng, 4.0f, fs)));
        // Catches on burrs: a step that relaxes over ~0.3 ms (a single-sample spike would be a click).
        if (rng.next_f32() < v * 60.0f / fs) burr += (0.5f + rng.next_f32()) * 1.5f;
        burr *= burr_decay;
        const f32 e = dc.run(rough.run(white(rng), fs, v / lambda, 0.8f).lp * std::sqrt(v) + burr_lp.lp(burr, burr_coef));
        out[start + i] += 0.6f * bank.run(e) + 0.5f * bar.run(e * 0.3f) + 0.15f * e;
    }
    const usize fade = (std::min)(count / 3, static_cast<usize>(0.02f * fs));
    for (usize i = 0; i < fade; ++i) {
        const f32 g = static_cast<f32>(i) / static_cast<f32>(fade);
        out[start + i] *= g;
        out[start + count - 1 - i] *= g;
    }
}

void render_flow(const SfxLayer& l, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count) {
    std::vector<f32> dia = l.diameters_mm;
    if (dia.empty()) dia = {5.0f};
    std::vector<Svf> bands(dia.size());
    std::vector<SmoothNoise> wob(dia.size());
    SmoothNoise gust;
    Pink pink;
    Biquad hiss_hp, rumble_lp;
    OnePole hiss_lp;
    rumble_lp.set(fs, 160.0f, 0.7f, 0);
    const f32 u_ref = (std::max)(l.velocity, 1.0f);
    const f32 len_s = static_cast<f32>(count) / fs;
    f32 brown = 0.0f;
    for (usize i = 0; i < count; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 u = (std::max)(0.1f, lerp_speed(l, t / (std::max)(len_s, 1e-3f)) * (1.0f + l.turbulence * gust.run(rng, 1.6f, fs)));
        const f32 level = std::pow(u / u_ref, l.law * 0.5f);
        const f32 w = white(rng);
        f32 tones = 0.0f;
        for (usize k = 0; k < dia.size(); ++k) {
            const f32 f = std::clamp(l.strouhal * u / (dia[k] * 1e-3f) * (1.0f + 0.04f * wob[k].run(rng, 6.0f, fs)), 25.0f, fs * 0.44f);
            tones += bands[k].run(w, fs, f, l.q).bp / std::sqrt(static_cast<f32>(dia.size()));
        }
        // Broadband part: jet hiss above hp_hz (moves up with the flow speed) and a low rumble.
        if (i % 64 == 0) hiss_hp.set(fs, (l.hp_hz > 0.0f ? l.hp_hz : 1500.0f) * std::sqrt(u / u_ref), 0.7f, 1);
        const f32 hiss = hiss_lp.lp(hiss_hp.run(w), OnePole::coef(fs, l.lp_hz > 0.0f ? l.lp_hz : 16000.0f));
        brown = std::clamp(brown * 0.995f + 0.05f * pink.run(w), -1.0f, 1.0f);
        const f32 rumble = rumble_lp.run(brown);
        const f32 env = ahd(t, l.attack_ms * 1e-3f, l.hold_ms * 1e-3f, (std::max)(l.decay_ms, 1.0f) * 1e-3f);
        out[start + i] += level * env * (tones + 0.35f * hiss + l.strength * rumble);
    }
}

} // namespace yr::audio_gen::detail2
