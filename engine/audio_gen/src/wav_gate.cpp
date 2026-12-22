// Item 215 (Phase E5): WAV quality gate measures. Own implementation; the idea of judging raw and
// finished audio separately and of counting clipped "flat tops" rather than only full-scale
// samples follows the pattern described in mirli-ai/soundbox (MIT, server/src/audio/qa.ts), no
// code from it is used. Loudness follows ITU-R BS.1770-4 (K-weighting, 400 ms blocks with 75%
// overlap, -70 LUFS absolute and -10 LU relative gates); true peak uses 4x windowed-sinc
// oversampling (BS.1770-4 Annex 2 method).

#include "yunreal/audio_gen/wav_gate.hpp"

#include <algorithm>
#include <cmath>
#include <array>
#include <complex>
#include <numbers>

namespace yr::audio_gen {

namespace {

[[nodiscard]] f32 to_db(f64 v) { return v > 1e-12 ? static_cast<f32>(20.0 * std::log10(v)) : -120.0f; }

struct Biquad {
    f64 b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    f64 z1 = 0, z2 = 0;
    f64 run(f64 x) {
        const f64 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// BS.1770 K-weighting designed for any rate (pre-filter shelf + RLB high-pass).
[[nodiscard]] std::array<Biquad, 2> k_weighting(f64 fs) {
    std::array<Biquad, 2> f{};
    {
        const f64 g = 3.99984385397, fc = 1681.974450955533, q = 0.7071752369554196;
        const f64 a = std::pow(10.0, g / 40.0), w0 = 2.0 * std::numbers::pi * fc / fs;
        const f64 alpha = std::sin(w0) / (2.0 * q), cw = std::cos(w0), sa = 2.0 * std::sqrt(a) * alpha;
        const f64 a0 = (a + 1) - (a - 1) * cw + sa;
        f[0].b0 = a * ((a + 1) + (a - 1) * cw + sa) / a0;
        f[0].b1 = -2 * a * ((a - 1) + (a + 1) * cw) / a0;
        f[0].b2 = a * ((a + 1) + (a - 1) * cw - sa) / a0;
        f[0].a1 = 2 * ((a - 1) - (a + 1) * cw) / a0;
        f[0].a2 = ((a + 1) - (a - 1) * cw - sa) / a0;
    }
    {
        const f64 fc = 38.13547087602444, q = 0.5003270373238773;
        const f64 w0 = 2.0 * std::numbers::pi * fc / fs, alpha = std::sin(w0) / (2.0 * q), cw = std::cos(w0);
        const f64 a0 = 1 + alpha;
        f[1].b0 = (1 + cw) / 2 / a0;
        f[1].b1 = -(1 + cw) / a0;
        f[1].b2 = (1 + cw) / 2 / a0;
        f[1].a1 = -2 * cw / a0;
        f[1].a2 = (1 - alpha) / a0;
    }
    return f;
}

[[nodiscard]] f32 integrated_loudness(const audio::PcmSnapshot& pcm, usize frames) {
    const u32 ch = pcm.channels;
    std::vector<f64> z(frames, 0.0); // sum over channels of K-weighted squares
    for (u32 c = 0; c < (std::min)(ch, 2u); ++c) {
        auto k = k_weighting(pcm.sample_rate);
        for (usize i = 0; i < frames; ++i) {
            const f64 y = k[1].run(k[0].run(pcm.samples[i * ch + c]));
            z[i] += y * y;
        }
    }
    const usize block = static_cast<usize>(0.4 * pcm.sample_rate);
    const usize hop = block / 4;
    std::vector<f64> blocks;
    if (frames < block) {
        f64 s = 0.0;
        for (f64 v : z) s += v;
        if (frames > 0) blocks.push_back(s / static_cast<f64>(frames));
    } else {
        for (usize start = 0; start + block <= frames; start += hop) {
            f64 s = 0.0;
            for (usize i = start; i < start + block; ++i) s += z[i];
            blocks.push_back(s / static_cast<f64>(block));
        }
    }
    const auto lufs = [](f64 ms) { return -0.691 + 10.0 * std::log10((std::max)(ms, 1e-20)); };
    f64 sum = 0.0;
    usize n = 0;
    for (f64 b : blocks) {
        if (lufs(b) > -70.0) { sum += b; ++n; }
    }
    if (n == 0) return -120.0f;
    const f64 rel = lufs(sum / static_cast<f64>(n)) - 10.0;
    sum = 0.0;
    n = 0;
    for (f64 b : blocks) {
        if (lufs(b) > -70.0 && lufs(b) > rel) { sum += b; ++n; }
    }
    return n == 0 ? -120.0f : static_cast<f32>(lufs(sum / static_cast<f64>(n)));
}

// 4x oversampled peak (12 taps per phase, Hann windowed sinc), all channels.
[[nodiscard]] f64 true_peak(const audio::PcmSnapshot& pcm, usize frames) {
    constexpr int kTaps = 12, kOver = 4;
    std::array<std::array<f64, kTaps>, kOver> h{};
    for (int p = 1; p < kOver; ++p) {
        const f64 frac = static_cast<f64>(p) / kOver;
        for (int t = 0; t < kTaps; ++t) {
            const f64 x = static_cast<f64>(t - kTaps / 2 + 1) - frac; // distance to the tap
            const f64 sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
            const f64 w = 0.5 + 0.5 * std::cos(std::numbers::pi * x / (kTaps / 2));
            h[p][t] = sinc * w;
        }
    }
    const u32 ch = pcm.channels;
    f64 peak = 0.0;
    for (usize i = 0; i < frames; ++i) {
        for (u32 c = 0; c < ch; ++c) {
            peak = (std::max)(peak, static_cast<f64>(std::abs(pcm.samples[i * ch + c])));
            if (i + kTaps / 2 >= frames || i < kTaps / 2) continue;
            for (int p = 1; p < kOver; ++p) {
                f64 acc = 0.0;
                for (int t = 0; t < kTaps; ++t) acc += h[p][t] * pcm.samples[(i + t - kTaps / 2 + 1) * ch + c];
                peak = (std::max)(peak, std::abs(acc));
            }
        }
    }
    return peak;
}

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
            std::complex<f64> w(1.0);
            for (usize k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Energy-weighted spectral flatness of the mono mix over 100 Hz - 10 kHz, frames within 30 dB of
// the loudest one (silent gaps between notes are "flat" and must not count).
[[nodiscard]] f32 spectral_flatness(const std::vector<f32>& mono, u32 rate) {
    constexpr usize kN = 1024, kHop = 256;
    if (mono.size() < kN) return 0.0f;
    std::vector<f64> flat, energy;
    std::vector<std::complex<f64>> x(kN);
    const usize k0 = static_cast<usize>(100.0 * kN / rate), k1 = (std::min)(kN / 2, static_cast<usize>(10000.0 * kN / rate));
    for (usize s = 0; s + kN <= mono.size(); s += kHop) {
        for (usize i = 0; i < kN; ++i) {
            x[i] = mono[s + i] * (0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(i) / kN));
        }
        fft(x);
        f64 log_sum = 0.0, sum = 0.0;
        for (usize k = (std::max<usize>)(k0, 1); k < k1; ++k) {
            const f64 pw = std::norm(x[k]) + 1e-12;
            log_sum += std::log(pw);
            sum += pw;
        }
        const f64 m = static_cast<f64>(k1 - (std::max<usize>)(k0, 1));
        flat.push_back(std::exp(log_sum / m) / (sum / m));
        energy.push_back(sum);
    }
    const f64 emax = *std::ranges::max_element(energy);
    f64 num = 0.0, den = 0.0;
    for (usize i = 0; i < flat.size(); ++i) {
        if (energy[i] > emax * 1e-3) { num += flat[i] * energy[i]; den += energy[i]; }
    }
    return den > 0.0 ? static_cast<f32>(num / den) : 0.0f;
}

// Loop seam: the wrap (last frame -> first frame) is judged against what the file itself does between
// neighbouring samples and neighbouring 50 ms windows, so busy or percussive material is not failed
// for steps it also takes in the middle.
void judge_seam(const audio::PcmSnapshot& pcm, usize frames, const std::vector<f32>& mono,
                const WavGateLimits& lim, WavGateReport& r, bool& broken) {
    const u32 ch = pcm.channels;
    const usize win = (std::max<usize>)(1, pcm.sample_rate / 20);
    if (frames < 4 * win) return;
    const auto percentile = [](std::vector<f32>& v, f64 q) {
        const auto k = static_cast<std::ptrdiff_t>(q * static_cast<f64>(v.size() - 1));
        std::nth_element(v.begin(), v.begin() + k, v.end());
        return v[static_cast<usize>(k)];
    };
    std::vector<f32> steps(frames - 1);
    for (u32 c = 0; c < ch; ++c) {
        for (usize i = 1; i < frames; ++i) steps[i - 1] = std::abs(pcm.samples[i * ch + c] - pcm.samples[(i - 1) * ch + c]);
        const f32 inner = (std::max)(percentile(steps, 0.999), 1e-4f);
        const f32 wrap = std::abs(pcm.samples[c] - pcm.samples[(frames - 1) * ch + c]);
        r.seam_jump_ratio = (std::max)(r.seam_jump_ratio, wrap / inner);
    }
    const auto level = [&mono, win](usize start) {
        f64 e = 0.0;
        for (usize i = start; i < start + win; ++i) e += static_cast<f64>(mono[i]) * mono[i];
        return to_db((std::max)(std::sqrt(e / static_cast<f64>(win)), 1e-3)); // -60 dBFS floor
    };
    std::vector<f32> level_steps;
    for (usize s = win; s + win <= frames; s += win) level_steps.push_back(std::abs(level(s) - level(s - win)));
    r.seam_level_db = std::abs(level(0) - level(frames - win));
    broken = r.seam_jump_ratio > 1.0f ||
             r.seam_level_db > (std::max)(percentile(level_steps, 0.99), lim.max_seam_level_db);
}

} // namespace

WavGateReport verify_pcm(const audio::PcmSnapshot& pcm, const WavGateOptions& options) {
    const WavGateLimits& lim = options.limits;
    WavGateReport r{.sample_rate = pcm.sample_rate, .channels = pcm.channels};
    const u32 ch = pcm.channels;
    const usize frames = ch == 0 ? 0 : pcm.samples.size() / ch;
    const auto fail = [&r](const char* code) {
        r.failures.emplace_back(code);
        r.pass = false;
        r.verdict = "fail";
    };
    if (frames == 0 || pcm.sample_rate == 0) {
        fail("empty");
        return r;
    }
    r.duration_s = static_cast<f32>(frames) / static_cast<f32>(pcm.sample_rate);
    std::vector<f32> mono(frames, 0.0f);
    f64 peak = 0.0, sq = 0.0, sum = 0.0;
    for (usize i = 0; i < frames; ++i) {
        for (u32 c = 0; c < ch; ++c) {
            const f32 s = pcm.samples[i * ch + c];
            mono[i] += s / static_cast<f32>(ch);
            peak = (std::max)(peak, static_cast<f64>(std::abs(s)));
            sq += static_cast<f64>(s) * s;
            sum += s;
            if (std::abs(s) >= 0.9999f) ++r.overs;
        }
    }
    const f64 n = static_cast<f64>(frames) * ch;
    r.peak_dbfs = to_db(peak);
    r.rms_dbfs = to_db(std::sqrt(sq / n));
    r.dc_offset = static_cast<f32>(sum / n);

    // Silence: 50 ms blocks of the mono mix.
    const usize blk = (std::max<usize>)(1, pcm.sample_rate / 20);
    usize blocks = 0, quiet = 0;
    for (usize s = 0; s < frames; s += blk, ++blocks) {
        f64 e = 0.0;
        const usize end = (std::min)(frames, s + blk);
        for (usize i = s; i < end; ++i) e += static_cast<f64>(mono[i]) * mono[i];
        if (to_db(std::sqrt(e / static_cast<f64>(end - s))) < lim.silent_block_dbfs) ++quiet;
    }
    r.silent_share = static_cast<f32>(quiet) / static_cast<f32>((std::max<usize>)(blocks, 1));

    // Flat tops: >= 3 identical samples at a high level entered and left by a steep step (a clipped
    // waveform, also after it was turned down). Smooth low-frequency peaks move by ~1 LSB per sample.
    const f32 level = (std::max)(0.25f, static_cast<f32>(peak) * 0.5f);
    constexpr f32 kSame = 1e-6f, kSteep = 6e-4f;
    for (u32 c = 0; c < ch; ++c) {
        usize i = 1;
        while (i + 1 < frames) {
            const f32 v = pcm.samples[i * ch + c];
            usize j = i;
            while (j + 1 < frames && std::abs(pcm.samples[(j + 1) * ch + c] - v) <= kSame) ++j;
            if (j - i + 1 >= 3 && std::abs(v) >= level) {
                const f32 in = std::abs(v - pcm.samples[(i - 1) * ch + c]);
                const f32 out = j + 1 < frames ? std::abs(v - pcm.samples[(j + 1) * ch + c]) : in;
                if (in > kSteep && out > kSteep) ++r.flat_runs;
            }
            i = j + 1;
        }
    }

    // Clicks: single-sample spikes whose second difference is far above its local RMS (white noise
    // stays near its own level; square-wave edges are steps, not spikes).
    {
        std::vector<f32> e(frames, 0.0f);
        for (usize i = 1; i + 1 < frames; ++i) e[i] = std::abs(mono[i - 1] - 2.0f * mono[i] + mono[i + 1]);
        constexpr usize kWin = 256;
        f64 acc = 0.0;
        for (usize i = 0; i < (std::min)(frames, 2 * kWin + 1); ++i) acc += static_cast<f64>(e[i]) * e[i];
        for (usize i = 1; i + 1 < frames; ++i) {
            if (i > kWin && i + kWin < frames) {
                acc += static_cast<f64>(e[i + kWin]) * e[i + kWin] - static_cast<f64>(e[i - kWin - 1]) * e[i - kWin - 1];
            }
            const f64 local = std::sqrt((std::max)(acc, 0.0) / (2 * kWin + 1));
            // A spike, not an edge: the sample stands out from both neighbours in the same direction.
            const f32 d1 = mono[i] - mono[i - 1], d2 = mono[i] - mono[i + 1];
            if (d1 * d2 > 0.0f && (std::min)(std::abs(d1), std::abs(d2)) > 0.25f && e[i] > 0.5f && e[i] > 8.0 * local) ++r.clicks;
        }
    }

    r.loudness_lufs = integrated_loudness(pcm, frames);
    r.true_peak_dbtp = to_db(true_peak(pcm, frames));
    r.spectral_flatness = spectral_flatness(mono, pcm.sample_rate);
    bool seam_broken = false;
    if (options.loop) judge_seam(pcm, frames, mono, lim, r, seam_broken);

    if (r.peak_dbfs < lim.silent_peak_dbfs) {
        fail("silent");
    } else if (r.silent_share > lim.max_silent_share) {
        fail("mostly_silent");
    }
    if (r.flat_runs >= lim.clip_fail_runs) fail("clipped");
    if (r.overs > lim.max_overs) fail("overs");
    if (r.true_peak_dbtp > lim.max_true_peak_dbtp) fail("over_level");
    if (r.loudness_lufs > lim.max_loudness_lufs) fail("too_loud");
    if (std::abs(r.dc_offset) > lim.max_dc_offset) fail("dc_offset");
    if (r.clicks > lim.max_clicks) fail("clicks");
    if (seam_broken) fail("loop_seam");
    if (options.tonal && r.peak_dbfs >= lim.silent_peak_dbfs && r.spectral_flatness > lim.max_tonal_flatness) fail("noisy_tone");
    return r;
}

} // namespace yr::audio_gen
