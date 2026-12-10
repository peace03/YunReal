#pragma once

// Deliberately broken skin weights for rig QA tests (walker and auto-rigged humanoids share the
// 19 joint names): weight bleed into other branches, single-vertex spikes and over-wide twist
// blends. Every injector returns how many vertices it changed.

#include "yunreal/animation/gltf_rig.hpp"

#include <glm/glm.hpp>

#include <functional>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rig_defects {

using namespace yr;
using namespace yr::animation;

inline u32 dominant(const SkinnedMeshData& m, usize v) {
    int best = 0;
    for (int k = 1; k < 4; ++k) {
        if (m.weights[v][k] > m.weights[v][best]) best = k;
    }
    return m.joints[v][static_cast<usize>(best)];
}

inline void set_weights(SkinnedMeshData& m, usize v, const std::vector<std::pair<u32, f32>>& list) {
    m.joints[v] = {0, 0, 0, 0};
    m.weights[v] = Vec4(0.0f);
    for (usize k = 0; k < list.size() && k < 4; ++k) {
        m.joints[v][k] = list[k].first;
        m.weights[v][static_cast<int>(k)] = list[k].second;
    }
}

inline u32 joint(std::span<const JointDesc> joints, const std::string& name) {
    const i32 j = find_joint(joints, name);
    return j < 0 ? 0u : static_cast<u32>(j);
}

inline Vec3 bind_position(std::span<const Mat4> inverse_bind, u32 j) { return Vec3(glm::inverse(inverse_bind[j])[3]); }

/// Vertices dominated by `victim` with pred(position) get `w` of `source` (their weights scaled by 1 - w).
inline usize bleed(SkinnedMeshData& m, std::span<const JointDesc> joints, const std::string& victim, const std::string& source,
                   f32 w, const std::function<bool(const Vec3&)>& pred) {
    const u32 vj = joint(joints, victim);
    const u32 sj = joint(joints, source);
    usize count = 0;
    for (usize v = 0; v < m.positions.size(); ++v) {
        if (dominant(m, v) != vj || !pred(m.positions[v])) continue;
        std::vector<std::pair<u32, f32>> list{{sj, w}};
        for (int k = 0; k < 4 && list.size() < 4; ++k) {
            if (m.weights[v][k] > 0.0f) list.emplace_back(m.joints[v][static_cast<usize>(k)], m.weights[v][k] * (1.0f - w));
        }
        std::swap(list[0], list[1]); // keep the victim's (larger) weight first
        set_weights(m, v, list);
        ++count;
    }
    return count;
}

/// Vertex dominated by `bone` closest to `near`.
inline u32 nearest_vertex(const SkinnedMeshData& m, std::span<const JointDesc> joints, const std::string& bone, const Vec3& near) {
    const u32 b = joint(joints, bone);
    u32 best = 0;
    f32 d = std::numeric_limits<f32>::max();
    for (usize v = 0; v < m.positions.size(); ++v) {
        if (dominant(m, v) != b) continue;
        const f32 dv = glm::length(m.positions[v] - near);
        if (dv < d) {
            d = dv;
            best = static_cast<u32>(v);
        }
    }
    return best;
}

/// Vertex `v` fully bound to `bone`.
inline usize spike(SkinnedMeshData& m, std::span<const JointDesc> joints, u32 v, const std::string& bone) {
    set_weights(m, v, {{joint(joints, bone), 1.0f}});
    return 1;
}

/// Vertices bound (>= 95%) to `bone` get `share` of it and 1 - share of its parent (a blend spread
/// over the whole bone).
inline usize spread(SkinnedMeshData& m, std::span<const JointDesc> joints, const std::string& bone, f32 share = 0.55f) {
    const u32 b = joint(joints, bone);
    const i32 p = joints[b].parent;
    usize count = 0;
    for (usize v = 0; v < m.positions.size(); ++v) {
        if (dominant(m, v) != b) continue;
        f32 w = 0.0f;
        for (int k = 0; k < 4; ++k) w += m.joints[v][static_cast<usize>(k)] == b ? m.weights[v][k] : 0.0f;
        if (w < 0.95f) continue;
        set_weights(m, v, {{b, share}, {static_cast<u32>(p), 1.0f - share}});
        ++count;
    }
    return count;
}

struct Defect {
    std::string name;
    std::string kind;  ///< expected RigQaIssue::kind
    std::string joint; ///< expected RigQaIssue::joint (weight_spike: the bone with the jump)
    std::function<usize(SkinnedMeshData&, std::span<const JointDesc>, std::span<const Mat4>)> inject;
};

/// The eight injected defects (3 bleeds, 3 spikes, 2 twist spreads). Character: Y up, facing +Z,
/// left = +X.
inline std::vector<Defect> all_defects() {
    std::vector<Defect> out;
    out.push_back({"bleed_opposite_thigh", "limb_drag", "thigh_l", [](SkinnedMeshData& m, auto j, auto ibm) {
                       const f32 x = bind_position(ibm, joint(j, "thigh_r")).x;
                       return bleed(m, j, "thigh_r", "thigh_l", 0.35f, [x](const Vec3& p) { return p.x > x; });
                   }});
    out.push_back({"bleed_arm_into_torso", "limb_drag", "upperarm_l", [](SkinnedMeshData& m, auto j, auto ibm) {
                       const f32 x = bind_position(ibm, joint(j, "spine")).x;
                       return bleed(m, j, "spine", "upperarm_l", 0.35f, [x](const Vec3& p) { return p.x > x + 0.03f; });
                   }});
    out.push_back({"bleed_head_into_chest", "limb_drag", "head", [](SkinnedMeshData& m, auto j, auto ibm) {
                       const f32 z = bind_position(ibm, joint(j, "chest")).z;
                       return bleed(m, j, "chest", "head", 0.3f, [z](const Vec3& p) { return p.z > z; });
                   }});
    const auto mid = [](std::span<const Mat4> ibm, std::span<const JointDesc> j, const char* a, const char* b) {
        return 0.5f * (bind_position(ibm, joint(j, a)) + bind_position(ibm, joint(j, b)));
    };
    out.push_back({"spike_forearm_to_head", "weight_spike", "head", [mid](SkinnedMeshData& m, auto j, auto ibm) {
                       return spike(m, j, nearest_vertex(m, j, "forearm_l", mid(ibm, j, "forearm_l", "hand_l")), "head");
                   }});
    out.push_back({"spike_shin_to_hand", "weight_spike", "hand_l", [mid](SkinnedMeshData& m, auto j, auto ibm) {
                       return spike(m, j, nearest_vertex(m, j, "shin_r", mid(ibm, j, "shin_r", "foot_r")), "hand_l");
                   }});
    out.push_back({"spike_chest_to_foot", "weight_spike", "foot_l", [mid](SkinnedMeshData& m, auto j, auto ibm) {
                       return spike(m, j, nearest_vertex(m, j, "chest", mid(ibm, j, "chest", "neck") + Vec3(0, 0, 0.3f)), "foot_l");
                   }});
    out.push_back({"twist_spread_forearm", "candy_wrapper", "forearm_l",
                   [](SkinnedMeshData& m, auto j, auto) { return spread(m, j, "forearm_l"); }});
    out.push_back({"twist_spread_thigh", "candy_wrapper", "thigh_r",
                   [](SkinnedMeshData& m, auto j, auto) { return spread(m, j, "thigh_r"); }});
    return out;
}

} // namespace rig_defects
