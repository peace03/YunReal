// Synthetic humanoid and helpers shared by the character tests.
#pragma once

#include "yunreal/animation/character_conditioner.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace yr::animation {

/// Synthetic humanoid in a T-pose: 25 joints with the MPFB game_engine names, a tube per bone.
inline CharacterSource synthetic_tpose() {
    CharacterSource s{.name = "synthetic",
                      .license = {.spdx = "self-generated", .author = "YunReal item 202",
                                  .basis = "procedural tubes per bone in this test (no third-party input)"}};
    const auto add = [&](const char* name, i32 parent, Vec3 head, Vec3 tail) {
        s.joints.push_back({.name = name, .parent = parent, .head = {head.x, head.y, head.z}, .tail = {tail.x, tail.y, tail.z}});
        return static_cast<i32>(s.joints.size() - 1);
    };
    const i32 root = add("Root", -1, {0, 0, 0}, {0, 0.1f, 0});
    const i32 pelvis = add("pelvis", root, {0, 0.95f, 0}, {0, 1.05f, 0});
    const i32 s1 = add("spine_01", pelvis, {0, 1.05f, 0}, {0, 1.2f, 0});
    const i32 s2 = add("spine_02", s1, {0, 1.2f, 0}, {0, 1.35f, 0});
    const i32 s3 = add("spine_03", s2, {0, 1.35f, 0}, {0, 1.5f, 0});
    const i32 neck = add("neck_01", s3, {0, 1.5f, 0}, {0, 1.6f, 0});
    add("head", neck, {0, 1.6f, 0}, {0, 1.8f, 0});
    for (int side = 0; side < 2; ++side) {
        const f32 sx = side == 0 ? 1.0f : -1.0f;
        const std::string x = side == 0 ? "_l" : "_r";
        const i32 cl = add(("clavicle" + x).c_str(), s3, {0.05f * sx, 1.45f, 0}, {0.18f * sx, 1.45f, 0});
        const i32 up = add(("upperarm" + x).c_str(), cl, {0.18f * sx, 1.45f, 0}, {0.46f * sx, 1.45f, 0});
        const i32 lo = add(("lowerarm" + x).c_str(), up, {0.46f * sx, 1.45f, 0}, {0.72f * sx, 1.45f, 0});
        add(("hand" + x).c_str(), lo, {0.72f * sx, 1.45f, 0}, {0.82f * sx, 1.45f, 0});
        const i32 th = add(("thigh" + x).c_str(), pelvis, {0.1f * sx, 0.95f, 0}, {0.1f * sx, 0.52f, 0});
        const i32 ca = add(("calf" + x).c_str(), th, {0.1f * sx, 0.52f, 0}, {0.1f * sx, 0.09f, 0});
        const i32 fo = add(("foot" + x).c_str(), ca, {0.1f * sx, 0.09f, 0}, {0.1f * sx, 0.03f, 0.12f});
        add(("ball" + x).c_str(), fo, {0.1f * sx, 0.03f, 0.12f}, {0.1f * sx, 0.03f, 0.2f});
    }
    // Tube per bone (8 around, 9 along), weights blended into the child joint near the bone end.
    const usize nj = s.joints.size();
    for (usize j = 1; j < nj; ++j) {
        const Vec3 a(s.joints[j].head[0], s.joints[j].head[1], s.joints[j].head[2]);
        const Vec3 b(s.joints[j].tail[0], s.joints[j].tail[1], s.joints[j].tail[2]);
        i32 child = -1;
        for (usize c = j + 1; c < nj; ++c) {
            if (s.joints[c].parent == static_cast<i32>(j)) {
                child = static_cast<i32>(c);
                break;
            }
        }
        const Vec3 d = glm::normalize(b - a);
        Vec3 p1 = glm::normalize(glm::cross(d, std::abs(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)));
        const Vec3 p2 = glm::cross(d, p1);
        const f32 r = j <= 6 ? 0.1f : 0.04f;
        const u32 base = static_cast<u32>(s.positions.size());
        for (int k = 0; k <= 8; ++k) {
            const f32 u = static_cast<f32>(k) / 8.0f;
            for (int m = 0; m < 8; ++m) {
                const f32 ang = static_cast<f32>(m) / 8.0f * 6.28318530717959f;
                const Vec3 p = a + (b - a) * u + (p1 * std::cos(ang) + p2 * std::sin(ang)) * r;
                s.positions.push_back({p.x, p.y, p.z});
                const f32 wc = child >= 0 ? 0.5f * std::clamp((u - 0.75f) / 0.25f, 0.0f, 1.0f) : 0.0f;
                std::vector<std::array<f32, 2>> inf{{static_cast<f32>(j), 1.0f - wc}};
                if (wc > 0.0f) inf.push_back({static_cast<f32>(child), wc});
                s.influences.push_back(inf);
            }
        }
        for (u32 k = 0; k < 8; ++k) {
            for (u32 m = 0; m < 8; ++m) {
                const u32 i0 = base + k * 8 + m, i1 = base + k * 8 + (m + 1) % 8;
                const u32 i2 = i0 + 8, i3 = i1 + 8;
                s.triangles.push_back({i0, i2, i1});
                s.triangles.push_back({i1, i2, i3});
            }
        }
    }
    return s;
}

inline GltfRig as_rig(const ConditionedCharacter& c) {
    return GltfRig{.skin = {.joints = c.rig.joints, .inverse_bind_matrices = c.rig.inverse_bind},
                   .clips = c.rig.clips, .meshes = {c.rig.mesh}};
}

inline const ClipDesc* clip_named(const GltfRig& r, const char* name) {
    for (const auto& c : r.clips) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

} // namespace yr::animation
