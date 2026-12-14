#include "yunreal/asset/image_io.hpp"
#include <cmath>
#include <array>
#include <charconv>
#include <cstring>
#include <tuple>
#include <algorithm>

#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <system_error>
#include <span>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>

namespace yr::asset {

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

void write_to_vector_callback(void* context, void* data, int size) {
    if (!context || !data || size <= 0) {
        return;
    }
    auto* out = static_cast<std::vector<u8>*>(context);
    const auto* bytes = static_cast<const u8*>(data);
    out->insert(out->end(), bytes, bytes + size);
}

[[nodiscard]] Result<void> write_binary_file(const std::filesystem::path& fs_path,
                                             std::string_view display_path,
                                             const std::vector<u8>& bytes) {
    if (fs_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(fs_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create parent directories for: " +
                                  std::string(display_path),
                              ec.message());
        }
    }

    std::ofstream file(fs_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open output image file: " + std::string(display_path));
    }

    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            return make_error(ErrorCode::IoError,
                              "Failed while writing image file: " + std::string(display_path));
        }
    }
    return {};
}

[[nodiscard]] Result<std::vector<u8>> read_image_file(const std::filesystem::path& fs_path,
                                                    const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(fs_path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "Image file not found: " + path);
    }

    std::ifstream file(fs_path, std::ios::in | std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open image file: " + path);
    }
    const auto file_size = file.tellg();
    if (!file || file_size <= 0 ||
        file_size > static_cast<std::streamoff>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::IoError, "Image file size is invalid or empty: " + path);
    }
    file.seekg(0, std::ios::beg);

    std::vector<u8> encoded(static_cast<size_t>(file_size));
    file.read(reinterpret_cast<char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    if (!file) {
        return make_error(ErrorCode::IoError, "Failed to read image file: " + path);
    }
    return encoded;
}

} // namespace

namespace {

/// Decodes stb-supported bytes; `label` names the source in error messages.
Result<ImageRgba8> decode_image_rgba8(std::span<const u8> encoded, const std::string& path) {
    if (encoded.empty() ||
        encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::IoError, "Image data size is invalid or empty: " + path);
    }
    int width = 0;
    int height = 0;
    int channels_in_file = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> data(
        stbi_load_from_memory(
            encoded.data(),
            static_cast<int>(encoded.size()),
            &width,
            &height,
            &channels_in_file,
            4),
        &stbi_image_free);
    if (!data) {
        const char* failure_reason = stbi_failure_reason();
        return make_error(ErrorCode::IoError,
                          "Failed to decode image: " + path,
                          failure_reason ? failure_reason : "Unknown stb_image error");
    }

    if (width <= 0 || height <= 0) {
        return make_error(ErrorCode::ParseError, "Image has invalid dimensions: " + path);
    }

    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    if (w > std::numeric_limits<size_t>::max() / 4 || (w * 4) > std::numeric_limits<size_t>::max() / h) {
        return make_error(ErrorCode::ParseError, "Image dimensions overflow pixel buffer size: " + path);
    }

    const size_t total_bytes = w * h * 4;
    ImageRgba8 image{
        .width = static_cast<u32>(width),
        .height = static_cast<u32>(height),
        .pixels = std::vector<u8>(data.get(), data.get() + total_bytes),
    };
    return image;
}

} // namespace

Result<ImageRgba8> load_image_rgba8_from_memory(std::span<const u8> encoded_bytes) {
    return decode_image_rgba8(encoded_bytes, "<memory>");
}

Result<ImageRgba8> load_image_rgba8(const std::string& path) {
    auto encoded_res = read_image_file(path_from_utf8(path), path);
    if (!encoded_res) {
        return std::unexpected(encoded_res.error());
    }
    return decode_image_rgba8(*encoded_res, path);
}

Result<HdrImage> load_hdr_rgba32f(const std::filesystem::path& fs_path) {
    const std::u8string u8_path = fs_path.u8string();
    const std::string path(reinterpret_cast<const char*>(u8_path.data()), u8_path.size());
    auto encoded_res = read_image_file(fs_path, path);
    if (!encoded_res) {
        return std::unexpected(encoded_res.error());
    }
    const std::vector<u8>& encoded = *encoded_res;

    int width = 0;
    int height = 0;
    int channels_in_file = 0;
    std::unique_ptr<f32, decltype(&stbi_image_free)> data(
        stbi_loadf_from_memory(encoded.data(), static_cast<int>(encoded.size()), &width, &height,
                               &channels_in_file, 4),
        &stbi_image_free);
    if (!data) {
        const char* failure_reason = stbi_failure_reason();
        return make_error(ErrorCode::IoError, "Failed to decode HDR image: " + path,
                          failure_reason ? failure_reason : "Unknown stb_image error");
    }
    constexpr int kMaxHdrDim = 16384;
    if (width <= 0 || height <= 0 || width > kMaxHdrDim || height > kMaxHdrDim) {
        return make_error(ErrorCode::ParseError, "HDR image has invalid dimensions: " + path);
    }

    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    return HdrImage{
        .width = static_cast<u32>(width),
        .height = static_cast<u32>(height),
        .pixels = std::vector<f32>(data.get(), data.get() + count),
    };
}

Result<std::vector<u8>> encode_png_rgba8(const ImageRgba8& image) {
    if (image.width == 0 || image.height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty image (width/height is 0)");
    }
    if (image.width > static_cast<u32>(std::numeric_limits<int>::max() / 4) ||
        image.height > static_cast<u32>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions exceed PNG encoder limits.");
    }

    const size_t row_bytes = static_cast<size_t>(image.width) * 4;
    if (row_bytes > std::numeric_limits<size_t>::max() / image.height) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions overflow pixel buffer size.");
    }
    const size_t expected_size = row_bytes * static_cast<size_t>(image.height);
    if (image.pixels.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Pixel buffer size (" + std::to_string(image.pixels.size()) +
                              ") does not match width * height * 4 (" +
                              std::to_string(expected_size) + ")");
    }

    std::vector<u8> encoded_png;
    const int stride_in_bytes = static_cast<int>(row_bytes);
    const int ok = stbi_write_png_to_func(
        write_to_vector_callback,
        &encoded_png,
        static_cast<int>(image.width),
        static_cast<int>(image.height),
        4,
        image.pixels.data(),
        stride_in_bytes);
    if (!ok || encoded_png.empty()) {
        return make_error(ErrorCode::IoError, "stbi_write_png_to_func failed.");
    }
    return encoded_png;
}

Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image) {
    auto encoded_png = encode_png_rgba8(image);
    if (!encoded_png) {
        return make_error(encoded_png.error().code, encoded_png.error().message + " (" + path + ")");
    }
    return write_binary_file(path_from_utf8(path), path, *encoded_png);
}

Result<void> write_hdr_rgba32f(const std::string& path,
                               u32 width,
                               u32 height,
                               const std::vector<f32>& rgba_floats) {
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Cannot write empty HDR image (width/height is 0)");
    }
    if (width > static_cast<u32>(std::numeric_limits<int>::max() / 4) ||
        height > static_cast<u32>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions exceed HDR encoder limits.");
    }

    const size_t row_floats = static_cast<size_t>(width) * 4;
    if (row_floats > std::numeric_limits<size_t>::max() / height) {
        return make_error(ErrorCode::InvalidArgument, "HDR image dimensions overflow float buffer size.");
    }
    const size_t expected_size = row_floats * static_cast<size_t>(height);
    if (rgba_floats.size() != expected_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "Float buffer size (" + std::to_string(rgba_floats.size()) +
                              ") does not match width * height * 4 (" +
                              std::to_string(expected_size) + ")");
    }

    std::vector<u8> encoded_hdr;
    const int ok = stbi_write_hdr_to_func(
        write_to_vector_callback,
        &encoded_hdr,
        static_cast<int>(width),
        static_cast<int>(height),
        4,
        rgba_floats.data());
    if (!ok || encoded_hdr.empty()) {
        return make_error(ErrorCode::IoError, "stbi_write_hdr_to_func failed for: " + path);
    }

    return write_binary_file(path_from_utf8(path), path, encoded_hdr);
}

namespace {

/// Castano 2010 coverage-preserving alpha: for cutout masks (foliage, fences) a plain box filter
/// drags alpha toward the 0.5 cutoff and distant leaves thin out. Each level's alpha is rescaled so
/// the share of texels passing the cutoff matches level 0, scaling up only. Gradient (blend) alpha
/// is untouched, and so are levels no rescale can bring near the base coverage and levels that pass
/// too much (their box alpha stays the covered share the foliage TAA test reads past mip 0).
void preserve_alpha_coverage(std::vector<ImageRgba8>& chain) {
    // ponytail: fixed 0.5 cutoff (glTF default); the real material cutoff is unknown at decode time.
    constexpr f32 kCutoff = 127.5f;
    const ImageRgba8& base = chain.front();
    const std::size_t base_count = base.pixels.size() / 4u;
    std::size_t binary = 0;
    std::size_t passing = 0;
    for (std::size_t i = 0; i < base_count; ++i) {
        const u8 a = base.pixels[i * 4u + 3u];
        binary += (a <= 16u || a >= 239u) ? 1u : 0u;
        passing += (static_cast<f32>(a) >= kCutoff) ? 1u : 0u;
    }
    if (passing == 0 || passing == base_count || binary * 10u < base_count * 9u) {
        return; // opaque, fully cut, or a soft gradient: nothing to preserve
    }
    const f32 target = static_cast<f32>(passing) / static_cast<f32>(base_count);
    auto coverage = [](const ImageRgba8& img, f32 scale) {
        const std::size_t count = img.pixels.size() / 4u;
        std::size_t n = 0;
        for (std::size_t i = 0; i < count; ++i) {
            n += (static_cast<f32>(img.pixels[i * 4u + 3u]) * scale >= kCutoff) ? 1u : 0u;
        }
        return static_cast<f32>(n) / static_cast<f32>(count);
    };
    for (std::size_t level = 1; level < chain.size(); ++level) {
        ImageRgba8& img = chain[level];
        f32 lo = 0.0f;
        f32 hi = 256.0f; // any non-zero alpha passes at this scale
        for (int iter = 0; iter < 20; ++iter) {
            const f32 mid = 0.5f * (lo + hi);
            (coverage(img, mid) < target ? lo : hi) = mid;
        }
        // Pick whichever bracket lands closer to the base coverage.
        const f32 err_lo = std::abs(coverage(img, lo) - target);
        const f32 err_hi = std::abs(coverage(img, hi) - target);
        const f32 scale = err_lo < err_hi ? lo : hi;
        // Nearly uniform level (far mip of thin foliage: every texel ~ the covered share): any
        // threshold passes none or all of it. Keep the box-filtered alpha, which is that share
        // (foliage tests it against a noise past mip 0, see foliage_coverage_value).
        if (std::min(err_lo, err_hi) > 0.5f * target) continue;
        // Never scale down (ECR-G13): a level passes too much only when box filtering closed gaps
        // inside dense cutouts (palm leaflets, 80 % opaque -> ~0.8 everywhere in the frond). A
        // fixed cutoff then shows the frond solid, which is fine; scaling it to ~0.5 instead made
        // the foliage noise test past mip 0 drop half the leaf (stippled glass).
        if (scale < 1.0f) continue;
        for (std::size_t i = 3; i < img.pixels.size(); i += 4u) {
            img.pixels[i] = static_cast<u8>(
                std::min(255.0f, std::round(static_cast<f32>(img.pixels[i]) * scale)));
        }
    }
}

} // namespace

std::vector<ImageRgba8> generate_mip_chain(const ImageRgba8& base, bool srgb) {
    std::vector<ImageRgba8> chain;
    if (base.width == 0 || base.height == 0 ||
        base.pixels.size() < static_cast<std::size_t>(base.width) * base.height * 4u) {
        return chain;
    }
    // sRGB <-> linear via a 256-entry decode table and an exact-enough encode.
    std::array<f32, 256> to_linear{};
    for (u32 i = 0; i < 256; ++i) {
        const f32 c = static_cast<f32>(i) / 255.0f;
        to_linear[i] = srgb ? (c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f)) : c;
    }
    auto encode = [srgb](f32 v) -> u8 {
        v = std::clamp(v, 0.0f, 1.0f);
        if (srgb) {
            v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        }
        return static_cast<u8>(v * 255.0f + 0.5f);
    };

    chain.push_back(base);
    while (chain.back().width > 1 || chain.back().height > 1) {
        const ImageRgba8& src = chain.back();
        ImageRgba8 dst;
        dst.width = std::max(1u, src.width / 2u);
        dst.height = std::max(1u, src.height / 2u);
        dst.pixels.resize(static_cast<std::size_t>(dst.width) * dst.height * 4u);
        for (u32 y = 0; y < dst.height; ++y) {
            const u32 y0 = std::min(y * 2u, src.height - 1u);
            const u32 y1 = std::min(y * 2u + 1u, src.height - 1u);
            for (u32 x = 0; x < dst.width; ++x) {
                const u32 x0 = std::min(x * 2u, src.width - 1u);
                const u32 x1 = std::min(x * 2u + 1u, src.width - 1u);
                const std::array<std::size_t, 4> taps = {
                    (static_cast<std::size_t>(y0) * src.width + x0) * 4u,
                    (static_cast<std::size_t>(y0) * src.width + x1) * 4u,
                    (static_cast<std::size_t>(y1) * src.width + x0) * 4u,
                    (static_cast<std::size_t>(y1) * src.width + x1) * 4u,
                };
                u8* out = &dst.pixels[(static_cast<std::size_t>(y) * dst.width + x) * 4u];
                for (u32 c = 0; c < 3; ++c) {
                    f32 sum = 0.0f;
                    for (const auto t : taps) sum += to_linear[src.pixels[t + c]];
                    out[c] = encode(sum * 0.25f);
                }
                u32 alpha = 0; // alpha is linear in both cases
                for (const auto t : taps) alpha += src.pixels[t + 3];
                out[3] = static_cast<u8>((alpha + 2u) / 4u);
            }
        }
        chain.push_back(std::move(dst));
    }
    preserve_alpha_coverage(chain);
    return chain;
}

ImageRgba8 pack_mip_strip(std::span<const ImageRgba8> chain) {
    if (chain.empty()) return {};
    const ImageRgba8& base = chain.front();
    ImageRgba8 out{.width = base.width, .height = base.height + (chain.size() > 1 ? chain[1].height : 0u)};
    out.pixels.assign(static_cast<std::size_t>(out.width) * out.height * 4u, 0);
    u32 x = 0;
    for (std::size_t l = 0; l < chain.size(); ++l) {
        const ImageRgba8& img = chain[l];
        const u32 ox = l == 0 ? 0u : x;
        const u32 oy = l == 0 ? 0u : base.height;
        if (ox + img.width > out.width || oy + img.height > out.height) return {};
        for (u32 y = 0; y < img.height; ++y) {
            std::memcpy(&out.pixels[(static_cast<std::size_t>(oy + y) * out.width + ox) * 4u],
                        &img.pixels[static_cast<std::size_t>(y) * img.width * 4u], img.width * 4u);
        }
        if (l > 0) x += img.width;
    }
    return out;
}

std::vector<ImageRgba8> unpack_mip_strip(const ImageRgba8& packed, u32 levels) {
    std::vector<ImageRgba8> chain;
    if (levels == 0 || levels > 16 || packed.width == 0 ||
        packed.pixels.size() < static_cast<std::size_t>(packed.width) * packed.height * 4u) {
        return chain;
    }
    const u32 w0 = packed.width;
    const u32 h0 = levels > 1 ? packed.height * 2u / 3u : packed.height;
    if ((w0 % (1u << (levels - 1))) != 0 || (h0 % (1u << (levels - 1))) != 0 ||
        h0 + (levels > 1 ? h0 / 2u : 0u) != packed.height) {
        return chain;
    }
    u32 x = 0;
    for (u32 l = 0; l < levels; ++l) {
        ImageRgba8 img{.width = w0 >> l, .height = h0 >> l};
        const u32 ox = l == 0 ? 0u : x;
        const u32 oy = l == 0 ? 0u : h0;
        if (ox + img.width > packed.width) return {};
        img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u);
        for (u32 y = 0; y < img.height; ++y) {
            std::memcpy(&img.pixels[static_cast<std::size_t>(y) * img.width * 4u],
                        &packed.pixels[(static_cast<std::size_t>(oy + y) * packed.width + ox) * 4u], img.width * 4u);
        }
        if (l > 0) x += img.width;
        chain.push_back(std::move(img));
    }
    return chain;
}

u32 mip_strip_levels(std::string_view filename) noexcept {
    constexpr std::string_view tag = ".mips", ext = ".png";
    if (!filename.ends_with(ext)) return 0;
    filename.remove_suffix(ext.size());
    const auto at = filename.rfind(tag);
    if (at == std::string_view::npos) return 0;
    const std::string_view digits = filename.substr(at + tag.size());
    u32 n = 0;
    const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), n);
    return r.ec == std::errc{} && r.ptr == digits.data() + digits.size() && !digits.empty() ? n : 0u;
}

ImageRgba8 resize_rgba8(const ImageRgba8& src, u32 width, u32 height) {
    ImageRgba8 dst{.width = width, .height = height};
    if (src.width == 0 || src.height == 0 || width == 0 || height == 0) return dst;
    dst.pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    const auto axis = [](u32 i, u32 dst_n, u32 src_n) {
        const f32 p = std::clamp((static_cast<f32>(i) + 0.5f) * static_cast<f32>(src_n) / static_cast<f32>(dst_n) - 0.5f,
                                 0.0f, static_cast<f32>(src_n - 1u));
        const u32 i0 = static_cast<u32>(p);
        return std::tuple{i0, std::min(i0 + 1u, src_n - 1u), p - static_cast<f32>(i0)};
    };
    for (u32 y = 0; y < height; ++y) {
        const auto [y0, y1, fy] = axis(y, height, src.height);
        for (u32 x = 0; x < width; ++x) {
            const auto [x0, x1, fx] = axis(x, width, src.width);
            const auto at = [&](u32 xx, u32 yy, u32 c) {
                return static_cast<f32>(src.pixels[(static_cast<std::size_t>(yy) * src.width + xx) * 4u + c]);
            };
            for (u32 c = 0; c < 4; ++c) {
                const f32 top = at(x0, y0, c) + (at(x1, y0, c) - at(x0, y0, c)) * fx;
                const f32 bottom = at(x0, y1, c) + (at(x1, y1, c) - at(x0, y1, c)) * fx;
                dst.pixels[(static_cast<std::size_t>(y) * width + x) * 4u + c] =
                    static_cast<u8>(top + (bottom - top) * fy + 0.5f);
            }
        }
    }
    return dst;
}

std::vector<u8> encode_bc(const ImageRgba8& image, bool alpha) {
    const u32 bw = (image.width + 3u) / 4u;
    const u32 bh = (image.height + 3u) / 4u;
    const std::size_t block_bytes = alpha ? 16u : 8u;
    std::vector<u8> out(static_cast<std::size_t>(bw) * bh * block_bytes);
    if (image.pixels.size() < static_cast<std::size_t>(image.width) * image.height * 4u) return {};
    std::array<u8, 64> block{};
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            for (u32 j = 0; j < 4; ++j) {
                const u32 y = std::min(by * 4u + j, image.height - 1u);
                for (u32 i = 0; i < 4; ++i) {
                    const u32 x = std::min(bx * 4u + i, image.width - 1u);
                    std::memcpy(&block[(j * 4u + i) * 4u], &image.pixels[(static_cast<std::size_t>(y) * image.width + x) * 4u], 4u);
                }
            }
            stb_compress_dxt_block(&out[(static_cast<std::size_t>(by) * bw + bx) * block_bytes], block.data(),
                                   alpha ? 1 : 0, STB_DXT_NORMAL);
        }
    }
    return out;
}

} // namespace yr::asset
