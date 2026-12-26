#pragma once
// Phase K: camera rail. A Catmull-Rom curve through the authored points, measured by arc length, and the
// closest point of the rail to a target (automatic dolly).
#include "yunreal/core/types.hpp"

#include <span>
#include <vector>

namespace yr::camera {

class DollyTrack {
public:
    DollyTrack() = default;
    /// Fewer than 2 points = empty track. `closed` joins the last point to the first.
    explicit DollyTrack(std::span<const Vec3> points, bool closed = false);

    [[nodiscard]] bool empty() const noexcept { return length_ <= 0.0f; }
    [[nodiscard]] bool closed() const noexcept { return closed_; }
    [[nodiscard]] f32 length() const noexcept { return length_; }
    /// Point at arc length s (clamped, or wrapped on a closed track).
    [[nodiscard]] Vec3 position(f32 s) const noexcept;
    /// Arc length of the closest point to `target`. With `near_s` >= 0 a point elsewhere on the track must
    /// be clearly closer (by `hysteresis_m`) to win: a target between two legs of a hairpin does not
    /// throw the camera back and forth.
    [[nodiscard]] f32 closest(const Vec3& target, f32 near_s = -1.0f, f32 hysteresis_m = 0.5f) const noexcept;
    /// Shortest signed way along the track from a to b.
    [[nodiscard]] f32 delta(f32 a, f32 b) const noexcept;
    [[nodiscard]] f32 normalize(f32 s) const noexcept;

private:
    static constexpr u32 kSubdivisions = 32; ///< table points per segment
    std::vector<Vec3> samples_;
    std::vector<f32> lengths_;               ///< arc length at each sample
    f32 length_ = 0.0f;
    bool closed_ = false;
};

} // namespace yr::camera
