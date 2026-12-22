// Item 219 (Phase F1): physically based modal impact synthesis.
//  - Mode frequencies: shape formulas (free-free Euler-Bernoulli bar beta_n = 4.730, 7.853, ...,
//    (2n+1) pi / 2; simply supported plate f_mn ~ m^2 + (a n)^2; ring bending
//    f_n ~ n (n^2 - 1) / sqrt(n^2 + 1)) or a fitted material table (Analysis-by-Synthesis).
//  - Decay: decay = floor + pi f eta (loss factor) + air (f / 10 kHz)^2.
//  - Exciter: Hertz contact time tau ~ m^(2/5) v^(-1/5) low-passes the mode gains
//    (1 / (1 + (f tau)^2)); a short high-passed contact noise burst carries the click.
//  - Render: each mode is a complex phasor advanced eight samples per step (time-vectorised,
//    AVX2 when available) and stops below -70 dB of the strongest mode.

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <functional>

namespace yr::audio_gen {

using namespace detail2;

namespace detail2 {

f32 impulse_strength(f32 impulse) {
    if (!(impulse > 0.0f)) return 0.0f;
    return std::clamp(std::log(impulse / 0.5f) / std::log(120.0f), 0.0f, 1.0f);
}

f32 material_decay(const ModalMaterial& m, f32 hz) {
    const f32 k = hz / 10000.0f;
    return m.decay_floor + dsp2::kPi * hz * m.loss_factor + m.air_decay * k * k;
}

ModeRun make_mode_run(f64 amp, f64 hz, f64 decay, f64 fs, usize max_samples, f64 floor_amp) {
    ModeRun run{};
    const f64 w = 2.0 * std::numbers::pi * hz / fs;
    const f64 r = std::exp(-decay / fs);
    const std::complex<f64> p = std::polar(r, w);
    std::complex<f64> z(amp, 0.0);
    for (int k = 0; k < 8; ++k) {
        run.zr[k] = static_cast<f32>(z.real());
        run.zi[k] = static_cast<f32>(z.imag());
        z *= p;
    }
    // After the loop z = amp * p^8: the step multiplier is p^8.
    const std::complex<f64> p8 = std::pow(p, 8);
    run.wr = static_cast<f32>(p8.real());
    run.wi = static_cast<f32>(p8.imag());
    f64 life = static_cast<f64>(max_samples);
    if (amp > floor_amp && decay > 0.0) life = (std::min)(life, std::log(amp / floor_amp) / decay * fs);
    if (amp <= floor_amp) life = 0.0;
    run.chunks = static_cast<u32>(std::ceil(life / 8.0));
    return run;
}

void modal_block(ModeRun* runs, usize count, u32 begin, u32 chunks, f32* out) {
    const u32 stop = begin + chunks;
    for (usize m = 0; m < count; ++m) {
        ModeRun& run = runs[m];
        if (run.chunks <= begin) return; // sorted: every later run has ended too
        f32* o = out;
        const u32 end = (std::min)(run.chunks, stop);
        for (u32 c = begin; c < end; ++c, o += 8) {
            f32 nr[8];
            for (int k = 0; k < 8; ++k) {
                o[k] += run.zi[k];
                nr[k] = run.zr[k] * run.wr - run.zi[k] * run.wi;
                run.zi[k] = run.zr[k] * run.wi + run.zi[k] * run.wr;
            }
            for (int k = 0; k < 8; ++k) run.zr[k] = nr[k];
        }
    }
}

std::vector<FormulaMode> formula_modes(const ModalMaterial& m, u32 count, f32 position, bool split, Rng* jitter) {
    std::vector<FormulaMode> modes;
    const f32 x = std::clamp(position, 0.02f, 0.98f);
    const f32 y = std::fmod(x * 1.618f + 0.21f, 1.0f);
    auto bar = [&](f32 weight, f32 scale) {
        static constexpr f32 kBeta[] = {4.7300f, 7.8532f, 10.9956f, 14.1372f};
        for (u32 n = 0; n < 48; ++n) {
            const f32 beta = n < 4 ? kBeta[n] : (2.0f * static_cast<f32>(n + 1) + 1.0f) * dsp2::kPi * 0.5f;
            const f32 ratio = scale * (beta / kBeta[0]) * (beta / kBeta[0]);
            const f32 shape = std::cos(beta * x - dsp2::kPi * 0.25f) + std::exp(-beta * x) +
                              ((n % 2 == 0) ? 1.0f : -1.0f) * std::exp(-beta * (1.0f - x));
            modes.push_back({ratio, weight * std::abs(shape) * 0.5f});
        }
    };
    auto plate = [&](f32 aspect) {
        const f32 f11 = 1.0f + aspect * aspect;
        for (u32 i = 1; i <= 24; ++i) {
            for (u32 j = 1; j <= 24; ++j) {
                const f32 fi = static_cast<f32>(i), fj = static_cast<f32>(j);
                const f32 ratio = (fi * fi + aspect * aspect * fj * fj) / f11;
                modes.push_back({ratio, std::abs(std::sin(fi * dsp2::kPi * x) * std::sin(fj * dsp2::kPi * y))});
            }
        }
    };
    auto ring = [&](f32 weight, f32 scale) {
        const f32 f2 = 2.0f * 3.0f / std::sqrt(5.0f);
        for (u32 axial = 0; axial < 4; ++axial) {
            for (u32 n = 2; n < 26; ++n) {
                const f32 fn = static_cast<f32>(n);
                const f32 ratio = scale * fn * (fn * fn - 1.0f) / std::sqrt(fn * fn + 1.0f) / f2 *
                                  std::sqrt(1.0f + 0.9f * static_cast<f32>(axial * axial) / fn);
                const f32 theta = x * 2.0f * dsp2::kPi;
                const f32 g = weight * (0.35f + 0.65f * std::abs(std::cos(fn * theta))) / (1.0f + static_cast<f32>(axial));
                modes.push_back({ratio, g});
            }
        }
    };
    if (m.shape == "bar") {
        bar(1.0f, 1.0f);
    } else if (m.shape == "ring") {
        ring(1.0f, 1.0f);
    } else if (m.shape == "casing") {
        ring(1.0f, 1.0f);
        bar(0.45f, 1.37f);
    } else { // plate | slab
        plate(m.aspect);
    }
    for (auto& md : modes) {
        if (jitter != nullptr && m.freq_jitter > 0.0f) md.ratio *= 1.0f + m.freq_jitter * dsp2::white(*jitter);
        md.gain *= std::pow((std::max)(md.ratio, 0.1f), -m.gain_tilt);
    }
    std::ranges::sort(modes, {}, &FormulaMode::ratio);
    // Drop near-duplicates (plate symmetry) before taking the lowest `count`.
    std::vector<FormulaMode> uniq;
    for (const auto& md : modes) {
        if (!uniq.empty() && md.ratio < uniq.back().ratio * 1.0015f) {
            uniq.back().gain = std::hypot(uniq.back().gain, md.gain);
            continue;
        }
        uniq.push_back(md);
        if (uniq.size() >= count) break;
    }
    if (split && m.split > 0.0f) {
        std::vector<FormulaMode> pairs;
        for (const auto& md : uniq) {
            pairs.push_back({md.ratio * (1.0f - 0.5f * m.split), md.gain * 0.72f});
            pairs.push_back({md.ratio * (1.0f + 0.5f * m.split), md.gain * 0.72f});
        }
        uniq = std::move(pairs);
    }
    return uniq;
}

} // namespace detail2

Result<ModalBank> build_modal_bank(const ModalImpact& im, f32 fs) {
    const ModalMaterial* m = find_modal_material(im.material);
    if (m == nullptr) return make_error(ErrorCode::InvalidArgument, "Unknown modal material.", im.material);
    if (!std::isfinite(im.impulse) || !std::isfinite(im.speed) || !std::isfinite(im.mass) || !std::isfinite(im.size) ||
        !std::isfinite(im.position) || !std::isfinite(im.strength)) {
        return make_error(ErrorCode::InvalidArgument, "Modal impact parameters must be finite.");
    }
    ModalBank bank;
    bank.strength = im.strength >= 0.0f ? std::clamp(im.strength, 0.0f, 1.0f) : impulse_strength(im.impulse);
    // Mass relative to the reference object; without a mass the size implies it (same density).
    const f32 rel = im.size > 0.0f ? im.size / m->ref_size_m : 1.0f;
    const f32 mass = std::clamp(im.mass > 0.0f ? im.mass / m->ref_mass_kg : rel * rel * rel, 0.001f, 1000.0f);
    const f32 size = im.size > 0.0f ? im.size : m->ref_size_m * std::cbrt(mass);
    const f32 scale = std::pow(m->ref_size_m / std::clamp(size, m->ref_size_m * 0.1f, m->ref_size_m * 20.0f), m->size_exponent);
    const f32 f0 = m->base_hz * scale;
    const f32 speed = std::clamp(im.speed, 0.05f, 60.0f);
    bank.contact_s = std::clamp(m->contact_ms * 1e-3f * std::pow(mass, 0.4f) * std::pow(speed, -0.2f), 2e-5f, 6e-3f);
    const u32 n = std::clamp(im.modes == 0 ? m->default_modes : im.modes, 8u, 128u);
    Rng rng(im.seed * 0x9E3779B97F4A7C15ull + 0x51u);
    std::vector<FormulaMode> modes;
    if (!m->table.empty()) {
        const f32 x = std::clamp(im.position, 0.02f, 0.98f);
        for (usize k = 0; k < m->table.size() && modes.size() < n; ++k) {
            const ModalMode& t = m->table[k];
            // Position-dependent shape factor (the table holds one strike): smooth pseudo mode shape.
            const f32 shape = 0.55f + 0.9f * std::abs(std::sin(dsp2::kPi * x * (1.0f + 0.37f * static_cast<f32>(k)) + 0.7f * static_cast<f32>(k)));
            modes.push_back({t.ratio * (1.0f + m->freq_jitter * dsp2::white(rng)), t.gain * shape});
        }
    } else {
        modes = formula_modes(*m, n, im.position, false, &rng);
    }
    const f32 nyq = (std::min)(m->max_hz, fs * 0.45f);
    for (usize k = 0; k < modes.size(); ++k) {
        const f32 hz = f0 * modes[k].ratio;
        if (hz < 20.0f || hz > nyq) continue;
        f32 decay = material_decay(*m, hz);
        if (!m->table.empty() && k < m->table.size()) {
            // Table decay at the reference size; the loss-factor part follows the frequency scale.
            decay = m->decay_floor + (std::max)(m->table[k].decay - m->decay_floor, 0.0f) * scale;
        }
        const f32 ft = hz * bank.contact_s;
        const f32 excite = 1.0f / (1.0f + ft * ft);
        bank.hz.push_back(hz);
        bank.decay.push_back(decay * (1.0f + 0.04f * dsp2::white(rng)));
        bank.amp.push_back(modes[k].gain * excite);
    }
    if (bank.hz.empty()) return make_error(ErrorCode::InvalidArgument, "No mode inside the audible band.", im.material);
    // Normalise so the summed amplitude stays near 1 at full strength.
    f32 sum = 0.0f;
    for (const f32 a : bank.amp) sum += a;
    const f32 level = (0.12f + 0.88f * std::pow(bank.strength, 0.8f)) / (std::max)(sum, 1e-6f) * 2.5f;
    f32 longest = 0.0f, amax = 0.0f;
    for (const f32 a : bank.amp) amax = (std::max)(amax, a);
    for (usize k = 0; k < bank.amp.size(); ++k) {
        bank.amp[k] *= level;
        if (bank.amp[k] > amax * level * 3.2e-4f) longest = (std::max)(longest, std::log(bank.amp[k] / (amax * level * 3.2e-4f)) / bank.decay[k]);
    }
    bank.seconds = std::clamp(longest, 0.05f, m->max_seconds);
    bank.v21 = im.v21;
    return bank;
}

namespace detail2 {

ModalRender prepare_modal(const ModalBank& bank, const ModalMaterial& material, f32 fs, u64 seed) {
    ModalRender r;
    r.frames = static_cast<usize>(bank.seconds * fs);
    f32 amax = 0.0f;
    for (const f32 a : bank.amp) amax = (std::max)(amax, a);
    r.runs.reserve(bank.hz.size());
    for (usize k = 0; k < bank.hz.size(); ++k) {
        ModeRun run = make_mode_run(bank.amp[k], bank.hz[k], bank.decay[k], fs, r.frames, amax * 3.2e-4);
        if (run.chunks > 0) r.runs.push_back(run);
    }
    std::ranges::sort(r.runs, std::greater{}, &ModeRun::chunks); // groups of similar length (AVX2 path)
    r.noise = contact_noise(bank, material, fs, seed, r.frames);
    return r;
}

// Contact noise: a high-passed burst over a few contact times (the "click" of the strike).
std::vector<f32> contact_noise(const ModalBank& bank, const ModalMaterial& material, f32 fs, u64 seed, usize frames) {
    std::vector<f32> noise;
    if (material.contact_noise > 0.0f) {
        Rng rng(seed * 0xD1B54A32D192ED03ull + 3);
        dsp2::Biquad hp;
        hp.set(fs, material.noise_hp_hz, 0.7f, 1);
        const f32 dur = (std::max)(bank.contact_s * 4.0f, 0.0015f);
        const usize nn = (std::min)(frames, static_cast<usize>(dur * 5.0f * fs));
        const f32 g = material.contact_noise * (0.2f + 0.8f * bank.strength) * (0.12f + 0.88f * std::pow(bank.strength, 0.8f));
        noise.resize(nn);
        for (usize i = 0; i < nn; ++i) {
            const f32 t = static_cast<f32>(i) / fs;
            noise[i] = g * hp.run(dsp2::white(rng)) * std::exp(-t / dur) * (std::min)(1.0f, t * fs / 8.0f);
        }
    }
    return noise;
}

void render_modal_frames(ModalRender& r, usize pos, usize n, f32* out, f32 fs) {
    std::fill(out, out + ((n + 7) / 8) * 8, 0.0f);
    const u32 chunks = static_cast<u32>((n + 7) / 8);
    if (cpu_has_avx2_fma()) {
        modal_block_avx2(r.runs.data(), r.runs.size(), static_cast<u32>(pos / 8), chunks, out);
    } else {
        modal_block(r.runs.data(), r.runs.size(), static_cast<u32>(pos / 8), chunks, out);
    }
    for (usize i = pos; i < (std::min)(pos + n, r.noise.size()); ++i) out[i - pos] += r.noise[i];
    // Fade the last 5 ms when the cap (not the decay) ends the sound.
    const usize fade = (std::min)(r.frames, static_cast<usize>(0.005f * fs));
    for (usize i = (std::max)(pos, r.frames - fade); i < (std::min)(pos + n, r.frames); ++i) {
        out[i - pos] *= static_cast<f32>(r.frames - 1 - i) / static_cast<f32>(fade);
    }
}

} // namespace detail2

void render_modal_bank(const ModalBank& bank, const ModalMaterial& material, f32 fs, u64 seed, std::vector<f32>& out,
                       usize offset) {
    if (bank.v21) {
        thread_local std::vector<f32> whole;
        render_modal_v21(bank, material, fs, seed, whole);
        if (out.size() < offset + whole.size()) out.resize(offset + whole.size(), 0.0f);
        for (usize i = 0; i < whole.size(); ++i) out[offset + i] += whole[i];
        return;
    }
    ModalRender r = prepare_modal(bank, material, fs, seed);
    const usize len = r.frames;
    if (out.size() < offset + len) out.resize(offset + len, 0.0f);
    thread_local std::vector<f32> tmp;
    tmp.resize((len + 7) / 8 * 8);
    render_modal_frames(r, 0, len, tmp.data(), fs);
    f32* o = out.data() + offset;
    for (usize i = 0; i < len; ++i) o[i] += tmp[i];
}

struct ModalVoice::State {
    ModalRender render;
    f32 fs = 48000.0f;
    usize pos = 0;                         ///< next block start (frames, multiple of 8)
    std::array<f32, kModalVoiceBlock> block{};
    usize block_used = kModalVoiceBlock;   ///< consumed frames of `block`
    usize block_valid = 0;
    std::vector<f32> whole;                ///< v2.1: pre-rendered one-shot (render() copies it out)
};

ModalVoice::ModalVoice() : s_(std::make_unique<State>()) {}
ModalVoice::~ModalVoice() = default;

Result<std::unique_ptr<ModalVoice>> ModalVoice::create(const ModalImpact& impact, u32 sample_rate) {
    const f32 fs = static_cast<f32>(sample_rate);
    auto bank = build_modal_bank(impact, fs);
    if (!bank) return std::unexpected(bank.error());
    std::unique_ptr<ModalVoice> v(new ModalVoice());
    if (bank->v21) {
        render_modal_v21(*bank, *find_modal_material(impact.material), fs, impact.seed, v->s_->whole);
        v->s_->render.frames = v->s_->whole.size();
    } else {
        v->s_->render = prepare_modal(*bank, *find_modal_material(impact.material), fs, impact.seed);
    }
    v->s_->fs = fs;
    return v;
}

usize ModalVoice::total_frames() const { return s_->render.frames; }

u32 ModalVoice::render(f32* mono, u32 frames) {
    State& s = *s_;
    if (!s.whole.empty()) {
        const u32 n = static_cast<u32>((std::min)(static_cast<usize>(frames), s.whole.size() - s.pos));
        std::copy_n(s.whole.data() + s.pos, n, mono);
        s.pos += n;
        return n;
    }
    u32 written = 0;
    while (written < frames) {
        if (s.block_used >= s.block_valid) {
            if (s.pos >= s.render.frames) break;
            s.block_valid = (std::min)(kModalVoiceBlock, s.render.frames - s.pos);
            render_modal_frames(s.render, s.pos, s.block_valid, s.block.data(), s.fs);
            s.pos += kModalVoiceBlock;
            s.block_used = 0;
        }
        const usize n = (std::min)(static_cast<usize>(frames - written), s.block_valid - s.block_used);
        std::copy_n(s.block.data() + s.block_used, n, mono + written);
        s.block_used += n;
        written += static_cast<u32>(n);
    }
    return written;
}

Result<audio::PcmSnapshot> render_modal_impact(const ModalImpact& impact, u32 sample_rate) {
    const f32 fs = static_cast<f32>(sample_rate);
    auto bank = build_modal_bank(impact, fs);
    if (!bank) return std::unexpected(bank.error());
    const ModalMaterial* m = find_modal_material(impact.material);
    std::vector<f32> buf;
    if (bank->v21) {
        render_modal_v21(*bank, *m, fs, impact.seed, buf); // straight into the result (one allocation)
    } else {
        render_modal_bank(*bank, *m, fs, impact.seed, buf, 0);
    }
    return audio::PcmSnapshot{.sample_rate = sample_rate, .channels = 1, .samples = std::move(buf)};
}

bool modal_kernel_uses_avx2() { return cpu_has_avx2_fma(); }

Result<ModalImpact> parse_modal_clip(std::string_view clip) {
    if (clip.starts_with("modal:")) clip.remove_prefix(6);
    ModalImpact im;
    const usize q = clip.find('?');
    im.material = std::string(clip.substr(0, q));
    if (find_modal_material(im.material) == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "Unknown modal material.", im.material);
    }
    std::string_view rest = q == std::string_view::npos ? std::string_view{} : clip.substr(q + 1);
    while (!rest.empty()) {
        const usize amp = rest.find('&');
        const std::string_view kv = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        const usize eq = kv.find('=');
        if (eq == std::string_view::npos) return make_error(ErrorCode::InvalidArgument, "modal clip parameter needs k=v.", std::string(kv));
        const std::string_view k = kv.substr(0, eq), v = kv.substr(eq + 1);
        f64 value = 0.0;
        const auto res = std::from_chars(v.data(), v.data() + v.size(), value);
        if (res.ec != std::errc{} || !std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument, "modal clip value is not a finite number.", std::string(kv));
        }
        const f32 f = static_cast<f32>(value);
        if (k == "impulse") im.impulse = f;
        else if (k == "speed") im.speed = f;
        else if (k == "mass") im.mass = f;
        else if (k == "size") im.size = f;
        else if (k == "position") im.position = f;
        else if (k == "strength") im.strength = f;
        else if (k == "modes") im.modes = static_cast<u32>(std::clamp(value, 0.0, 128.0));
        else if (k == "seed") im.seed = static_cast<u64>((std::max)(value, 0.0));
        else if (k == "v21") im.v21 = value != 0.0;
        else return make_error(ErrorCode::InvalidArgument, "Unknown modal clip parameter.", std::string(k));
    }
    return im;
}

} // namespace yr::audio_gen
