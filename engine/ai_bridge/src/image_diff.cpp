#include "yunreal/ai_bridge/image_diff.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#ifdef YR_HAS_NVIDIA_FLIP
#include <FLIP.h>
#ifdef Max
#undef Max
#endif
#ifdef Min
#undef Min
#endif
#endif

namespace yr::ai_bridge {

namespace {

#ifdef YR_HAS_NVIDIA_FLIP
void compute_nvidia_flip_ldr(const asset::ImageRgba8& candidate,
                             const asset::ImageRgba8& golden,
                             f64& out_flip_mean,
                             f64& out_flip_max) {
    const int w = static_cast<int>(candidate.width);
    const int h = static_cast<int>(candidate.height);

    FLIP::image<FLIP::color3> reference_img(w, h);
    FLIP::image<FLIP::color3> test_img(w, h);

    for (int y = 0; y < h; ++y) {
        const size_t row_offset = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x) {
            const size_t byte_idx = (row_offset + static_cast<size_t>(x)) * 4;
            const FLIP::color3 ref_srgb(
                static_cast<float>(golden.pixels[byte_idx]) / 255.0f,
                static_cast<float>(golden.pixels[byte_idx + 1]) / 255.0f,
                static_cast<float>(golden.pixels[byte_idx + 2]) / 255.0f);
            const FLIP::color3 test_srgb(
                static_cast<float>(candidate.pixels[byte_idx]) / 255.0f,
                static_cast<float>(candidate.pixels[byte_idx + 1]) / 255.0f,
                static_cast<float>(candidate.pixels[byte_idx + 2]) / 255.0f);
            reference_img.set(x, y, ref_srgb);
            test_img.set(x, y, test_srgb);
        }
    }

    // LDR-FLIP expects linear RGB in [0, 1]; convert sRGB RGBA8 inputs before evaluation.
    reference_img.sRGBToLinearRGB();
    test_img.sRGBToLinearRGB();

    FLIP::Parameters params;
    FLIP::image<float> error_map(w, h, 0.0f);
    FLIP::evaluate(reference_img, test_img, false, params, error_map);

    f64 error_sum = 0.0;
    f64 error_max = 0.0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const f64 err = static_cast<f64>(error_map.get(x, y));
            error_sum += err;
            if (err > error_max) {
                error_max = err;
            }
        }
    }

    const f64 pixel_count = static_cast<f64>(w) * static_cast<f64>(h);
    out_flip_mean = (pixel_count > 0.0) ? (error_sum / pixel_count) : 0.0;
    out_flip_max = error_max;
}
#endif

} // namespace

Result<ImageDiffResult> compare_images_rgba8(const asset::ImageRgba8& candidate,
                                             const asset::ImageRgba8& golden,
                                             f64 ssim_threshold) {
    if (candidate.width == 0 || candidate.height == 0 || golden.width == 0 || golden.height == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image dimensions must be non-zero for comparison.");
    }

    if (!std::isfinite(ssim_threshold) || ssim_threshold < 0.0 || ssim_threshold > 1.0) {
        return make_error(ErrorCode::InvalidArgument,
                          "ssim_threshold must be a finite number in [0.0, 1.0].");
    }

    if (candidate.width != golden.width || candidate.height != golden.height) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image dimensions do not match.",
                          "Candidate: " + std::to_string(candidate.width) + "x" +
                              std::to_string(candidate.height) +
                              ", Golden: " + std::to_string(golden.width) + "x" +
                              std::to_string(golden.height));
    }

    const size_t width = candidate.width;
    const size_t height = candidate.height;
    if (width > std::numeric_limits<size_t>::max() / height) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions overflow pixel count.");
    }
    const size_t pixel_count = width * height;
    if (pixel_count > std::numeric_limits<size_t>::max() / 4) {
        return make_error(ErrorCode::InvalidArgument, "Image dimensions overflow byte count.");
    }
    const size_t expected_bytes = pixel_count * 4;

    if (candidate.pixels.size() != expected_bytes || golden.pixels.size() != expected_bytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image buffer size does not match width * height * 4.",
                          "Expected: " + std::to_string(expected_bytes) +
                              ", Candidate: " + std::to_string(candidate.pixels.size()) +
                              ", Golden: " + std::to_string(golden.pixels.size()));
    }

    f64 sum_mse_rgb = 0.0;
    f64 sum_abs_rgb = 0.0;
    f64 mae_max = 0.0;

    std::vector<f64> lum_c(pixel_count);
    std::vector<f64> lum_g(pixel_count);

    for (size_t i = 0; i < pixel_count; ++i) {
        const size_t byte_idx = i * 4;
        const f64 rc = static_cast<f64>(candidate.pixels[byte_idx]) / 255.0;
        const f64 gc = static_cast<f64>(candidate.pixels[byte_idx + 1]) / 255.0;
        const f64 bc = static_cast<f64>(candidate.pixels[byte_idx + 2]) / 255.0;

        const f64 rg = static_cast<f64>(golden.pixels[byte_idx]) / 255.0;
        const f64 gg = static_cast<f64>(golden.pixels[byte_idx + 1]) / 255.0;
        const f64 bg = static_cast<f64>(golden.pixels[byte_idx + 2]) / 255.0;

        // Luminance Y = 0.2126*R + 0.7152*G + 0.0722*B
        lum_c[i] = 0.2126 * rc + 0.7152 * gc + 0.0722 * bc;
        lum_g[i] = 0.2126 * rg + 0.7152 * gg + 0.0722 * bg;

        const f64 dr = std::abs(rc - rg);
        const f64 dg = std::abs(gc - gg);
        const f64 db = std::abs(bc - bg);

        sum_abs_rgb += (dr + dg + db);
        sum_mse_rgb += (dr * dr + dg * dg + db * db);

        const f64 local_max = std::max({dr, dg, db});
        if (local_max > mae_max) {
            mae_max = local_max;
        }
    }

    // Compute local structural similarity over 8x8 block windows to avoid masking regional artifacts.
    constexpr size_t kBlockSize = 8;
    constexpr f64 c1 = 0.01 * 0.01; // 0.0001
    constexpr f64 c2 = 0.03 * 0.03; // 0.0009

    f64 ssim_sum = 0.0;
    size_t block_count = 0;

    for (size_t by = 0; by < height; by += kBlockSize) {
        const size_t bh = std::min(kBlockSize, height - by);
        for (size_t bx = 0; bx < width; bx += kBlockSize) {
            const size_t bw = std::min(kBlockSize, width - bx);
            const f64 bn = static_cast<f64>(bw * bh);

            f64 sum_c = 0.0;
            f64 sum_g = 0.0;
            for (size_t dy = 0; dy < bh; ++dy) {
                const size_t row = (by + dy) * width + bx;
                for (size_t dx = 0; dx < bw; ++dx) {
                    sum_c += lum_c[row + dx];
                    sum_g += lum_g[row + dx];
                }
            }

            const f64 mu_c = sum_c / bn;
            const f64 mu_g = sum_g / bn;

            f64 var_c = 0.0;
            f64 var_g = 0.0;
            f64 cov_cg = 0.0;
            for (size_t dy = 0; dy < bh; ++dy) {
                const size_t row = (by + dy) * width + bx;
                for (size_t dx = 0; dx < bw; ++dx) {
                    const f64 dc = lum_c[row + dx] - mu_c;
                    const f64 dg = lum_g[row + dx] - mu_g;
                    var_c += dc * dc;
                    var_g += dg * dg;
                    cov_cg += dc * dg;
                }
            }

            var_c /= bn;
            var_g /= bn;
            cov_cg /= bn;

            const f64 num = (2.0 * mu_c * mu_g + c1) * (2.0 * cov_cg + c2);
            const f64 den = (mu_c * mu_c + mu_g * mu_g + c1) * (var_c + var_g + c2);
            const f64 block_ssim = std::clamp(num / den, -1.0, 1.0);
            ssim_sum += block_ssim;
            ++block_count;
        }
    }

    const f64 ssim = (block_count > 0)
                         ? std::clamp(ssim_sum / static_cast<f64>(block_count), -1.0, 1.0)
                         : 0.0;

    const f64 n = static_cast<f64>(pixel_count);
    const f64 mse = sum_mse_rgb / (3.0 * n);
    f64 psnr = 100.0;
    if (mse > 1e-15) {
        psnr = 10.0 * std::log10(1.0 / mse);
        if (psnr > 100.0) {
            psnr = 100.0;
        }
    }

    f64 flip_mean = sum_abs_rgb / (3.0 * n);
    f64 flip_max = mae_max;
#ifdef YR_HAS_NVIDIA_FLIP
    if (candidate.width <= static_cast<u32>(std::numeric_limits<int>::max()) &&
        candidate.height <= static_cast<u32>(std::numeric_limits<int>::max())) {
        compute_nvidia_flip_ldr(candidate, golden, flip_mean, flip_max);
    }
#endif

    const bool passed = (ssim >= ssim_threshold);

    return ImageDiffResult{
        .candidate_path = {},
        .golden_path = {},
        .flip_mean = flip_mean,
        .flip_max = flip_max,
        .ssim = ssim,
        .psnr = psnr,
        .passed = passed,
    };
}

Result<ImageDiffResult> compare_png_files(const std::string& candidate_path,
                                          const std::string& golden_path,
                                          f64 ssim_threshold) {
    auto cand_res = asset::load_image_rgba8(candidate_path);
    if (!cand_res) {
        return std::unexpected(cand_res.error());
    }

    auto gold_res = asset::load_image_rgba8(golden_path);
    if (!gold_res) {
        return std::unexpected(gold_res.error());
    }

    auto diff_res = compare_images_rgba8(*cand_res, *gold_res, ssim_threshold);
    if (!diff_res) {
        return diff_res;
    }

    diff_res->candidate_path = candidate_path;
    diff_res->golden_path = golden_path;
    return diff_res;
}

} // namespace yr::ai_bridge
