#include "character_surface_internal.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace yr::animation::character_detail {

void add_spread_twist(const SpreadTwist& t, u32 count, std::span<const Vec3> positions, std::vector<JointDesc>& skeleton,
                      std::vector<Vec3>& heads, std::vector<TwistJoint>& twists, std::vector<SparseWeights>& weights) {
    const u32 first = static_cast<u32>(skeleton.size());
    const f32 n = static_cast<f32>(count);
    for (u32 k = 0; k < count; ++k) {
        // Upper arm: at 0, 1/n, .. with roll -(1 - u); forearm: at 1/n, .. 1 with roll u.
        const f32 u = (static_cast<f32>(k) + (t.proximal ? 0.0f : 1.0f)) / n;
        const std::string name = t.stem + std::string("0") + std::to_string(k + 1) + t.side;
        skeleton.push_back({.name = name, .parent = static_cast<i32>(t.bone), .translation = (t.b - t.a) * u});
        heads.push_back(t.a + (t.b - t.a) * u);
        twists.push_back({.name = name, .bone = skeleton[t.bone].name, .driver = t.driver, .ratio = t.proximal ? u - 1.0f : u});
    }
    const Vec3 ab = t.b - t.a;
    const f32 len2 = (std::max)(glm::dot(ab, ab), 1e-12f);
    // Node k of 0..count along the bone; the node without roll is the bone itself.
    const auto joint_of = [&](u32 k) { return t.proximal ? (k == count ? t.bone : first + k) : (k == 0 ? t.bone : first + k - 1); };
    for (usize i = 0; i < positions.size(); ++i) {
        for (usize e = 0; e < weights[i].size(); ++e) {
            if (weights[i][e].first != t.bone) continue;
            const f32 w = weights[i][e].second;
            const f32 s = std::clamp(glm::dot(positions[i] - t.a, ab) / len2, 0.0f, 1.0f) * n;
            const u32 k = (std::min)(static_cast<u32>(s), count - 1);
            const f32 up = s - static_cast<f32>(k);
            weights[i][e] = {joint_of(k), w * (1.0f - up)};
            if (up > 0.0f) weights[i].push_back({joint_of(k + 1), w * up});
            break;
        }
    }
}

std::vector<u32> split_uv_seams(SkinnedMeshData& mesh, std::span<const std::array<f32, 2>> uvs,
                                std::span<const std::array<u32, 3>> uv_triangles) {
    const u32 n = static_cast<u32>(mesh.positions.size());
    constexpr u32 kNone = ~0u;
    std::vector<std::vector<std::pair<u32, u32>>> seen(n); // (uv, vertex)
    std::vector<u32> copy_of, uv_of(n, kNone);
    for (usize t = 0; t < uv_triangles.size(); ++t) {
        for (usize k = 0; k < 3; ++k) {
            u32& index = mesh.indices[t * 3 + k];
            const u32 v = index, uv = uv_triangles[t][k];
            const auto it = std::ranges::find(seen[v], uv, &std::pair<u32, u32>::first);
            if (it != seen[v].end()) {
                index = it->second;
                continue;
            }
            if (!seen[v].empty()) {
                index = n + static_cast<u32>(copy_of.size());
                copy_of.push_back(v);
                uv_of.push_back(uv);
            } else {
                uv_of[v] = uv;
            }
            seen[v].push_back({uv, index});
        }
    }
    for (const u32 v : copy_of) {
        mesh.positions.push_back(Vec3(mesh.positions[v]));
        mesh.normals.push_back(Vec3(mesh.normals[v]));
        mesh.joints.push_back(std::array<u32, 4>(mesh.joints[v]));
        mesh.weights.push_back(Vec4(mesh.weights[v]));
    }
    mesh.uvs.resize(mesh.positions.size(), Vec2(0.0f));
    for (usize v = 0; v < uv_of.size(); ++v) {
        if (uv_of[v] != kNone) mesh.uvs[v] = Vec2(uvs[uv_of[v]][0], uvs[uv_of[v]][1]);
    }
    return copy_of;
}

void rebind_correctives(PoseCorrectives& c, f32 scale, std::span<const ArmTurn> turns) {
    for (usize e = 0; e < c.entry_vertex.size(); ++e) {
        Vec3 d = c.entry_offset[e] * scale;
        for (const ArmTurn& t : turns) {
            const f32 b = t.blend[c.entry_vertex[e]];
            if (b > 0.0f) d = glm::mix(d, t.q * d, b);
        }
        c.entry_offset[e] = d;
    }
    for (CorrectiveSlot& s : c.slots) { // E = a^-1 * rel * b with a, b in the bind pose
        for (const ArmTurn& t : turns) {
            if (s.parent >= 0 && t.joints[static_cast<usize>(s.parent)]) s.a = glm::normalize(t.q * s.a);
            if (s.joint >= 0 && t.joints[static_cast<usize>(s.joint)]) s.b = glm::normalize(t.q * s.b);
        }
    }
}

} // namespace yr::animation::character_detail
