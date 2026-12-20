#pragma once

// Item 202 (Phase D1-a): vertex animation "texture" bake. One clip of a character is skinned on the
// CPU at a fixed rate; every frame stores per vertex the model-space position (xyz, f32) and the
// octahedral-encoded normal (2 x 16-bit unorm packed into w's bits). The GPU reads it as a
// StructuredBuffer<float4> (frame-major: [frame * vertex_count + vertex]) — a buffer instead of a
// 2D texture (same data, no texture size limits for long clips).

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <vector>

namespace yr::animation {

struct VatBakeOptions {
    f32 fps = 30.0f;
    bool twist = true;       ///< bake with the deform layer's twist joints
    bool strip_root_motion = true; ///< root joint pinned to its rest transform (in-place loop)
};

struct VatClip {
    u32 vertex_count = 0;
    u32 frame_count = 0;
    f32 fps = 30.0f;
    f32 duration_sec = 0.0f;
    std::vector<std::array<f32, 4>> frames; ///< frame_count * vertex_count entries
    std::array<f32, 6> bounds{};            ///< model-space AABB over every frame
};

/// Octahedral normal encoding packed into 32 bits (x: low 16, y: high 16), bit-cast to f32.
[[nodiscard]] f32 pack_oct_normal(const Vec3& n) noexcept;
[[nodiscard]] Vec3 unpack_oct_normal(f32 packed) noexcept;

[[nodiscard]] Result<VatClip> bake_vat(const CharacterRig& rig, const SkinnedMeshData& mesh, const ClipDesc& clip,
                                       const VatBakeOptions& options = {});

} // namespace yr::animation
