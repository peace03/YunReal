// Offline BC5 / BC7 (mode 6) block encoders for compress_bc.
#include "yunreal/asset/dds.hpp"

#include <stb_dxt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace yr::asset {

namespace {

using Texels = std::array<std::array<i32, 4>, 16>;

[[nodiscard]] Texels block_texels(const ImageRgba8& image, u32 bx, u32 by) noexcept {
    Texels texels{};
    for (u32 j = 0; j < 4; ++j) {
        const u32 y = std::min(by * 4u + j, image.height - 1u);
        for (u32 i = 0; i < 4; ++i) {
            const u32 x = std::min(bx * 4u + i, image.width - 1u);
            for (u32 c = 0; c < 4; ++c) {
                texels[j * 4u + i][c] = image.pixels[(static_cast<usize>(y) * image.width + x) * 4u + c];
            }
        }
    }
    return texels;
}

/// Mode 6: 7-bit RGBA endpoints with one shared p-bit each, 4-bit indices.
void encode_bc7_block(const Texels& texels, u8* out) noexcept {
    // Principal axis of the 16 colors (a few power iterations on the covariance).
    std::array<f32, 4> mean{};
    for (const auto& t : texels) {
        for (u32 c = 0; c < 4; ++c) mean[c] += static_cast<f32>(t[c]) / 16.0f;
    }
    std::array<std::array<f32, 4>, 4> cov{};
    for (const auto& t : texels) {
        for (u32 a = 0; a < 4; ++a) {
            for (u32 b = 0; b < 4; ++b) {
                cov[a][b] += (static_cast<f32>(t[a]) - mean[a]) * (static_cast<f32>(t[b]) - mean[b]);
            }
        }
    }
    // Start from the widest channel's covariance row: a fixed start vector can be orthogonal to the
    // axis (one channel rising while another falls).
    u32 widest = 0;
    for (u32 c = 1; c < 4; ++c) {
        if (cov[c][c] > cov[widest][widest]) widest = c;
    }
    std::array<f32, 4> axis = cov[widest];
    if (cov[widest][widest] < 1e-6f) axis = {1.0f, 1.0f, 1.0f, 1.0f}; // solid block
    for (u32 iteration = 0; iteration < 8; ++iteration) {
        std::array<f32, 4> next{};
        for (u32 a = 0; a < 4; ++a) {
            for (u32 b = 0; b < 4; ++b) next[a] += cov[a][b] * axis[b];
        }
        f32 length = 0.0f;
        for (const f32 v : next) length += v * v;
        if (length < 1e-6f) break;
        length = std::sqrt(length);
        for (u32 a = 0; a < 4; ++a) axis[a] = next[a] / length;
    }
    f32 axis_len2 = 0.0f;
    for (const f32 v : axis) axis_len2 += v * v;
    f32 lo = std::numeric_limits<f32>::max();
    f32 hi = std::numeric_limits<f32>::lowest();
    for (const auto& t : texels) {
        f32 d = 0.0f;
        for (u32 c = 0; c < 4; ++c) d += (static_cast<f32>(t[c]) - mean[c]) * axis[c];
        d /= axis_len2;
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }

    constexpr std::array<i32, 16> kWeights{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    struct Candidate {
        std::array<std::array<i32, 4>, 2> endpoint{}; ///< 7-bit
        std::array<i32, 2> pbit{};
        std::array<u8, 16> index{};
        i64 error = std::numeric_limits<i64>::max();
    } best;
    for (i32 p = 0; p < 4; ++p) {
        Candidate cand;
        cand.pbit = {p & 1, p >> 1};
        std::array<std::array<i32, 4>, 2> full{};
        for (u32 e = 0; e < 2; ++e) {
            const f32 t = e == 0 ? lo : hi;
            for (u32 c = 0; c < 4; ++c) {
                const f32 value = std::clamp(mean[c] + axis[c] * t, 0.0f, 255.0f);
                cand.endpoint[e][c] = std::clamp(
                    static_cast<i32>(std::lround((value - static_cast<f32>(cand.pbit[e])) / 2.0f)), 0, 127);
                full[e][c] = (cand.endpoint[e][c] << 1) | cand.pbit[e];
            }
        }
        cand.error = 0;
        for (u32 i = 0; i < 16; ++i) {
            i64 texel_error = std::numeric_limits<i64>::max();
            for (u32 w = 0; w < 16; ++w) {
                i64 error = 0;
                for (u32 c = 0; c < 4; ++c) {
                    const i32 v = ((64 - kWeights[w]) * full[0][c] + kWeights[w] * full[1][c] + 32) >> 6;
                    const i64 d = v - texels[i][c];
                    error += d * d;
                }
                if (error < texel_error) {
                    texel_error = error;
                    cand.index[i] = static_cast<u8>(w);
                }
            }
            cand.error += texel_error;
        }
        if (cand.error < best.error) best = cand;
    }
    // The first index is stored with 3 bits: swap the endpoints when its top bit is set.
    if (best.index[0] >= 8u) {
        std::swap(best.endpoint[0], best.endpoint[1]);
        std::swap(best.pbit[0], best.pbit[1]);
        for (u8& index : best.index) index = static_cast<u8>(15u - index);
    }
    std::fill_n(out, 16, u8{0});
    u32 bit = 0;
    const auto put = [&](u32 value, u32 count) {
        for (u32 i = 0; i < count; ++i, ++bit) {
            out[bit / 8u] = static_cast<u8>(out[bit / 8u] | (((value >> i) & 1u) << (bit % 8u)));
        }
    };
    put(1u << 6u, 7); // mode 6
    for (u32 c = 0; c < 4; ++c) {
        put(static_cast<u32>(best.endpoint[0][c]), 7);
        put(static_cast<u32>(best.endpoint[1][c]), 7);
    }
    put(static_cast<u32>(best.pbit[0]), 1);
    put(static_cast<u32>(best.pbit[1]), 1);
    for (u32 i = 0; i < 16; ++i) put(best.index[i], i == 0 ? 3u : 4u);
}

void renormalize(ImageRgba8& image) noexcept {
    for (usize i = 0; i + 3 < image.pixels.size(); i += 4) {
        std::array<f32, 3> n{};
        for (usize c = 0; c < 3; ++c) n[c] = static_cast<f32>(image.pixels[i + c]) / 255.0f * 2.0f - 1.0f;
        const f32 length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (length < 1e-5f) continue;
        for (usize c = 0; c < 3; ++c) {
            image.pixels[i + c] = static_cast<u8>(std::clamp((n[c] / length * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    }
}

} // namespace

BcImage compress_bc(const ImageRgba8& base, BcFormat format, bool mips, bool unit_normals) {
    BcImage out{.format = format, .width = base.width, .height = base.height, .mips = {}};
    if (base.width == 0 || base.height == 0 ||
        base.pixels.size() < static_cast<usize>(base.width) * base.height * 4u) {
        return out;
    }
    auto chain = mips ? generate_mip_chain(base, format == BcFormat::BC7Srgb) : std::vector<ImageRgba8>{base};
    for (ImageRgba8& level : chain) {
        if (format == BcFormat::BC5Unorm && unit_normals) renormalize(level);
        const u32 bw = (level.width + 3u) / 4u;
        const u32 bh = (level.height + 3u) / 4u;
        std::vector<u8> blocks(static_cast<usize>(bw) * bh * 16u);
        for (u32 by = 0; by < bh; ++by) {
            for (u32 bx = 0; bx < bw; ++bx) {
                u8* dst = blocks.data() + (static_cast<usize>(by) * bw + bx) * 16u;
                const Texels texels = block_texels(level, bx, by);
                if (format == BcFormat::BC5Unorm) {
                    std::array<u8, 32> rg{};
                    for (u32 i = 0; i < 16; ++i) {
                        rg[i * 2u] = static_cast<u8>(texels[i][0]);
                        rg[i * 2u + 1u] = static_cast<u8>(texels[i][1]);
                    }
                    stb_compress_bc5_block(dst, rg.data());
                } else {
                    encode_bc7_block(texels, dst);
                }
            }
        }
        out.mips.push_back(std::move(blocks));
    }
    return out;
}

} // namespace yr::asset
