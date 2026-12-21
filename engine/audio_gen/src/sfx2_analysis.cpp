// Item 219 (Phase F1): Analysis-by-Synthesis for material presets. A dense physical reference (the
// material's shape formula with hundreds of modes, degenerate pairs split, mode-shape gains, Hertz
// exciter) is rendered and analysed back into a compact mode table:
//  1. frequencies: peaks of a long zero-padded Blackman-Harris FFT from the onset (sidelobes at
//     -92 dB, under the -80 dB pick floor, so leakage of a strong mode is never taken for a mode),
//     refined by parabolic interpolation of the log magnitude;
//  2. decay: the windowed DFT at each peak frequency over a short-hop STFT, a least-squares line
//     through the dB track until it falls 40 dB or reaches the noise floor;
//  3. amplitude: the frame magnitude extrapolated back to the onset with the fitted decay.
//  4. fill: modes under the pick floor come from the same shape formula above the highest resolved
//     mode, gains matched to the resolved ones, up to max_modes.
// Only own renders are analysed (no recorded or third-party audio).

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <algorithm>
#include <cmath>
#include <complex>

namespace yr::audio_gen {

using namespace detail2;

namespace {

void fft(std::vector<std::complex<f64>>& a) {
    const usize n = a.size();
    for (usize i = 1, j = 0; i < n; ++i) {
        usize bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (usize len = 2; len <= n; len <<= 1) {
        const f64 ang = -2.0 * std::numbers::pi / static_cast<f64>(len);
        const std::complex<f64> wl(std::cos(ang), std::sin(ang));
        for (usize i = 0; i < n; i += len) {
            std::complex<f64> w(1.0, 0.0);
            for (usize k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

[[nodiscard]] f64 hann(usize i, usize n) { return 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(n)); }

// 4-term Blackman-Harris: -92 dB sidelobes, main lobe +-4 bins.
[[nodiscard]] f64 blackman_harris(usize i, usize n) {
    const f64 t = 2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(n);
    return 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2.0 * t) - 0.01168 * std::cos(3.0 * t);
}

} // namespace

std::vector<FittedMode> analyze_modes(const audio::PcmSnapshot& pcm, u32 max_modes) {
    std::vector<FittedMode> modes;
    if (pcm.channels == 0 || pcm.samples.size() < 4096 || max_modes == 0) return modes;
    const usize frames = pcm.samples.size() / pcm.channels;
    std::vector<f64> x(frames);
    f64 peak = 0.0;
    for (usize i = 0; i < frames; ++i) {
        x[i] = pcm.samples[i * pcm.channels];
        peak = (std::max)(peak, std::abs(x[i]));
    }
    if (peak <= 0.0) return modes;
    usize onset = 0;
    while (onset < frames && std::abs(x[onset]) < peak * 0.01) ++onset;
    const f64 fs = pcm.sample_rate;
    // 1. Peaks of the long window (8192 samples zero-padded 4x, Blackman-Harris).
    const usize win = (std::min<usize>)(8192, frames - onset), nfft = 32768;
    std::vector<std::complex<f64>> buf(nfft);
    for (usize i = 0; i < win; ++i) buf[i] = x[onset + i] * blackman_harris(i, win);
    fft(buf);
    std::vector<f64> mag(nfft / 2);
    f64 mmax = 0.0;
    for (usize k = 0; k < mag.size(); ++k) {
        mag[k] = std::abs(buf[k]);
        mmax = (std::max)(mmax, mag[k]);
    }
    struct Cand { f64 hz, m; };
    std::vector<Cand> cands;
    const f64 floor = mmax * 1e-4; // -80 dB
    for (usize k = 3; k + 3 < mag.size(); ++k) {
        if (mag[k] < floor || mag[k] < mag[k - 1] || mag[k] < mag[k + 1] || mag[k] < mag[k - 2] || mag[k] < mag[k + 2]) continue;
        const f64 a = std::log(mag[k - 1] + 1e-30), b = std::log(mag[k] + 1e-30), c = std::log(mag[k + 1] + 1e-30);
        const f64 d = 0.5 * (a - c) / (a - 2.0 * b + c);
        const f64 hz = (static_cast<f64>(k) + (std::isfinite(d) ? std::clamp(d, -0.5, 0.5) : 0.0)) * fs / static_cast<f64>(nfft);
        if (hz > 20.0 && hz < fs * 0.45) cands.push_back({hz, mag[k]});
    }
    std::ranges::sort(cands, [](const Cand& p, const Cand& q) { return p.m > q.m; });
    if (cands.size() > max_modes * 2u) cands.resize(max_modes * 2u);
    // 2. Track each candidate through a short-hop STFT (windowed DFT at its frequency).
    const usize sw = 2048, hop = 512;
    std::vector<f64> sw_win(sw);
    f64 sw_sum = 0.0;
    for (usize i = 0; i < sw; ++i) sw_sum += (sw_win[i] = hann(i, sw));
    const usize nfr = frames > onset + sw ? (frames - onset - sw) / hop + 1 : 0;
    for (const Cand& c : cands) {
        const f64 w = 2.0 * std::numbers::pi * c.hz / fs;
        std::vector<f64> db(nfr);
        for (usize f = 0; f < nfr; ++f) {
            std::complex<f64> acc(0.0, 0.0);
            const std::complex<f64> step = std::polar(1.0, -w);
            std::complex<f64> rot = std::polar(1.0, -w * static_cast<f64>(onset + f * hop));
            for (usize i = 0; i < sw; ++i) {
                acc += x[onset + f * hop + i] * sw_win[i] * rot;
                rot *= step;
            }
            db[f] = 20.0 * std::log10(2.0 * std::abs(acc) / sw_sum + 1e-12);
        }
        if (nfr < 3) continue;
        // Fit until the track falls 40 dB below its first frame or stops falling (floor / beating).
        usize end = 1;
        while (end < nfr && db[end] > db[0] - 40.0 && db[end] > -110.0) ++end;
        end = (std::max<usize>)(end, 3);
        f64 sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (usize f = 0; f < end; ++f) {
            const f64 t = static_cast<f64>(f * hop) / fs;
            sx += t; sy += db[f]; sxx += t * t; sxy += t * db[f];
        }
        const f64 nn = static_cast<f64>(end);
        const f64 slope = (nn * sxy - sx * sy) / (nn * sxx - sx * sx);
        const f64 icpt = (sy - slope * sx) / nn;
        const f64 decay = (std::max)(-slope / 8.685889638, 0.05);
        // Amplitude at the onset: the fitted line at the first frame centre, extrapolated back.
        const f64 amp = std::pow(10.0, icpt / 20.0) * std::exp(decay * static_cast<f64>(sw / 2) / fs);
        modes.push_back({static_cast<f32>(c.hz), static_cast<f32>(decay), static_cast<f32>(amp)});
    }
    std::ranges::sort(modes, [](const FittedMode& p, const FittedMode& q) { return p.amp * p.amp / p.decay > q.amp * q.amp / q.decay; });
    if (modes.size() > max_modes) modes.resize(max_modes);
    return modes;
}

Result<audio::PcmSnapshot> render_modal_reference(const ModalMaterial& material, u32 reference_modes, u32 sample_rate, f32 seconds) {
    const f32 fs = static_cast<f32>(sample_rate);
    ModalBank bank;
    const f32 tau = material.contact_ms * 1e-3f * std::pow(2.0f, -0.2f); // reference strike: 2 m/s, reference mass
    for (const FormulaMode& md : formula_modes(material, std::clamp(reference_modes, 8u, 1024u), 0.31f, true, nullptr)) {
        const f32 hz = material.base_hz * md.ratio;
        if (hz < 20.0f || hz > (std::min)(material.max_hz, fs * 0.45f)) continue;
        const f32 ft = hz * tau;
        bank.hz.push_back(hz);
        bank.decay.push_back(material_decay(material, hz));
        bank.amp.push_back(md.gain / (1.0f + ft * ft));
    }
    if (bank.hz.empty()) return make_error(ErrorCode::InvalidArgument, "Reference has no audible mode.", material.name);
    f32 sum = 0.0f;
    for (const f32 a : bank.amp) sum += a;
    for (f32& a : bank.amp) a *= 2.0f / sum;
    bank.seconds = std::clamp(seconds, 0.2f, 10.0f);
    bank.contact_s = tau;
    bank.strength = 1.0f;
    ModalMaterial quiet = material;
    quiet.contact_noise = 0.0f; // pure modes for a clean analysis
    std::vector<f32> out;
    render_modal_bank(bank, quiet, fs, 1, out, 0);
    out.resize(static_cast<usize>(bank.seconds * fs));
    return audio::PcmSnapshot{.sample_rate = sample_rate, .channels = 1, .samples = std::move(out)};
}

Result<ModalMaterial> fit_modal_material(const ModalMaterial& material, const audio::PcmSnapshot& reference, u32 max_modes) {
    const std::vector<FittedMode> fit = analyze_modes(reference, std::clamp(max_modes, 8u, 128u));
    if (fit.size() < 4) return make_error(ErrorCode::InvalidArgument, "Too few modes found in the reference.", material.name);
    ModalMaterial out = material;
    out.table.clear();
    const f32 tau = material.contact_ms * 1e-3f * std::pow(2.0f, -0.2f);
    f32 gmax = 0.0f;
    for (const FittedMode& m : fit) {
        const f32 ft = m.hz * tau;
        // Undo the reference strike's exciter filter: build_modal_bank applies the actual one.
        const f32 gain = m.amp * (1.0f + ft * ft);
        out.table.push_back({.ratio = m.hz / material.base_hz, .decay = m.decay, .gain = gain});
        gmax = (std::max)(gmax, gain);
    }
    for (ModalMode& t : out.table) t.gain /= gmax;
    // The reference strike (2 m/s, reference mass) barely excites the high modes, so the -80 dB pick
    // floor hides them; a harder or lighter strike (shorter Hertz contact) makes them audible. The
    // shape formula the reference was rendered from fills the table above the highest resolved mode
    // up to max_modes (decay from the loss-factor law), its gains matched to the resolved modes:
    // median gain ratio over formula modes within 2 %. Modes still under -70 dB are culled at render.
    const u32 want = std::clamp(max_modes, 8u, 128u);
    if (out.table.size() < want) {
        const std::vector<FormulaMode> formula = formula_modes(material, want * 4u, 0.31f, true, nullptr);
        std::vector<f32> ratios;
        f32 top = 0.0f;
        for (const ModalMode& t : out.table) {
            top = (std::max)(top, t.ratio);
            for (const FormulaMode& fm : formula) {
                if (fm.gain > 0.0f && std::abs(fm.ratio / t.ratio - 1.0f) < 0.02f) {
                    ratios.push_back(t.gain / fm.gain);
                    break;
                }
            }
        }
        std::ranges::sort(ratios);
        const f32 scale = ratios.empty() ? 1.0f : ratios[ratios.size() / 2];
        const f32 nyq = (std::min)(material.max_hz, static_cast<f32>(reference.sample_rate) * 0.45f);
        for (const FormulaMode& fm : formula) {
            if (out.table.size() >= want) break;
            const f32 hz = material.base_hz * fm.ratio;
            if (fm.ratio <= top * 1.02f || hz > nyq || fm.gain <= 0.0f) continue;
            out.table.push_back({.ratio = fm.ratio, .decay = material_decay(material, hz), .gain = fm.gain * scale});
        }
    }
    for (ModalMode& t : out.table) {
        t.ratio = std::round(t.ratio * 1e5f) / 1e5f; // keeps the JSON short
        t.decay = std::round(t.decay * 1e3f) / 1e3f;
        t.gain = std::round(t.gain * 1e5f) / 1e5f;
    }
    return out;
}

} // namespace yr::audio_gen
