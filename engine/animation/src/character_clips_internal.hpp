#pragma once

// Item 202: procedural clips of the Character Conditioner. The conditioned skeleton has identity
// rest rotations (joint frames aligned with model space at rest), so a pose is authored as model
// space rotations per joint plus the root / pelvis positions, then converted to local keys.

#include "yunreal/animation/character_conditioner.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::animation::character_detail {

/// Joint indices of the humanoid names the clips drive (MPFB game_engine / UE-style names).
struct Humanoid {
    u32 root = 0, pelvis = 0, neck = 0, head = 0;
    std::array<u32, 3> spine{};
    std::array<u32, 2> clavicle{}, upperarm{}, lowerarm{}, hand{};
    std::array<u32, 2> thigh{}, calf{}, foot{}, ball{};
};

[[nodiscard]] Result<Humanoid> find_humanoid(std::span<const JointDesc> joints);

struct GeneratedClips {
    std::vector<ClipDesc> clips;
    std::vector<ClipEvent> events;
    std::vector<ClipLocomotion> locomotion;
};

/// idle, walk, stop, reach + qa_overhead_twist, qa_deep_squat, qa_cross_twist.
[[nodiscard]] Result<GeneratedClips> generate_clips(std::span<const JointDesc> joints, const Humanoid& h);

/// Limb cross-section loss: vertices are binned into kLimbSlices along the rest segment a0-b0;
/// per slice, the area-weighted mean squared distance to the posed segment a1-b1 over the rest one.
/// Returns the worst slice's 1 - ratio (candy-wrapper pinch), >= 0.
inline constexpr usize kLimbSlices = 8;
[[nodiscard]] f64 limb_volume_loss(std::span<const Vec3> rest, std::span<const Vec3> posed, std::span<const f32> area,
                                   std::span<const u8> in_limb, const Vec3& a0, const Vec3& b0, const Vec3& a1,
                                   const Vec3& b1);

} // namespace yr::animation::character_detail
