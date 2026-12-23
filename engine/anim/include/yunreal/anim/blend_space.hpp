#pragma once

// Phase G3-a (engine/anim): 1D and 2D (Delaunay barycentric) blend spaces with phase sync.

#include "yunreal/anim/anim_types.hpp"
#include "yunreal/core/result.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::anim {

struct BlendWeight {
    u32 clip_index = 0;
    f32 weight = 0.0f;
    f32 rate_scale = 1.0f;
};

struct BlendSpaceEval {
    static constexpr u32 kMaxWeights = 3;
    std::array<BlendWeight, kMaxWeights> weights{};
    u32 count = 0;
    f32 effective_duration_sec = 1.0f; ///< Phase-synced blended cycle duration
};

struct BlendTriangle2D {
    u32 i0 = 0;
    u32 i1 = 0;
    u32 i2 = 0;
};

class BlendSpace1D {
public:
    struct Entry {
        u32 clip_index = 0;
        f32 coord = 0.0f;
        f32 rate_scale = 1.0f;
        f32 duration_sec = 1.0f;
    };

    [[nodiscard]] static Result<BlendSpace1D> create(std::span<const Entry> entries, bool sync_phase = true);

    [[nodiscard]] BlendSpaceEval evaluate(f32 param) const noexcept;
    [[nodiscard]] std::span<const Entry> entries() const noexcept { return entries_; }
    [[nodiscard]] bool sync_phase() const noexcept { return sync_phase_; }

private:
    std::vector<Entry> entries_;
    bool sync_phase_ = true;
};

class BlendSpace2D {
public:
    struct Entry {
        u32 clip_index = 0;
        Vec2 coord{0.0f};
        f32 rate_scale = 1.0f;
        f32 duration_sec = 1.0f;
    };

    /// Builds a Delaunay triangulation over `entries` (handles 1, 2, collinear, and general 2D sets).
    [[nodiscard]] static Result<BlendSpace2D> create(std::span<const Entry> entries, bool sync_phase = true);

    /// Returns 1..3 normalized weights summing to 1.0 (barycentric inside hull, closest boundary
    /// segment projection outside hull). Allocation-free.
    [[nodiscard]] BlendSpaceEval evaluate(Vec2 param) const noexcept;
    [[nodiscard]] std::span<const Entry> entries() const noexcept { return entries_; }
    [[nodiscard]] std::span<const BlendTriangle2D> triangles() const noexcept { return triangles_; }
    [[nodiscard]] bool sync_phase() const noexcept { return sync_phase_; }

private:
    std::vector<Entry> entries_;
    std::vector<BlendTriangle2D> triangles_;
    std::vector<std::array<u32, 2>> hull_edges_;
    bool sync_phase_ = true;
};

} // namespace yr::anim
