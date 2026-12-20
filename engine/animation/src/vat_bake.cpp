#include "yunreal/animation/vat_bake.hpp"

#include "yunreal/animation/character_limits.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace yr::animation {

f32 pack_oct_normal(const Vec3& n_in) noexcept {
    Vec3 n = n_in / (std::abs(n_in.x) + std::abs(n_in.y) + std::abs(n_in.z) + 1e-20f);
    Vec2 e(n.x, n.y);
    if (n.z < 0.0f) {
        e = Vec2((1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f),
                 (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f));
    }
    const auto q = [](f32 v) { return static_cast<u32>(std::lround(std::clamp(v * 0.5f + 0.5f, 0.0f, 1.0f) * 65535.0f)); };
    return std::bit_cast<f32>(q(e.x) | (q(e.y) << 16u));
}

Vec3 unpack_oct_normal(f32 packed) noexcept {
    const u32 bits = std::bit_cast<u32>(packed);
    Vec2 e(static_cast<f32>(bits & 0xFFFFu) / 65535.0f * 2.0f - 1.0f,
           static_cast<f32>(bits >> 16u) / 65535.0f * 2.0f - 1.0f);
    Vec3 n(e.x, e.y, 1.0f - std::abs(e.x) - std::abs(e.y));
    if (n.z < 0.0f) {
        const f32 x = n.x;
        n.x = (1.0f - std::abs(n.y)) * (x >= 0.0f ? 1.0f : -1.0f);
        n.y = (1.0f - std::abs(x)) * (n.y >= 0.0f ? 1.0f : -1.0f);
    }
    return glm::normalize(n);
}

Result<VatClip> bake_vat(const CharacterRig& rig, const SkinnedMeshData& mesh, const ClipDesc& clip,
                         const VatBakeOptions& options) {
    if (!(options.fps >= 1.0f && options.fps <= 120.0f) || !(clip.duration_sec > 0.0f) || clip.duration_sec > 60.0f) {
        return make_error(ErrorCode::InvalidArgument, "VAT bake needs fps in [1, 120] and a clip of (0, 60] s.");
    }
    // Looping bake: frames cover [0, duration) so frame_count wraps back to frame 0 seamlessly.
    // Item 207: at most kMaxVatVertexFrames (4M vertex-frames x 16 B = 64 MiB CPU + GPU), checked in
    // u64 before any narrowing (fps <= 120 and duration <= 60 s keep frames <= 7200).
    const u64 frames64 = (std::max)(u64{1}, static_cast<u64>(std::llround(clip.duration_sec * options.fps)));
    if (mesh.positions.empty() || static_cast<u64>(mesh.positions.size()) * frames64 > kMaxVatVertexFrames) {
        return make_error(ErrorCode::InvalidArgument, "VAT bake exceeds 4M vertex-frames (64 MiB).");
    }
    const u32 nv = static_cast<u32>(mesh.positions.size());
    const u32 frames = static_cast<u32>(frames64);
    VatClip out{.vertex_count = nv, .frame_count = frames, .fps = options.fps, .duration_sec = clip.duration_sec};
    out.frames.resize(static_cast<usize>(nv) * frames);
    const u32 nj = rig.joint_count();
    std::vector<JointPose> local(nj);
    std::vector<Mat4> model(nj), palette(nj);
    std::vector<Vec3> pos, nrm;
    Vec3 lo(std::numeric_limits<f32>::max()), hi(-std::numeric_limits<f32>::max());
    const JointDesc& root = rig.joints()[rig.root()];
    for (u32 f = 0; f < frames; ++f) {
        rig.sample(clip, static_cast<f32>(f) / options.fps, local);
        if (options.strip_root_motion) local[rig.root()] = {root.translation, root.rotation, root.scale};
        rig.local_to_model(local, model);
        if (options.twist) rig.apply_twist(model); else rig.apply_rigid_twist(model);
        rig.palette(model, palette);
        if (auto r = skin_vertices_lbs(palette, mesh, pos, &nrm); !r) return std::unexpected(r.error());
        for (u32 v = 0; v < nv; ++v) {
            out.frames[static_cast<usize>(f) * nv + v] = {pos[v].x, pos[v].y, pos[v].z, pack_oct_normal(nrm[v])};
            lo = glm::min(lo, pos[v]);
            hi = glm::max(hi, pos[v]);
        }
    }
    out.bounds = {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z};
    return out;
}

} // namespace yr::animation
