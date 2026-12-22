// Item 221 (Phase F2-a): minimal RIFF WAV reader for the lipsync bake (no audio dependency).

#include "yunreal/facial/viseme.hpp"

#include <cstring>
#include <fstream>
#include <iterator>

namespace yr::facial {

namespace {

[[nodiscard]] u32 rd32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8u) | (static_cast<u32>(p[2]) << 16u) |
           (static_cast<u32>(p[3]) << 24u);
}
[[nodiscard]] u16 rd16(const u8* p) noexcept { return static_cast<u16>(p[0] | (p[1] << 8u)); }

} // namespace

Result<MonoPcm> parse_wav_mono(std::span<const u8> b) {
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) {
        return make_error(ErrorCode::ParseError, "Not a RIFF WAVE file.");
    }
    u16 format = 0, channels = 0, bits = 0;
    u32 rate = 0;
    std::span<const u8> data;
    for (usize o = 12; o + 8 <= b.size();) {
        const u32 size = rd32(b.data() + o + 4);
        const usize body = o + 8;
        if (body + size > b.size()) {
            if (std::memcmp(b.data() + o, "data", 4) == 0) data = b.subspan(body); // truncated data chunk: take what is there
            break;
        }
        if (std::memcmp(b.data() + o, "fmt ", 4) == 0 && size >= 16) {
            format = rd16(b.data() + body);
            channels = rd16(b.data() + body + 2);
            rate = rd32(b.data() + body + 4);
            bits = rd16(b.data() + body + 14);
            if (format == 0xFFFEu && size >= 26) format = rd16(b.data() + body + 24); // WAVE_FORMAT_EXTENSIBLE
        } else if (std::memcmp(b.data() + o, "data", 4) == 0) {
            data = b.subspan(body, size);
        }
        o = body + size + (size & 1u);
    }
    const bool pcm = format == 1u && (bits == 16u || bits == 24u || bits == 32u);
    const bool flt = format == 3u && bits == 32u;
    if ((!pcm && !flt) || channels == 0u || rate == 0u || data.empty()) {
        return make_error(ErrorCode::UnsupportedFeature, "WAV must be PCM 16/24/32-bit or float 32 with a data chunk.");
    }
    const usize bytes = bits / 8u;
    const usize frames = data.size() / (bytes * channels);
    MonoPcm out{.sample_rate = rate, .samples = std::vector<f32>(frames, 0.0f)};
    for (usize f = 0; f < frames; ++f) {
        f32 sum = 0.0f;
        for (usize c = 0; c < channels; ++c) {
            const u8* p = data.data() + (f * channels + c) * bytes;
            if (flt) {
                f32 v = 0.0f;
                std::memcpy(&v, p, 4);
                sum += v;
            } else if (bits == 16u) {
                sum += static_cast<f32>(static_cast<i16>(rd16(p))) / 32768.0f;
            } else if (bits == 24u) {
                const i32 v = static_cast<i32>((static_cast<u32>(p[0]) << 8u) | (static_cast<u32>(p[1]) << 16u) | (static_cast<u32>(p[2]) << 24u)) >> 8;
                sum += static_cast<f32>(v) / 8388608.0f;
            } else {
                sum += static_cast<f32>(static_cast<f64>(static_cast<i32>(rd32(p))) / 2147483648.0);
            }
        }
        out.samples[f] = sum / static_cast<f32>(channels);
    }
    return out;
}

Result<MonoPcm> read_wav_mono(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "WAV file not found.", path.generic_string());
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse_wav_mono(bytes);
}

} // namespace yr::facial
