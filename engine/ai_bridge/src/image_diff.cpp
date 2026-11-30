#include "yunreal/ai_bridge/image_diff.hpp"

#include <algorithm>
#include <cmath>

namespace yr::ai_bridge {

Result<ImageDiffResult> compare_images_rgba8(const asset::ImageRgba8& candidate,
                                             const asset::ImageRgba8& golden,
                                             f64 ssim_threshold) {
    if (candidate.width == 0 || candidate.height == 0 || golden.width == 0 || golden.height == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image dimensions must be non-zero for comparison.");
    }

    if (candidate.width != golden.width || candidate.height != golden.height) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image dimensions do not match.",
                          "Candidate: " + std::to_string(candidate.width) + "x" +
                              std::to_string(candidate.height) +
                              ", Golden: " + std::to_string(golden.width) + "x" +
                              std::to_string(golden.height));
    }

    const size_t pixel_count = static_cast<size_t>(candidate.width) * candidate.height;
    const size_t expected_bytes = pixel_count * 4;

    if (candidate.pixels.size() != expected_bytes || golden.pixels.size() != expected_bytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image buffer size does not match width * height * 4.",
                          "Expected: " + std::to_string(expected_bytes) +
                              ", Candidate: " + std::to_string(candidate.pixels.size()) +
                              ", Golden: " + std::to_string(golden.pixels.size()));
    }

    f64 sum_yc = 0.0;
    f64 sum_yg = 0.0;
    f64 sum_mse_rgb = 0.0;
    f64 sum_abs_rgb = 0.0;
    f64 flip_max = 0.0;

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
        const f64 yc = 0.2126 * rc + 0.7152 * gc + 0.0722 * bc;
        const f64 yg = 0.2126 * rg + 0.7152 * gg + 0.0722 * bg;

        lum_c[i] = yc;
        lum_g[i] = yg;
        sum_yc += yc;
        sum_yg += yg;

        const f64 dr = std::abs(rc - rg);
        const f64 dg = std::abs(gc - gg);
        const f64 db = std::abs(bc - bg);

        sum_abs_rgb += (dr + dg + db);
        sum_mse_rgb += (dr * dr + dg * dg + db * db);

        const f64 local_max = std::max({dr, dg, db});
        if (local_max > flip_max) {
            flip_max = local_max;
        }
    }

    const f64 n = static_cast<f64>(pixel_count);
    const f64 mu_c = sum_yc / n;
    const f64 mu_g = sum_yg / n;

    f64 var_c = 0.0;
    f64 var_g = 0.0;
    f64 cov_cg = 0.0;

    for (size_t i = 0; i < pixel_count; ++i) {
        const f64 dc = lum_c[i] - mu_c;
        const f64 dg = lum_g[i] - mu_g;
        var_c += dc * dc;
        var_g += dg * dg;
        cov_cg += dc * dg;
    }

    var_c /= n;
    var_g /= n;
    cov_cg /= n;

    // Standard SSIM stability constants with L = 1.0
    constexpr f64 c1 = 0.01 * 0.01; // 0.0001
    constexpr f64 c2 = 0.03 * 0.03; // 0.0009

    const f64 ssim_numerator = (2.0 * mu_c * mu_g + c1) * (2.0 * cov_cg + c2);
    const f64 ssim_denominator = (mu_c * mu_c + mu_g * mu_g + c1) * (var_c + var_g + c2);
    f64 ssim = ssim_numerator / ssim_denominator;
    ssim = std::clamp(ssim, -1.0, 1.0);

    const f64 mse = sum_mse_rgb / (3.0 * n);
    f64 psnr = 100.0;
    if (mse > 1e-15) {
        psnr = 10.0 * std::log10(1.0 / mse);
        if (psnr > 100.0) {
            psnr = 100.0;
        }
    }

    const f64 flip_mean = sum_abs_rgb / (3.0 * n);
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
