#pragma once

#include "portrait_optics.hpp"
#include "portrait_package.hpp"

namespace yr::render::portrait {

inline constexpr u32 kStrandWords = 12;     ///< struct Strand in hair.slang
inline constexpr u32 kGuideWords = 6;       ///< one guide point in long_hair.slang
inline constexpr u32 kMaxFuzz = 24'000;     ///< fuzz hairs one frame can hold (AYVA_SON in hair.slang)
inline constexpr u32 kMaxSlices = 2'000'000; ///< 16-pixel pieces of strands (DILIM_SON in hair.slang)

/// Every hair of the head: scalp, beard, brows, lashes and ears as strands, face fuzz as one word per triangle.
struct HairData {
    std::vector<u32> strands;     ///< strand rows, then close-up forms of beard hairs counted from the end
    std::vector<u32> point_strand; ///< per curve point: strand | index in the strand << 20 | point count << 26
    std::vector<u32> segments;    ///< first point of every segment
    std::vector<u32> fuzz;        ///< per skin triangle: direction, density, length; 0 = bare
    u32 strand_count = 0, point_count = 0, segment_count = 0;
    u32 first_lash = 0;
    u32 lash_count = 0;
    /// Long hair (optional entries long_hair, hair_guides): the last rows of `strands`, drawn by long_hair.slang along guide curves.
    std::array<u32, 4> long_hair{}; ///< first strand, strands, points per guide, most points per strand
    std::vector<u32> guides;        ///< kGuideWords per guide point
};
/// Decodes the hair of a person and rebuilds the point tables the shaders index. Rows that point outside the head fail.
[[nodiscard]] Result<HairData> load_hair(const PortraitPackage& package, u32 skin_triangles);

/// struct HairFrame in hair.slang: camera, counts, ambient light, area lights as points, head pose.
using HairFrame = std::array<Vec4, 24>;
/// `scene` must hold the unjittered camera: strands are drawn after temporal AA.
[[nodiscard]] HairFrame hair_frame_constants(const SceneConstants& scene, const HairData& hair, const Mat4& head_pose);
/// Size of a pixel at the head centre in millimetres.
[[nodiscard]] inline f32 hair_pixel_mm(const HairFrame& frame) noexcept { return frame[5].w; }

} // namespace yr::render::portrait
