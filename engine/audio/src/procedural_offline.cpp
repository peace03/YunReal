// Item 175: procedural clip id parsing, offline render (MCP preview, tests), 16-bit WAV writer and
// a small spectral analysis. The graph runtime is procedural_dsp.cpp.
#include "procedural_internal.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <fstream>
#include <numbers>

namespace yr::audio {

namespace {

/// In-place iterative radix-2 FFT (size power of two).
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
            for (usize j = 0; j < len / 2; ++j) {
                const std::complex<f64> u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

} // namespace

Result<ProceduralSpec> parse_procedural_clip(std::string_view clip) {
    if (clip.starts_with("proc:")) clip.remove_prefix(5);
    const usize q = clip.find('?');
    ProceduralSpec spec;
    spec.preset = std::string(clip.substr(0, q));
    const ProceduralPresetInfo* info = find_procedural_preset(spec.preset);
    if (info == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "Unknown procedural preset.", spec.preset);
    }
    for (usize s = 0; s < info->params.size(); ++s) spec.values[s] = info->params[s].default_value;
    spec.length_s = info->one_shot_seconds;
    std::string_view rest = q == std::string_view::npos ? std::string_view{} : clip.substr(q + 1);
    while (!rest.empty()) {
        const usize amp = rest.find('&');
        const std::string_view kv = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        const usize eq = kv.find('=');
        if (eq == std::string_view::npos) {
            return make_error(ErrorCode::InvalidArgument, "Procedural parameter needs key=value.", std::string(kv));
        }
        const std::string_view key = kv.substr(0, eq), val = kv.substr(eq + 1);
        f64 v = 0.0;
        const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), v);
        if (ec != std::errc{} || ptr != val.data() + val.size() || !std::isfinite(v)) {
            return make_error(ErrorCode::InvalidArgument, "Procedural parameter value is not a finite number.",
                              std::string(kv));
        }
        if (key == "gain") {
            spec.gain = std::clamp(static_cast<f32>(v), 0.0f, 4.0f);
            continue;
        }
        if (key == "seed") {
            spec.seed = static_cast<u64>((std::max)(v, 0.0));
            continue;
        }
        if (key == "len") {
            spec.length_s = std::clamp(static_cast<f32>(v), 0.0f, 30.0f);
            continue;
        }
        bool found = false;
        for (usize s = 0; s < info->params.size(); ++s) {
            if (info->params[s].name == key) {
                const auto& p = info->params[s];
                spec.values[s] = std::clamp(static_cast<f32>(v), p.min_value, p.max_value);
                spec.fixed[s] = true;
                found = true;
            }
        }
        if (!found) {
            return make_error(ErrorCode::InvalidArgument, "Unknown procedural parameter.", std::string(key));
        }
    }
    return spec;
}

Result<PcmSnapshot> render_procedural(std::string_view clip, f32 seconds, u32 sample_rate, u32 channels,
                                      const std::vector<f32>& drive, f32 trigger_hz) {
    if (!std::isfinite(seconds) || seconds <= 0.0f || seconds > 60.0f || channels == 0 || channels > 8) {
        return make_error(ErrorCode::InvalidArgument, "render_procedural needs 0 < seconds <= 60 and 1-8 channels.");
    }
    auto spec = parse_procedural_clip(clip);
    if (!spec) return std::unexpected(spec.error());
    auto g = ProceduralGraph::create(*spec, sample_rate, channels);
    if (!g) return std::unexpected(g.error());
    for (u32 s = 0; s < drive.size() && s < kProceduralSlots; ++s) (*g)->set_drive(s, drive[s]);
    if (spec->length_s > 0.0f && !(trigger_hz > 0.0f)) (*g)->trigger(); // item 194 one-shot
    PcmSnapshot out;
    out.sample_rate = sample_rate;
    out.channels = channels;
    const u32 frames = static_cast<u32>(seconds * static_cast<f32>(sample_rate));
    out.samples.assign(static_cast<usize>(frames) * channels, 0.0f);
    const f64 period = trigger_hz > 0.0f ? static_cast<f64>(sample_rate) / trigger_hz : 0.0;
    f64 next_trigger = 0.0;
    for (u32 f = 0; f < frames; f += dsp::kBlock) {
        if (period > 0.0 && static_cast<f64>(f) >= next_trigger) {
            (*g)->trigger();
            next_trigger += period;
        }
        const u32 n = (std::min)(dsp::kBlock, frames - f);
        (*g)->render(out.samples.data() + static_cast<usize>(f) * channels, n, channels);
    }
    return out;
}

Result<void> write_wav16(const std::filesystem::path& path, const PcmSnapshot& pcm) {
    if (pcm.channels == 0 || pcm.sample_rate == 0) {
        return make_error(ErrorCode::InvalidArgument, "write_wav16 needs channels and sample rate.");
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot open WAV for writing.", path.string());
    const auto u32le = [&](u32 v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16le = [&](u16 v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const u32 data_bytes = static_cast<u32>(pcm.samples.size() * 2);
    f.write("RIFF", 4);
    u32le(36 + data_bytes);
    f.write("WAVEfmt ", 8);
    u32le(16);
    u16le(1);
    u16le(static_cast<u16>(pcm.channels));
    u32le(pcm.sample_rate);
    u32le(pcm.sample_rate * pcm.channels * 2);
    u16le(static_cast<u16>(pcm.channels * 2));
    u16le(16);
    f.write("data", 4);
    u32le(data_bytes);
    for (const f32 s : pcm.samples) {
        const auto v = static_cast<i16>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
        f.write(reinterpret_cast<const char*>(&v), 2);
    }
    if (!f) return make_error(ErrorCode::IoError, "WAV write failed.", path.string());
    return {};
}

PcmAnalysis analyze_pcm(const PcmSnapshot& pcm) {
    PcmAnalysis a;
    if (pcm.channels == 0 || pcm.samples.empty()) return a;
    const usize frames = pcm.samples.size() / pcm.channels;
    f64 acc = 0.0;
    for (usize i = 0; i < frames; ++i) {
        const f32 x = pcm.samples[i * pcm.channels];
        acc += static_cast<f64>(x) * x;
        a.peak = (std::max)(a.peak, std::abs(x));
    }
    a.rms = static_cast<f32>(std::sqrt(acc / static_cast<f64>(frames)));
    // Spectral centroid from 1024-point FFTs (Hann) averaged over up to 16 windows.
    constexpr usize kN = 1024;
    std::vector<f64> mag(kN / 2, 0.0);
    std::vector<std::complex<f64>> x(kN);
    usize windows = 0;
    for (usize start = 0; start + kN <= frames && windows < 16; start += (std::max<usize>)(kN, frames / 16), ++windows) {
        for (usize n = 0; n < kN; ++n) {
            const f64 w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(n) / kN);
            x[n] = pcm.samples[(start + n) * pcm.channels] * w;
        }
        fft(x);
        for (usize k = 1; k < kN / 2; ++k) mag[k] += std::abs(x[k]);
    }
    f64 num = 0.0, den = 0.0;
    for (usize k = 1; k < kN / 2; ++k) {
        num += mag[k] * static_cast<f64>(k) * pcm.sample_rate / kN;
        den += mag[k];
    }
    a.spectral_centroid_hz = den > 0.0 ? static_cast<f32>(num / den) : 0.0f;
    return a;
}

} // namespace yr::audio
