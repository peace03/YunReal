#include "gif_writer.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace yr::cli {

namespace {

constexpr std::array<u8, 16> kBayer4{0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
constexpr u32 kLevels = 6; // 6x6x6 cube: equal steps keep greys neutral

void put16(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v & 0xFFu));
    out.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
}

struct BitWriter {
    std::vector<u8> bytes;
    u32 acc = 0;
    u32 bits = 0;

    void write(u32 code, u32 size) {
        acc |= code << bits;
        bits += size;
        while (bits >= 8u) {
            bytes.push_back(static_cast<u8>(acc & 0xFFu));
            acc >>= 8u;
            bits -= 8u;
        }
    }
    void flush() {
        if (bits > 0u) bytes.push_back(static_cast<u8>(acc & 0xFFu));
        acc = 0;
        bits = 0;
    }
};

} // namespace

std::vector<u8> quantize_rgb666(const asset::ImageRgba8& image) {
    std::vector<u8> out(usize{image.width} * image.height);
    for (u32 y = 0; y < image.height; ++y) {
        for (u32 x = 0; x < image.width; ++x) {
            const usize p = usize{y} * image.width + x;
            const f32 threshold = (static_cast<f32>(kBayer4[(y & 3u) * 4u + (x & 3u)]) + 0.5f) / 16.0f;
            std::array<u32, 3> q{};
            for (usize c = 0; c < 3; ++c) {
                const f32 v = static_cast<f32>(image.pixels[p * 4 + c]) * static_cast<f32>(kLevels - 1u) / 255.0f;
                q[c] = (std::min)(static_cast<u32>(v + threshold), kLevels - 1u);
            }
            out[p] = static_cast<u8>(q[0] * 36u + q[1] * 6u + q[2]);
        }
    }
    return out;
}

// Same scheme as the public-domain gif.h encoder: codes grow from 9 to 12 bits, clear at 4095.
std::vector<u8> gif_lzw_encode(std::span<const u8> indices) {
    constexpr u32 kMinCodeSize = 8;
    constexpr u32 kClear = 1u << kMinCodeSize;
    std::vector<std::array<u16, 256>> tree(4096);
    BitWriter w;
    u32 code_size = kMinCodeSize + 1u;
    u32 max_code = kClear + 1u;
    i32 cur = -1;
    w.write(kClear, code_size);
    for (const u8 next : indices) {
        if (cur < 0) {
            cur = next;
        } else if (tree[static_cast<usize>(cur)][next] != 0) {
            cur = tree[static_cast<usize>(cur)][next];
        } else {
            w.write(static_cast<u32>(cur), code_size);
            tree[static_cast<usize>(cur)][next] = static_cast<u16>(++max_code);
            if (max_code >= (1u << code_size)) ++code_size;
            if (max_code == 4095u) {
                w.write(kClear, code_size);
                for (auto& node : tree) node.fill(0);
                code_size = kMinCodeSize + 1u;
                max_code = kClear + 1u;
            }
            cur = next;
        }
    }
    if (cur >= 0) w.write(static_cast<u32>(cur), code_size);
    w.write(kClear, code_size);
    w.write(kClear + 1u, kMinCodeSize + 1u);
    w.flush();
    return std::move(w.bytes);
}

Result<std::vector<u8>> encode_gif(std::span<const asset::ImageRgba8> frames, u16 delay_cs) {
    if (frames.empty()) return make_error(ErrorCode::InvalidArgument, "GIF needs at least one frame.");
    const u32 w = frames[0].width;
    const u32 h = frames[0].height;
    if (w == 0 || h == 0 || w > 65535 || h > 65535) return make_error(ErrorCode::InvalidArgument, "GIF frame size out of range.");
    std::vector<u8> out{'G', 'I', 'F', '8', '9', 'a'};
    put16(out, w);
    put16(out, h);
    out.insert(out.end(), {0xF7, 0x00, 0x00}); // 256-entry global colour table
    for (u32 i = 0; i < 256; ++i) {
        const u32 r = i / 36u, g = (i / 6u) % 6u, b = i % 6u;
        const bool used = i < 216u;
        out.push_back(used ? static_cast<u8>(r * 255u / 5u) : 0);
        out.push_back(used ? static_cast<u8>(g * 255u / 5u) : 0);
        out.push_back(used ? static_cast<u8>(b * 255u / 5u) : 0);
    }
    const std::array<u8, 19> loop{0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01, 0x00, 0x00, 0x00};
    out.insert(out.end(), loop.begin(), loop.end());
    for (const auto& f : frames) {
        if (f.width != w || f.height != h || f.pixels.size() != usize{w} * h * 4u) {
            return make_error(ErrorCode::InvalidArgument, "GIF frames must share one size.");
        }
        out.insert(out.end(), {0x21, 0xF9, 0x04, 0x04}); // graphic control: keep previous frame
        put16(out, delay_cs);
        out.insert(out.end(), {0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00});
        put16(out, w);
        put16(out, h);
        out.insert(out.end(), {0x00, 0x08}); // no local table, LZW minimum code size 8
        const std::vector<u8> data = gif_lzw_encode(quantize_rgb666(f));
        for (usize off = 0; off < data.size(); off += 255) {
            const usize n = (std::min)(usize{255}, data.size() - off);
            out.push_back(static_cast<u8>(n));
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(off),
                       data.begin() + static_cast<std::ptrdiff_t>(off + n));
        }
        out.push_back(0x00);
    }
    out.push_back(0x3B);
    return out;
}

Result<void> write_gif(const std::string& path, std::span<const asset::ImageRgba8> frames, u16 delay_cs) {
    auto bytes = encode_gif(frames, delay_cs);
    if (!bytes) return std::unexpected(bytes.error());
    std::ofstream f(std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size())),
                    std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot write GIF.", path);
    f.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    if (!f) return make_error(ErrorCode::IoError, "Failed writing GIF.", path);
    return {};
}

} // namespace yr::cli
