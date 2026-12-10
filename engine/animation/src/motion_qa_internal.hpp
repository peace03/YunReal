#pragma once

// Shared by motion_qa.cpp (driver, popping / jerk) and motion_qa_support.cpp (contacts, slide,
// support polygon drift).

#include "yunreal/animation/motion_qa.hpp"

#include <vector>

namespace yr::animation::motion_detail {

struct Ctx {
    const MotionSamples& s;
    const MotionQaOptions& o;
    usize joints = 0;
    u32 frames = 0;
    f32 dt = 0.0f;
    i32 root = 0;
    f32 ground = 0.0f;
    std::vector<i32> foot_of_point;            ///< contact point -> foot index
    std::vector<i32> point_joint;              ///< contact point -> joint
    std::vector<std::string> foot_names;
    std::vector<std::vector<u8>> contact;      ///< [point][frame]
    std::vector<u8> near_transition;           ///< [frame]: within the contact guard

    [[nodiscard]] const Vec3& pos(u32 f, usize j) const { return s.model_positions[f * joints + j]; }
    [[nodiscard]] f32 time(u32 f) const { return static_cast<f32>(f) * dt; }
};

/// Contiguous runs of `flag` (gaps of at most `gap` frames merged): [begin, end] inclusive.
[[nodiscard]] std::vector<std::pair<u32, u32>> runs(const std::vector<u8>& flag, u32 gap);

/// Resolves feet (explicit or auto), contacts and the transition guard. Notes are appended.
[[nodiscard]] Result<void> build_contacts(Ctx& c, std::vector<std::string>& notes);

void check_slide(const Ctx& c, MotionQaReport& r);
void check_drift(const Ctx& c, MotionQaReport& r);

/// True when [t0, t1] overlaps an impact window; `label` receives its label.
[[nodiscard]] bool impact_exempt(const MotionQaOptions& o, f32 t0, f32 t1, std::string& label);

} // namespace yr::animation::motion_detail
