// Cutout texture fixes of generate_mip_chain (image_io.cpp): RGB edge dilation and the
// coverage-preserving alpha rescale.
#include "image_cutout_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace yr::asset::image_detail {

bool is_cutout_alpha(const ImageRgba8& image) noexcept {
    const std::size_t count = image.pixels.size() / 4u;
    std::size_t binary = 0;
    std::size_t passing = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const u8 a = image.pixels[i * 4u + 3u];
        binary += (a <= 16u || a >= 239u) ? 1u : 0u;
        passing += (static_cast<f32>(a) >= kCutoutCutoff) ? 1u : 0u;
    }
    return passing != 0 && passing != count && binary * 10u >= count * 9u;
}

void dilate_cutout_rgb(ImageRgba8& image, const std::array<f32, 256>& to_linear, bool srgb) {
    struct Sum {
        f32 r = 0.0f;
        f32 g = 0.0f;
        f32 b = 0.0f;
        f32 w = 0.0f;
    };
    const u32 w0 = image.width;
    const u32 h0 = image.height;
    if (w0 == 0 || h0 == 0 || image.pixels.size() < static_cast<std::size_t>(w0) * h0 * 4u) return;
    // Pull: alpha-weighted (covered = 1, else 0) colour sums, each texel adding into its parent
    // (clamped like the mip box filter, so odd sizes lose no texel), down to 1 x 1.
    std::vector<std::vector<Sum>> levels;
    std::vector<std::array<u32, 2>> dims;
    u32 pw = std::max(1u, w0 / 2u);
    u32 ph = std::max(1u, h0 / 2u);
    levels.emplace_back(static_cast<std::size_t>(pw) * ph);
    dims.push_back({pw, ph});
    for (u32 y = 0; y < h0; ++y) {
        const u32 py = std::min(y / 2u, ph - 1u);
        for (u32 x = 0; x < w0; ++x) {
            const u8* p = &image.pixels[(static_cast<std::size_t>(y) * w0 + x) * 4u];
            if (static_cast<f32>(p[3]) < kCutoutCutoff) continue;
            Sum& s = levels[0][static_cast<std::size_t>(py) * pw + std::min(x / 2u, pw - 1u)];
            s.r += to_linear[p[0]];
            s.g += to_linear[p[1]];
            s.b += to_linear[p[2]];
            s.w += 1.0f;
        }
    }
    while (dims.back()[0] > 1u || dims.back()[1] > 1u) {
        const auto [cw, ch] = dims.back();
        const u32 nw = std::max(1u, cw / 2u);
        const u32 nh = std::max(1u, ch / 2u);
        std::vector<Sum> next(static_cast<std::size_t>(nw) * nh);
        const std::vector<Sum>& cur = levels.back();
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                const Sum& c = cur[static_cast<std::size_t>(y) * cw + x];
                Sum& s = next[static_cast<std::size_t>(std::min(y / 2u, nh - 1u)) * nw + std::min(x / 2u, nw - 1u)];
                s.r += c.r;
                s.g += c.g;
                s.b += c.b;
                s.w += c.w;
            }
        }
        levels.push_back(std::move(next));
        dims.push_back({nw, nh});
    }
    if (levels.back()[0].w <= 0.0f) return; // nothing covered
    // Push: normalize every level from the top; an empty texel takes its parent's colour.
    for (std::size_t l = levels.size(); l-- > 0;) {
        const auto [cw, ch] = dims[l];
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                Sum& s = levels[l][static_cast<std::size_t>(y) * cw + x];
                if (s.w > 0.0f) {
                    s = {s.r / s.w, s.g / s.w, s.b / s.w, 1.0f};
                } else {
                    const auto [uw, uh] = dims[l + 1u]; // the top level is never empty
                    s = levels[l + 1u][static_cast<std::size_t>(std::min(y / 2u, uh - 1u)) * uw + std::min(x / 2u, uw - 1u)];
                }
            }
        }
    }
    const auto encode = [srgb](f32 v) -> u8 {
        v = std::clamp(v, 0.0f, 1.0f);
        if (srgb) v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        return static_cast<u8>(v * 255.0f + 0.5f);
    };
    for (u32 y = 0; y < h0; ++y) {
        const u32 py = std::min(y / 2u, ph - 1u);
        for (u32 x = 0; x < w0; ++x) {
            u8* p = &image.pixels[(static_cast<std::size_t>(y) * w0 + x) * 4u];
            if (static_cast<f32>(p[3]) >= kCutoutCutoff) continue;
            const Sum& s = levels[0][static_cast<std::size_t>(py) * pw + std::min(x / 2u, pw - 1u)];
            p[0] = encode(s.r);
            p[1] = encode(s.g);
            p[2] = encode(s.b);
        }
    }
}

/// Castano 2010 coverage-preserving alpha: for cutout masks (foliage, fences) a plain box filter
/// drags alpha toward the 0.5 cutoff and distant leaves thin out. Each level's alpha is rescaled so
/// the share of texels passing the cutoff matches level 0, scaling up only. Gradient (blend) alpha
/// is untouched, and so are levels no rescale can bring near the base coverage and levels that pass
/// too much (their box alpha stays the covered share the foliage TAA test reads past mip 0).
void preserve_alpha_coverage(std::vector<ImageRgba8>& chain) {
    // ponytail: fixed 0.5 cutoff (glTF default); the real material cutoff is unknown at decode time.
    constexpr f32 kCutoff = kCutoutCutoff;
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

void preserve_thin_coverage(std::vector<ImageRgba8>& chain, std::size_t max_level) {
    if (chain.size() < 2u) return;
    // Covered-anywhere pyramid: 255 where the level's footprint holds a base texel >= the cutoff
    // (each texel into its clamped parent, like the box filter).
    const ImageRgba8& base = chain.front();
    std::vector<u8> cur(static_cast<std::size_t>(base.width) * base.height);
    for (std::size_t i = 0; i < cur.size(); ++i) {
        cur[i] = static_cast<f32>(base.pixels[i * 4u + 3u]) >= kCutoutCutoff ? 1u : 0u;
    }
    u32 cw = base.width;
    u32 ch = base.height;
    for (std::size_t level = 1; level < chain.size() && level <= max_level; ++level) {
        ImageRgba8& img = chain[level];
        std::vector<u8> next(static_cast<std::size_t>(img.width) * img.height, 0u);
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                if (cur[static_cast<std::size_t>(y) * cw + x] == 0u) continue;
                next[static_cast<std::size_t>(std::min(y / 2u, img.height - 1u)) * img.width + std::min(x / 2u, img.width - 1u)] = 1u;
            }
        }
        for (std::size_t i = 0; i < next.size(); ++i) {
            u8& a = img.pixels[i * 4u + 3u];
            if (next[i] != 0u) a = std::max<u8>(a, kThinCoverageFloor);
        }
        cur = std::move(next);
        cw = img.width;
        ch = img.height;
    }
}

} // namespace yr::asset::image_detail
