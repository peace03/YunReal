#pragma once

// Cutout (alpha-tested) texture fixes of generate_mip_chain: RGB edge dilation (item 191) and the
// coverage-preserving alpha rescale (Castano 2010).
#include "yunreal/asset/image_io.hpp"

#include <array>
#include <vector>

namespace yr::asset::image_detail {

/// Alpha 0.5 (the cutoff fold_cutoff normalizes every material cutoff to), in alpha units.
inline constexpr f32 kCutoutCutoff = 127.5f;

/// A cutout mask: some texels pass the 0.5 cutoff, some do not, and >= 90 % of the texels are
/// nearly binary (<= 16 or >= 239). Gradient (blend) alpha and opaque images are not cutouts.
[[nodiscard]] bool is_cutout_alpha(const ImageRgba8& image) noexcept;

/// Replaces the RGB of every texel below the cutoff with the colour of the nearest covered texels
/// (push-pull: alpha-weighted pyramid, then each empty texel takes its parent's average). Bilinear
/// taps and box-filtered mips then blend leaf colour into the leaf edge instead of the background
/// (black in most scanned atlases: the dark halo). Alpha and covered texels are untouched.
/// `to_linear` decodes a channel byte; colours are averaged in linear space when `srgb`.
void dilate_cutout_rgb(ImageRgba8& image, const std::array<f32, 256>& to_linear, bool srgb);

/// Alpha floor of thin features (128 = just over the 0.5 cutoff).
inline constexpr u8 kThinCoverageFloor = 128;

/// Item 191: levels 1..max_level raise the alpha of every texel whose footprint holds a covered
/// base texel to kThinCoverageFloor. Box filtering leaves a 1-2 texel twig or petiole at 0.2-0.4
/// alpha by mip 2-3, which the foliage coverage test (a noise past mip 0) keeps that rarely, so
/// leaves float free of their stems; with the floor they keep >= half. Wide shapes are unchanged
/// inside and grow <= 8 % at their edges up to mip 3 (docs/experiments/veg_hotfix/LOG.md).
void preserve_thin_coverage(std::vector<ImageRgba8>& chain, std::size_t max_level);

/// Castano 2010 coverage-preserving alpha of a mip chain (level 0 = the base): see image_cutout.cpp.
void preserve_alpha_coverage(std::vector<ImageRgba8>& chain);

} // namespace yr::asset::image_detail
