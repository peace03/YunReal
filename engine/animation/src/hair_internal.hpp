// Phase J-1: shared pieces of the hair groom build (hair_scalp.cpp, hair_growth.cpp, hair_groom.cpp).
#pragma once

#include "hair_curl.hpp"

#include <algorithm>
#include <cmath>
#include <execution>
#include <numeric>
#include <vector>

namespace yr::animation::hair_detail {

/// fn(i) for i in [0, n) on the standard library's thread pool, `block` at a time. fn writes only slot i, so
/// the result does not depend on the thread count.
template <typename Fn>
void parallel_for(usize n, usize block, Fn&& fn) {
    std::vector<usize> starts((n + block - 1) / block);
    std::iota(starts.begin(), starts.end(), usize{0});
    std::for_each(std::execution::par, starts.begin(), starts.end(), [&](usize b) {
        for (usize i = b * block; i < (std::min)(n, (b + 1) * block); ++i) fn(i);
    });
}

[[nodiscard]] inline f32 smooth(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
[[nodiscard]] inline Vec3 unit(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-9f ? v / l : fallback;
}

/// Signed distance to the skinned mesh in its bind pose (positive outside), exact within kBand of the skin
/// and clamped beyond; sampled trilinearly.
class BodySdf {
public:
    static constexpr f32 kBand = 0.04f;
    void build(const SkinnedMeshData& mesh, const Vec3& box_min, const Vec3& box_max, f32 cell);
    /// Smooth union with an ellipsoid (Phase J-4).
    void add_mound(const Vec3& centre, const Vec3& radius, f32 blend);
    [[nodiscard]] f32 distance(const Vec3& p) const noexcept;
    [[nodiscard]] Vec3 gradient(const Vec3& p) const noexcept;

private:
    [[nodiscard]] usize at(u32 x, u32 y, u32 z) const noexcept { return x + static_cast<usize>(n_.x) * (y + static_cast<usize>(n_.y) * z); }
    Vec3 origin_{0.0f};
    f32 cell_ = 0.005f;
    UVec3 n_{0};
    std::vector<f32> d_;
};

/// Head landmarks the recipe is placed by (character faces +Z, Y up).
struct HeadFrame {
    Vec3 joint{0.0f};
    f32 height = 0.16f;     ///< head joint to crown
    Vec3 middle{0.0f};      ///< axis of the skull at the hairline
    f32 half_width = 0.08f; ///< above the ears
    f32 ear_side = 0.0035f; ///< beside the head beyond half_width + this and below ear_top (of the height): ear, no scalp
    f32 ear_top = 0.55f;
    f32 ear_front = 1.0f, ear_back = 1.0f; ///< and at most this far before / behind the middle (m)
    f32 front = 0.0f;       ///< z of the hairline over the forehead (Phase J-4, set for a fringe)
};

struct Follicle {
    Vec3 p{0.0f};
    Vec3 n{0.0f, 1.0f, 0.0f};
    f32 edge = 1.0f; ///< 0 at the hairline .. 1 well inside
};

[[nodiscard]] Result<HeadFrame> find_head(const SkinnedMeshData& mesh, u32 joint, const Vec3& joint_pos);
/// Follicles in random order; `area` gets the hair-bearing skin (m^2).
[[nodiscard]] std::vector<Follicle> place_follicles(const SkinnedMeshData& mesh, u32 joint, const HeadFrame& head,
                                                    const HairScalpRecipe& recipe, u32 seed, f32& area);

/// Samples of every strand's axis curve.
inline constexpr u32 kAxisPoints = 32;

/// Grows one strand of `length` metres of reach; returns the reach grown (a cut may end it early). `outer` = the body
/// as the hair away from its root meets it (the body itself, or with covered ears).
f32 grow_strand(const BodySdf& body, const BodySdf& outer, const HeadFrame& head, const HairStyleRecipe& style, const Follicle& root, f32 length,
                u32 key, std::span<Vec3, kAxisPoints> axis);
/// Phase J-4: covers both ears with a smooth mound; false = no ears found.
bool cover_ears(BodySdf& body, const SkinnedMeshData& mesh, u32 joint, const HeadFrame& head);
/// Phase J-4: does this strand fall forward into the fringe?
[[nodiscard]] bool in_bangs(const HeadFrame& head, const HairStyleRecipe& style, const Follicle& root, u32 key) noexcept;
/// Phase J-4b: the wisp a fringe strand hangs in (for `bangs_wisps` > 0).
[[nodiscard]] u32 wisp_index(const HeadFrame& head, const HairStyleRecipe& style, const Follicle& root, u32 key) noexcept;
/// Side of the parting a strand falls to: 1 = +x, -1 = -x, 0 = no parting.
[[nodiscard]] f32 parting_side(const HeadFrame& head, const HairStyleRecipe& style, const Follicle& root, u32 key) noexcept;
[[nodiscard]] f32 length_at(const HeadFrame& head, const HairStyleRecipe& style, const Follicle& root, u32 key);

/// Density of the strands plus body voxels, then ambient visibility.
[[nodiscard]] HairVolume build_volume(const HairGroom& groom, const BodySdf& body);

} // namespace yr::animation::hair_detail
