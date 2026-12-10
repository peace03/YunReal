#include "yunreal/animation/motion_qa.hpp"

#include <cmath>

namespace yr::animation {

Result<MotionSamples> sample_motion(std::span<const JointDesc> skeleton, const ClipDesc& clip, f32 fps) {
    if (!(fps >= 1.0f && fps <= 240.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Motion sampling fps must be in [1, 240].");
    }
    if (!(clip.duration_sec > 0.0f) || !std::isfinite(clip.duration_sec) || clip.duration_sec > 600.0f) {
        return make_error(ErrorCode::InvalidArgument, "Clip duration must be in (0, 600] s for motion sampling.");
    }
    AnimationSystem sys;
    SkeletonDesc desc{.joints = std::vector<JointDesc>(skeleton.begin(), skeleton.end())};
    auto sk = sys.build_skeleton(desc);
    if (!sk) return std::unexpected(sk.error());
    auto ch = sys.build_clip(*sk, clip);
    if (!ch) return std::unexpected(ch.error());

    MotionSamples out;
    out.fps = fps;
    out.frame_count = static_cast<u32>(std::floor(clip.duration_sec * fps + 1e-3f)) + 1u;
    const usize joints = skeleton.size();
    // frame_count <= 144001 and joints <= 1024, so the product cannot overflow.
    if (joints == 0 || joints > kMaxMotionJoints || out.frame_count > kMaxMotionFrames ||
        static_cast<usize>(out.frame_count) * joints > kMaxMotionJointFrames) {
        return make_error(ErrorCode::InvalidArgument, "Motion sampling exceeds the joint / frame limits (1024 joints, "
                                                      "144001 frames, 4194304 joint-frames).");
    }
    for (const auto& j : skeleton) {
        out.joint_names.push_back(j.name);
        out.parents.push_back(j.parent);
    }
    const usize total = static_cast<usize>(out.frame_count) * joints;
    out.local_rotations.reserve(total);
    out.model_positions.reserve(total);
    out.model_rotations.reserve(total);
    for (u32 f = 0; f < out.frame_count; ++f) {
        const f32 t = (std::min)(static_cast<f32>(f) / fps, clip.duration_sec);
        auto pose = sys.sample_pose(*sk, *ch, t);
        if (!pose) return std::unexpected(pose.error());
        for (usize j = 0; j < joints; ++j) {
            out.local_rotations.push_back(glm::normalize(pose->local[j].rotation));
            const Mat4& m = pose->model[j];
            out.model_positions.push_back(Vec3(m[3]));
            Mat3 r(m);
            for (int c = 0; c < 3; ++c) {
                const f32 l = glm::length(r[c]);
                if (l > 1e-12f) r[c] /= l;
            }
            out.model_rotations.push_back(glm::normalize(glm::quat_cast(r)));
        }
    }
    return out;
}

} // namespace yr::animation
