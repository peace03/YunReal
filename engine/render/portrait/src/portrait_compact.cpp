// Compact skin maps of one person: what the generators drew in 156 MiB, kept in about 32 (skin_maps.slang reads them).
#include "portrait_bake.hpp"

#include "yunreal/asset/dds.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <thread>

namespace yr::render::portrait {
namespace {

using asset::BcFormat;
using asset::ImageRgba8;
using rhi::Format;

constexpr u32 kLayers = 8;
constexpr u32 kCoarseSize = kSkinMapSize / 4; ///< mip 2 of the height map
constexpr u32 kFineMips = 3;                  ///< the third is zero, so coarser lookups see only the coarse map

/// f(row) for rows [0, rows) on every core, in steps of `step`.
template <typename F>
void parallel_rows(u32 rows, u32 step, F&& f) {
    const u32 workers = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::vector<std::jthread> threads;
    for (u32 w = 0; w < workers; ++w) {
        threads.emplace_back([&, w] {
            for (u32 row = w * step; row < rows; row += workers * step) f(row);
        });
    }
}

/// Block rows are independent, so the picture is encoded in strips.
std::vector<u8> encode(const ImageRgba8& image, BcFormat format) {
    constexpr u32 kStrip = 16;
    const usize row_bytes = usize{(image.width + 3) / 4} * 16;
    std::vector<u8> out(row_bytes * ((image.height + 3) / 4));
    parallel_rows(image.height, kStrip, [&](u32 y) {
        const u32 rows = std::min(kStrip, image.height - y);
        const auto first = image.pixels.begin() + static_cast<std::ptrdiff_t>(usize{y} * image.width * 4);
        const ImageRgba8 strip{.width = image.width, .height = rows,
                               .pixels = {first, first + static_cast<std::ptrdiff_t>(usize{rows} * image.width * 4)}};
        const auto blocks = asset::compress_bc(strip, format, false, false);
        std::ranges::copy(blocks.mips.front(), out.begin() + static_cast<std::ptrdiff_t>(row_bytes * (y / 4)));
    });
    return out;
}

u16 float_to_half(u32 bits) { // the texels were half floats already
    return static_cast<u16>(glm::packHalf1x16(std::bit_cast<f32>(bits)));
}

class Compactor {
public:
    Compactor(PortraitGpu& gpu, const SkinMaps& maps)
        : gpu_(gpu), maps_(maps), scratch_(gpu),
          texels_(scratch_.keep(gpu.buffer("bake_texels", u64{kSkinMapSize} * kSkinMapSize * 4, BufferUse::Storage))),
          readback_(scratch_.keep(gpu.buffer("bake_readback", u64{kSkinMapSize} * kSkinMapSize * 4, BufferUse::Readback))) {}

    CompactSkinMaps run() {
        height();
        colours();
        gpu_.release(maps_.height);
        gpu_.release(maps_.colour);
        return out_;
    }

private:
    /// One word per texel: a float or four bytes.
    std::vector<u32> texels(rhi::TextureHandle texture, u32 mip, u32 layer, bool height) {
        const u32 size = std::max(1u, kSkinMapSize >> mip);
        std::vector<u32> out(usize{size} * size);
        gpu_.run([&](rhi::IRhiCommandList& cmd) {
            gpu_.dispatch(cmd, {"map_transfer", height ? "read_float" : "read_unorm8"}, {{"input_tex", {texture, mip, layer}}, {"texels", texels_}},
                          groups(size, 8), groups(size, 8));
            cmd.copy_buffer(texels_, readback_, out.size() * 4);
        });
        gpu_.read(readback_, {reinterpret_cast<u8*>(out.data()), out.size() * 4});
        return out;
    }
    void upload(rhi::TextureHandle target, std::span<const u8> data, u32 mip, u32 layer) {
        if (gpu_.ok()) gpu_.check(gpu_.device().upload_texture_slice(target, data, mip, layer));
    }
    std::vector<f32> heights(u32 mip, u32 layer) {
        const auto words = texels(maps_.height, mip, layer, true);
        std::vector<f32> out(words.size());
        std::ranges::transform(words, out.begin(), [](u32 w) { return std::bit_cast<f32>(w); });
        return out;
    }

    void height() {
        out_.height_coarse = gpu_.texture({.width = kCoarseSize, .height = kCoarseSize, .mip_levels = kSkinMapMips - 2, .format = Format::R16_FLOAT,
                                           .debug_name = "portrait_height_coarse", .array_size = kLayers});
        out_.height_fine = gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize, .mip_levels = kFineMips, .format = Format::BC5_UNORM,
                                         .debug_name = "portrait_height_fine", .array_size = kLayers / 2});
        std::array<f32, kLayers> scale{};
        for (u32 pair = 0; pair < kLayers / 2 && gpu_.ok(); ++pair) {
            std::array<ImageRgba8, kFineMips> fine;
            for (u32 m = 0; m < kFineMips; ++m) {
                const u32 size = kSkinMapSize >> m;
                fine[m] = {.width = size, .height = size, .pixels = std::vector<u8>(usize{size} * size * 4, u8{128})};
            }
            for (u32 channel = 0; channel < 2; ++channel) scale[pair * 2 + channel] = rest(pair * 2 + channel, channel, fine);
            for (u32 m = 0; m < kFineMips; ++m) upload(out_.height_fine, encode(fine[m], BcFormat::BC5Unorm), m, pair);
        }
        out_.height_scale = gpu_.buffer("height_scale", 32, BufferUse::Uniform, {reinterpret_cast<const u8*>(scale.data()), sizeof(scale)});
    }

    /// Uploads the coarse mips of `layer` and writes what they miss into one channel of `fine`; returns the largest miss.
    f32 rest(u32 layer, u32 channel, std::array<ImageRgba8, kFineMips>& fine) {
        for (u32 m = 2; m < kSkinMapMips; ++m) {
            const auto words = texels(maps_.height, m, layer, true);
            std::vector<u16> halves(words.size());
            std::ranges::transform(words, halves.begin(), float_to_half);
            upload(out_.height_coarse, {reinterpret_cast<const u8*>(halves.data()), halves.size() * 2}, m - 2, layer);
        }
        const auto coarse = heights(2, layer);
        std::array<std::vector<f32>, 2> miss;
        std::array<f32, kSkinMapSize> worst{};
        for (u32 m = 0; m < 2; ++m) {
            miss[m] = heights(m, layer);
            const u32 size = kSkinMapSize >> m;
            const f32 step = static_cast<f32>(kCoarseSize) / static_cast<f32>(size);
            parallel_rows(size, 8, [&](u32 first) {
                for (u32 y = first; y < std::min(size, first + 8); ++y) {
                    const f32 v = std::clamp((static_cast<f32>(y) + 0.5f) * step - 0.5f, 0.0f, static_cast<f32>(kCoarseSize - 1));
                    const u32 y0 = static_cast<u32>(v), y1 = std::min(y0 + 1, kCoarseSize - 1);
                    const f32 fy = v - static_cast<f32>(y0);
                    for (u32 x = 0; x < size; ++x) {
                        const f32 u = std::clamp((static_cast<f32>(x) + 0.5f) * step - 0.5f, 0.0f, static_cast<f32>(kCoarseSize - 1));
                        const u32 x0 = static_cast<u32>(u), x1 = std::min(x0 + 1, kCoarseSize - 1);
                        const f32 fx = u - static_cast<f32>(x0);
                        const auto at = [&](u32 i, u32 j) { return coarse[usize{j} * kCoarseSize + i]; };
                        f32& value = miss[m][usize{y} * size + x];
                        value -= (at(x0, y0) * (1.0f - fx) + at(x1, y0) * fx) * (1.0f - fy) + (at(x0, y1) * (1.0f - fx) + at(x1, y1) * fx) * fy;
                        worst[y] = std::max(worst[y], std::abs(value));
                    }
                }
            });
        }
        const f32 scale = std::max(1e-6f, std::ranges::max(worst));
        for (u32 m = 0; m < 2; ++m) {
            for (usize i = 0; i < miss[m].size(); ++i) {
                fine[m].pixels[i * 4 + channel] = static_cast<u8>(128 + std::lround(miss[m][i] / scale * 127.0f));
            }
        }
        return scale;
    }

    /// Part of a byte layer.
    ImageRgba8 bytes(u32 mip, u32 layer, u32 x, u32 y, u32 width, u32 height) {
        const auto words = texels(maps_.colour, mip, layer, false);
        const u32 size = std::max(1u, kSkinMapSize >> mip);
        ImageRgba8 out{.width = width, .height = height, .pixels = std::vector<u8>(usize{width} * height * 4)};
        for (u32 row = 0; row < height; ++row) std::memcpy(&out.pixels[usize{row} * width * 4], &words[usize{y + row} * size + x], usize{width} * 4);
        return out;
    }

    void colours() {
        out_.colour = gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize, .mip_levels = kSkinMapMips, .format = Format::BC7_UNORM,
                                    .debug_name = "portrait_colour_bc7", .array_size = 1});
        for (u32 m = 0; m < kSkinMapMips; ++m) {
            const u32 size = kSkinMapSize >> m;
            upload(out_.colour, encode(bytes(m, 0, 0, 0, size, size), BcFormat::BC7Unorm), m, 0);
        }
        // Lower right quarter of layer 1; the last level of the full map has no quarters.
        out_.moment = gpu_.texture({.width = kSkinMapSize / 2, .height = kSkinMapSize / 2, .mip_levels = kSkinMapMips - 1, .format = Format::BC7_UNORM,
                                    .debug_name = "portrait_moment_bc7"});
        for (u32 m = 0; m + 1 < kSkinMapMips; ++m) {
            const u32 size = kSkinMapSize >> (m + 1);
            upload(out_.moment, encode(bytes(m, 1, size, size, size, size), BcFormat::BC7Unorm), m, 0);
        }
        out_.parameters = gpu_.texture({.width = kSkinMapSize, .height = kSkinMapSize / 2, .format = Format::BC7_UNORM,
                                        .debug_name = "portrait_parameters_bc7"});
        upload(out_.parameters, encode(bytes(0, 1, 0, 0, kSkinMapSize, kSkinMapSize / 2), BcFormat::BC7Unorm), 0, 0);
        // Two blocks whose texels are numbers of their own, side by side.
        ImageRgba8 p{.width = 592, .height = 488, .pixels = std::vector<u8>(usize{592} * 488 * 4)};
        const auto place = [&](const ImageRgba8& block, u32 x) {
            for (u32 row = 0; row < block.height; ++row) {
                std::memcpy(&p.pixels[(usize{row} * p.width + x) * 4], &block.pixels[usize{row} * block.width * 4], usize{block.width} * 4);
            }
        };
        place(bytes(0, 2, 1040, 1040, 488, 488), 0); // portrait offsets of the face, skin_face_offset
        place(bytes(0, 1, 576, 1152, 96, 96), 496);  // normal offsets, corner_split.slang
        out_.blocks = gpu_.texture({.width = p.width, .height = p.height, .format = Format::RGBA8_UNORM, .debug_name = "portrait_skin_blocks"});
        upload(out_.blocks, p.pixels, 0, 0);
    }

    PortraitGpu& gpu_;
    SkinMaps maps_;
    BakeScratch scratch_;
    rhi::BufferHandle texels_, readback_;
    CompactSkinMaps out_;
};

} // namespace

CompactSkinMaps compact_skin_maps(PortraitGpu& gpu, const SkinMaps& maps) { return Compactor(gpu, maps).run(); }

rhi::TextureHandle compressed_entry(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name, Format format) {
    const PackageArray a = read_entry(gpu, package, name);
    if (!gpu.ok()) return {};
    const u32 height = a.shape[1], width = a.shape[2];
    const usize texels = usize{width} * height;
    const bool paired = format == Format::BC5_UNORM;
    const u32 slices = paired ? 1u : a.shape[0];
    const auto t = gpu.texture({.width = width, .height = height, .format = format, .debug_name = "portrait_" + std::string(name), .array_size = slices});
    for (u32 s = 0; s < slices; ++s) {
        ImageRgba8 image{.width = width, .height = height, .pixels = std::vector<u8>(texels * 4)};
        if (paired) {
            for (usize i = 0; i < texels * 2; ++i) image.pixels[i % texels * 4 + i / texels] = a.bytes[i];
        } else {
            std::memcpy(image.pixels.data(), a.bytes.data() + s * texels * 4, texels * 4);
        }
        const auto blocks = encode(image, paired ? BcFormat::BC5Unorm : format == Format::BC7_SRGB ? BcFormat::BC7Srgb : BcFormat::BC7Unorm);
        gpu.upload(t, blocks, s);
    }
    return t;
}

} // namespace yr::render::portrait
