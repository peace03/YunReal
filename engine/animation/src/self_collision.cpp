#include "yunreal/animation/self_collision.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace yr::animation {

namespace {

constexpr f32 kMaxTurn = 1.0f; ///< rad
const Quat kIdentity(1.0f, 0.0f, 0.0f, 0.0f);

[[nodiscard]] Vec3 at(const CharacterRig& rig, i32 j) { return Vec3(rig.rest_model()[static_cast<usize>(j)][3]); }

/// Joint with the largest weight; a twist joint counts as its bone.
[[nodiscard]] std::vector<u32> dominant_joints(const CharacterRig& rig, const SkinnedMeshData& mesh) {
    std::vector<u32> bone(rig.joint_count());
    for (u32 j = 0; j < rig.joint_count(); ++j) bone[j] = j;
    for (const auto& t : rig.twists()) bone[t.joint] = t.bone;
    std::vector<u32> out(mesh.positions.size());
    for (usize v = 0; v < out.size(); ++v) {
        int best = 0;
        for (int k = 1; k < 4; ++k) best = mesh.weights[v][k] > mesh.weights[v][best] ? k : best;
        out[v] = bone[mesh.joints[v][static_cast<usize>(best)]];
    }
    return out;
}

/// The joint and everything below it.
[[nodiscard]] std::vector<u8> below(const CharacterRig& rig, i32 j) {
    std::vector<u8> m(rig.joint_count(), 0);
    if (j < 0) return m;
    m[static_cast<usize>(j)] = 1;
    for (usize k = static_cast<usize>(j) + 1; k < m.size(); ++k) {
        const i32 p = rig.parents()[k];
        if (p >= 0 && m[static_cast<usize>(p)]) m[k] = 1;
    }
    return m;
}

[[nodiscard]] f32 quantile(std::vector<f32>& v, f32 q) {
    const auto k = static_cast<std::ptrdiff_t>(q * static_cast<f32>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[static_cast<usize>(k)];
}

[[nodiscard]] Quat turn_between(const Vec3& from, const Vec3& to) noexcept {
    const Vec3 axis = glm::cross(from, to);
    const f32 s = glm::length(axis);
    return s < 1e-9f ? kIdentity : glm::angleAxis(std::atan2(s, glm::dot(from, to)), axis / s);
}

/// Ellipses across part.a..end from the bind vertices that `use` accepts near each knot.
template <typename Use> [[nodiscard]] bool fit_part(const SkinnedMeshData& mesh, const Vec3& end, const Use& use, BodyPart& part) {
    part.length = glm::length(end - part.a);
    if (part.length < 1e-4f) return false;
    part.axis = (end - part.a) / part.length;
    const Vec3 across = std::abs(part.axis.x) < 0.7f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
    part.side = glm::normalize(across - part.axis * glm::dot(across, part.axis));
    part.front = glm::cross(part.side, part.axis);
    const f32 step = part.length / static_cast<f32>(BodyPart::kKnots - 1);
    const f32 reach = (std::max)(step, 0.02f);
    for (u32 k = 0; k < BodyPart::kKnots; ++k) {
        std::vector<f32> xs, zs;
        for (usize v = 0; v < mesh.positions.size(); ++v) {
            if (!use(v)) continue;
            const Vec3 d = mesh.positions[v] - part.a;
            if (std::abs(glm::dot(d, part.axis) - step * static_cast<f32>(k)) > reach) continue;
            xs.push_back(glm::dot(d, part.side));
            zs.push_back(glm::dot(d, part.front));
        }
        if (xs.size() < 6) {
            if (k == 0) return false;
            part.knots[k] = part.knots[k - 1];
            continue;
        }
        const f32 x0 = quantile(xs, 0.03f), x1 = quantile(xs, 0.97f), z0 = quantile(zs, 0.03f), z1 = quantile(zs, 0.97f);
        part.knots[k] = {(x0 + x1) * 0.5f, (z0 + z1) * 0.5f, (std::max)((x1 - x0) * 0.5f, 0.01f), (std::max)((z1 - z0) * 0.5f, 0.01f)};
    }
    return true;
}

/// Signed distance to one swept ellipse in its bind space (first-order ellipse distance).
[[nodiscard]] f32 part_distance(const BodyPart& b, const Vec3& p, Vec3& n) noexcept {
    const Vec3 d = p - b.a;
    const f32 h = glm::dot(d, b.axis);
    const f32 hc = std::clamp(h, 0.0f, b.length);
    const f32 u = b.length > 1e-6f ? hc / b.length * static_cast<f32>(BodyPart::kKnots - 1) : 0.0f;
    const u32 k = (std::min)(static_cast<u32>(u), BodyPart::kKnots - 2);
    const f32 t = u - static_cast<f32>(k);
    const auto& lo = b.knots[k];
    const auto& hi = b.knots[k + 1];
    const f32 rx = glm::mix(lo.rx, hi.rx, t), rz = glm::mix(lo.rz, hi.rz, t);
    const Vec2 q(glm::dot(d, b.side) - glm::mix(lo.cx, hi.cx, t), glm::dot(d, b.front) - glm::mix(lo.cz, hi.cz, t));
    const f32 over = h - hc; // past an end of the bone
    const Vec2 s(q.x / rx, q.y / rz);
    const f32 k0 = glm::length(s);
    const Vec2 g(q.x / (rx * rx), q.y / (rz * rz));
    const f32 k1 = glm::length(g);
    f32 across = k1 > 1e-6f ? k0 * (k0 - 1.0f) / k1 : -(std::min)(rx, rz);
    const Vec2 dir = k1 > 1e-6f ? g / k1 : Vec2(1.0f, 0.0f);
    n = b.side * dir.x + b.front * dir.y;
    if (over == 0.0f) return across;
    if (across <= 0.0f) return std::abs(over); // beyond the cap: never inside
    return std::hypot(across, over);
}

} // namespace

SelfCollision SelfCollision::fit(const CharacterRig& rig, const SkinnedMeshData& mesh) {
    SelfCollision out;
    const std::vector<u32> dom = dominant_joints(rig, mesh);
    std::vector<u8> arm(rig.joint_count(), 0);
    for (const char* s : {"upperarm_l", "upperarm_r"}) {
        const auto m = below(rig, rig.find(s));
        for (usize j = 0; j < arm.size(); ++j) arm[j] |= m[j];
    }
    std::vector<f32> arm_weight(mesh.positions.size(), 0.0f);
    for (usize v = 0; v < arm_weight.size(); ++v) {
        for (int k = 0; k < 4; ++k) {
            if (arm[mesh.joints[v][static_cast<usize>(k)]]) arm_weight[v] += mesh.weights[v][k];
        }
    }
    struct Bone {
        const char* joint;
        const char* end;
    };
    for (const Bone& b : {Bone{"pelvis", "spine_01"}, Bone{"spine_01", "spine_02"}, Bone{"spine_02", "spine_03"}, Bone{"spine_03", "neck_01"},
                          Bone{"thigh_l", "calf_l"}, Bone{"thigh_r", "calf_r"}}) {
        const i32 j = rig.find(b.joint), e = rig.find(b.end);
        if (j < 0 || e < 0 || glm::length(at(rig, e) - at(rig, j)) < 1e-4f) continue;
        BodyPart part{.joint = static_cast<u32>(j), .a = at(rig, j)};
        const std::string_view name = b.joint;
        const Vec3 end = at(rig, e);
        if (name == "pelvis") { // from the crotch up: the hips are below the pelvis joint
            const i32 th = rig.find("thigh_l");
            if (th >= 0) part.a.y = (std::min)(part.a.y, at(rig, th).y);
        }
        const bool thigh = name.starts_with("thigh");
        const auto near_bone = [&](usize v) { return arm_weight[v] <= 0.25f && (!thigh || dom[v] == static_cast<u32>(j)); };
        if (fit_part(mesh, end, near_bone, part)) out.parts_.push_back(part);
    }
    for (const char* s : {"l", "r"}) {
        const std::string x = s;
        const i32 up = rig.find("upperarm_" + x), lo = rig.find("lowerarm_" + x), hand = rig.find("hand_" + x);
        if (up < 0 || lo < 0 || hand < 0) continue;
        ArmChain chain{.shoulder = static_cast<u32>(up)};
        const i32 finger = rig.find("middle_02_" + x);
        const Vec3 pu = at(rig, up), pl = at(rig, lo), ph = at(rig, hand);
        const Vec3 tip = finger >= 0 ? at(rig, finger) : ph + (ph - pl) * 0.45f;
        // Median distance of the skin around the bone point.
        const auto add = [&](i32 joint, const Vec3& a, const Vec3& b, f32 u, f32 scale) {
            const Vec3 axis = glm::normalize(b - a), c = glm::mix(a, b, u);
            std::vector<f32> r;
            for (usize v = 0; v < mesh.positions.size(); ++v) {
                if (dom[v] != static_cast<u32>(joint)) continue;
                const Vec3 d = mesh.positions[v] - c;
                const f32 h = glm::dot(d, axis);
                if (std::abs(h) < 0.03f) r.push_back(glm::length(d - axis * h));
            }
            if (!r.empty()) chain.spheres.push_back({static_cast<u32>(joint), c, quantile(r, 0.5f) * scale});
        };
        add(up, pu, pl, 0.6f, 1.0f);
        add(up, pu, pl, 0.8f, 1.0f);
        for (const f32 u : {0.05f, 0.25f, 0.45f, 0.65f, 0.85f}) add(lo, pl, ph, u, 1.0f);
        for (const f32 u : {0.1f, 0.5f, 0.9f}) add(hand, ph, tip, u, 0.6f); // the palm is flatter than it is wide
        const i32 thumb = rig.find("thumb_02_" + x), thumb_tip = rig.find("thumb_03_" + x);
        if (thumb >= 0 && thumb_tip >= 0) {
            const Vec3 t0 = at(rig, thumb), t1 = at(rig, thumb_tip);
            if (glm::length(t1 - t0) > 1e-4f) {
                add(thumb, t0, t1, 0.3f, 1.0f);
                add(thumb_tip, t0, t1, 1.5f, 1.0f);
            }
        }
        if (chain.spheres.empty()) continue;
        // The other hand can reach this shoulder and upper arm.
        const i32 clavicle = rig.find("clavicle_" + x);
        const auto shoulder_skin = [&](usize v) { return dom[v] == static_cast<u32>(up) || (clavicle >= 0 && dom[v] == static_cast<u32>(clavicle)); };
        const i32 own = static_cast<i32>(out.arms_.size());
        BodyPart cap{.joint = static_cast<u32>(clavicle), .arm = own, .a = clavicle >= 0 ? at(rig, clavicle) : pu};
        if (clavicle >= 0 && fit_part(mesh, pu, shoulder_skin, cap)) out.parts_.push_back(cap);
        BodyPart upper{.joint = static_cast<u32>(up), .arm = own, .a = pu};
        if (fit_part(mesh, pl, shoulder_skin, upper)) out.parts_.push_back(upper);
        out.arms_.push_back(std::move(chain));
        out.shoulders_.push_back(pu);
    }
    return out;
}

f32 SelfCollision::distance(u32 arm, std::span<const Mat4> palette, const Vec3& p, Vec3& outward) const noexcept {
    f32 best = std::numeric_limits<f32>::max();
    for (const BodyPart& b : parts_) {
        if (b.arm == static_cast<i32>(arm)) continue;
        const Mat4& m = palette[b.joint];
        const Mat3 r(m); // rigid palette
        Vec3 n(0.0f);
        const f32 d = part_distance(b, glm::transpose(r) * (p - Vec3(m[3])), n);
        if (d < best) {
            best = d;
            outward = r * n;
        }
    }
    return best;
}

f32 SelfCollision::depth(u32 arm, std::span<const Mat4> palette, const Quat& q) const noexcept {
    const ArmChain& c = arms_[arm];
    const Vec3 pivot(palette[c.shoulder] * Vec4(shoulders_[arm], 1.0f));
    f32 deepest = 0.0f;
    for (const ArmSphere& s : c.spheres) {
        Vec3 n(0.0f);
        const Vec3 p = pivot + q * (Vec3(palette[s.joint] * Vec4(s.centre, 1.0f)) - pivot);
        deepest = (std::max)(deepest, s.radius - distance(arm, palette, p, n));
    }
    return deepest;
}

Quat SelfCollision::solve(u32 arm, std::span<const Mat4> palette, f32& depth) const noexcept {
    const ArmChain& c = arms_[arm];
    const Vec3 pivot(palette[c.shoulder] * Vec4(shoulders_[arm], 1.0f));
    // Pushing the deepest sphere out can push another one in (chest against the other shoulder): keep the best turn seen.
    Quat total = kIdentity, best = kIdentity;
    f32 least = std::numeric_limits<f32>::max();
    depth = 0.0f;
    for (int iteration = 0; iteration < 24; ++iteration) {
        f32 deepest = 0.0f;
        Vec3 from(0.0f), push(0.0f);
        for (const ArmSphere& s : c.spheres) {
            Vec3 n(0.0f);
            const Vec3 p = pivot + total * (Vec3(palette[s.joint] * Vec4(s.centre, 1.0f)) - pivot);
            const f32 d = s.radius - distance(arm, palette, p, n);
            if (d > deepest) {
                deepest = d;
                from = p - pivot;
                push = n * d;
            }
        }
        if (iteration == 0) depth = deepest;
        if (deepest < least) {
            least = deepest;
            best = total;
        }
        if (deepest < 5e-4f) break;
        total = glm::normalize(turn_between(from, from + push) * total);
        const f32 angle = 2.0f * std::acos(std::clamp(std::abs(total.w), 0.0f, 1.0f));
        if (angle > kMaxTurn) total = glm::slerp(kIdentity, total, kMaxTurn / angle);
    }
    return best;
}

SelfPenetration measure_self_penetration(const CharacterRig& rig, const SkinnedMeshData& mesh, std::span<const Vec3> posed) {
    SelfPenetration out;
    const std::vector<u32> dom = dominant_joints(rig, mesh);
    std::vector<u8> arm_joint(rig.joint_count(), 0), forearm(rig.joint_count(), 0);
    std::vector<u8> tested(posed.size(), 0);
    for (const char* s : {"l", "r"}) {
        const std::string x = s;
        const i32 up = rig.find("upperarm_" + x), lo = rig.find("lowerarm_" + x);
        if (up < 0 || lo < 0) continue;
        const auto a = below(rig, up), f = below(rig, lo);
        for (usize j = 0; j < a.size(); ++j) {
            arm_joint[j] |= a[j];
            forearm[j] |= f[j];
        }
        const Vec3 pu = at(rig, up), bone = at(rig, lo) - pu;
        for (usize v = 0; v < posed.size(); ++v) {
            if (dom[v] == static_cast<u32>(up) && glm::dot(mesh.positions[v] - pu, bone) > 0.5f * glm::dot(bone, bone)) tested[v] = 1;
        }
    }
    std::vector<u32> tris;
    std::vector<u32> body;
    for (usize v = 0; v < posed.size(); ++v) {
        if (forearm[dom[v]]) tested[v] = 1;
        if (!arm_joint[dom[v]]) body.push_back(static_cast<u32>(v));
    }
    Vec3 lo(std::numeric_limits<f32>::max()), hi(-lo);
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const u32 i[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        if (arm_joint[dom[i[0]]] && arm_joint[dom[i[1]]] && arm_joint[dom[i[2]]]) continue;
        for (const u32 k : i) {
            tris.push_back(k);
            lo = glm::min(lo, posed[k]);
            hi = glm::max(hi, posed[k]);
        }
    }
    for (usize v = 0; v < posed.size(); ++v) {
        if (!tested[v]) continue;
        ++out.arm_vertices;
        const Vec3& p = posed[v];
        if (glm::any(glm::lessThan(p, lo)) || glm::any(glm::greaterThan(p, hi))) continue;
        f64 solid = 0.0;
        for (usize t = 0; t < tris.size(); t += 3) {
            const Vec3 a = posed[tris[t]] - p, b = posed[tris[t + 1]] - p, c = posed[tris[t + 2]] - p;
            const f32 la = glm::length(a), lb = glm::length(b), lc = glm::length(c);
            solid += std::atan2(glm::dot(a, glm::cross(b, c)), la * lb * lc + glm::dot(a, b) * lc + glm::dot(b, c) * la + glm::dot(c, a) * lb);
        }
        if (solid / (2.0 * 3.14159265358979) < 0.5) continue; // 2 * atan2 / 4 pi
        ++out.inside;
        f32 nearest = std::numeric_limits<f32>::max();
        for (const u32 b : body) nearest = (std::min)(nearest, glm::distance(posed[b], p));
        out.max_depth_m = (std::max)(out.max_depth_m, nearest);
    }
    return out;
}

} // namespace yr::animation
