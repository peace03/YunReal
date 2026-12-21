// Item 215 (Phase E5): RIFF WAV read (PCM 16/24/32, IEEE float 32, WAVE_FORMAT_EXTENSIBLE) and write
// (float 32 keeps over-level samples for the gate; 16-bit PCM for delivery), plus the generators'
// post chain (DC block, silence trim, fades, peak normalisation).

#include "yunreal/audio_gen/wav_gate.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace yr::audio_gen {

namespace {

[[nodiscard]] u32 rd32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<u32>(p[3]) << 24); }
[[nodiscard]] u16 rd16(const u8* p) { return static_cast<u16>(p[0] | (p[1] << 8)); }

} // namespace

Result<audio::PcmSnapshot> read_wav(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::NotFound, "Cannot open WAV.", path.string());
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        return make_error(ErrorCode::ParseError, "Not a RIFF/WAVE file.", path.string());
    }
    u16 format = 0, channels = 0, bits = 0;
    u32 rate = 0;
    const u8* data = nullptr;
    usize data_size = 0;
    for (usize pos = 12; pos + 8 <= bytes.size();) {
        const u8* chunk = bytes.data() + pos;
        const usize size = rd32(chunk + 4);
        const usize body = pos + 8;
        const usize avail = (std::min)(size, bytes.size() - body);
        if (std::memcmp(chunk, "fmt ", 4) == 0 && avail >= 16) {
            format = rd16(chunk + 8);
            channels = rd16(chunk + 10);
            rate = rd32(chunk + 12);
            bits = rd16(chunk + 22);
            if (format == 0xFFFE && avail >= 26) format = rd16(chunk + 8 + 24); // sub-format GUID head
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            data = chunk + 8;
            data_size = avail;
        }
        pos = body + size + (size & 1);
    }
    if (data == nullptr || channels == 0 || rate == 0) {
        return make_error(ErrorCode::ParseError, "WAV has no fmt / data chunk.", path.string());
    }
    const bool is_float = format == 3 && bits == 32;
    const bool is_pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
    if (!is_float && !is_pcm) {
        return make_error(ErrorCode::UnsupportedFeature, "WAV must be PCM 16/24/32-bit or float 32.", path.string());
    }
    const usize bytes_per = bits / 8;
    const usize count = data_size / bytes_per / channels * channels;
    audio::PcmSnapshot pcm{.sample_rate = rate, .channels = channels};
    pcm.samples.resize(count);
    for (usize i = 0; i < count; ++i) {
        const u8* p = data + i * bytes_per;
        f32 v = 0.0f;
        if (is_float) {
            std::memcpy(&v, p, 4);
        } else if (bits == 16) {
            v = static_cast<f32>(static_cast<i16>(rd16(p))) / 32768.0f;
        } else if (bits == 24) {
            const i32 s = static_cast<i32>((p[0] << 8) | (p[1] << 16) | (static_cast<u32>(p[2]) << 24)) >> 8;
            v = static_cast<f32>(s) / 8388608.0f;
        } else {
            v = static_cast<f32>(static_cast<f64>(static_cast<i32>(rd32(p))) / 2147483648.0);
        }
        pcm.samples[i] = v;
    }
    return pcm;
}

Result<void> write_wav(const std::filesystem::path& path, const audio::PcmSnapshot& pcm, bool float32) {
    if (pcm.channels == 0 || pcm.sample_rate == 0) {
        return make_error(ErrorCode::InvalidArgument, "write_wav needs channels and sample rate.");
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot open WAV for writing.", path.string());
    const auto u32le = [&](u32 v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16le = [&](u16 v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const u16 bytes_per = float32 ? 4 : 2;
    const u32 data_bytes = static_cast<u32>(pcm.samples.size() * bytes_per);
    f.write("RIFF", 4);
    u32le(36 + data_bytes);
    f.write("WAVEfmt ", 8);
    u32le(16);
    u16le(float32 ? 3 : 1);
    u16le(static_cast<u16>(pcm.channels));
    u32le(pcm.sample_rate);
    u32le(pcm.sample_rate * pcm.channels * bytes_per);
    u16le(static_cast<u16>(pcm.channels * bytes_per));
    u16le(static_cast<u16>(bytes_per * 8));
    f.write("data", 4);
    u32le(data_bytes);
    for (const f32 s : pcm.samples) {
        if (float32) {
            f.write(reinterpret_cast<const char*>(&s), 4);
        } else {
            const auto v = static_cast<i16>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
            f.write(reinterpret_cast<const char*>(&v), 2);
        }
    }
    if (!f) return make_error(ErrorCode::IoError, "WAV write failed.", path.string());
    return {};
}

Result<WavGateReport> verify_wav(const std::filesystem::path& path, const WavGateOptions& options) {
    auto pcm = read_wav(path);
    if (!pcm) return std::unexpected(pcm.error());
    return verify_pcm(*pcm, options);
}

void finish_pcm(audio::PcmSnapshot& pcm, f32 peak_dbfs, f32 pad_s, f32 max_lufs) {
    const u32 ch = pcm.channels;
    if (ch == 0 || pcm.samples.empty()) return;
    const usize frames = pcm.samples.size() / ch;
    // DC block: one-pole high-pass around 10 Hz.
    const f32 r = 1.0f - (2.0f * 3.14159265f * 10.0f / static_cast<f32>(pcm.sample_rate));
    for (u32 c = 0; c < ch; ++c) {
        f32 x1 = 0.0f, y1 = 0.0f;
        for (usize i = 0; i < frames; ++i) {
            f32& s = pcm.samples[i * ch + c];
            const f32 y = s - x1 + r * y1;
            x1 = s;
            y1 = y;
            s = y;
        }
    }
    // Trim silence below -60 dBFS at both ends, keeping `pad_s`.
    constexpr f32 kGate = 0.001f;
    usize first = frames, last = 0;
    for (usize i = 0; i < frames; ++i) {
        for (u32 c = 0; c < ch; ++c) {
            if (std::abs(pcm.samples[i * ch + c]) > kGate) {
                first = (std::min)(first, i);
                last = i;
            }
        }
    }
    if (first < frames) {
        const usize pad = static_cast<usize>(pad_s * static_cast<f32>(pcm.sample_rate));
        const usize a = first > pad ? first - pad : 0;
        const usize b = (std::min)(frames, last + pad + 1);
        pcm.samples = std::vector<f32>(pcm.samples.begin() + static_cast<std::ptrdiff_t>(a * ch),
                                       pcm.samples.begin() + static_cast<std::ptrdiff_t>(b * ch));
    }
    const usize n = pcm.samples.size() / ch;
    const usize fade = (std::min)(n / 4, static_cast<usize>(0.003f * static_cast<f32>(pcm.sample_rate)));
    for (usize i = 0; i < fade; ++i) {
        const f32 g = static_cast<f32>(i) / static_cast<f32>(fade);
        for (u32 c = 0; c < ch; ++c) {
            pcm.samples[i * ch + c] *= g;
            pcm.samples[(n - 1 - i) * ch + c] *= g;
        }
    }
    f32 peak = 0.0f;
    for (const f32 s : pcm.samples) peak = (std::max)(peak, std::abs(s));
    if (peak > 1e-6f) {
        f32 g = std::pow(10.0f, peak_dbfs / 20.0f) / peak;
        for (f32& s : pcm.samples) s *= g;
        // Loudness ceiling: sustained full-scale tones (alarms, square waves) are turned down further.
        const f32 lufs = verify_pcm(pcm).loudness_lufs;
        if (lufs > max_lufs) {
            g = std::pow(10.0f, (max_lufs - lufs) / 20.0f);
            for (f32& s : pcm.samples) s *= g;
        }
    }
}

} // namespace yr::audio_gen
