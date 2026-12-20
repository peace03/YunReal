#include "yunreal/animation/character_rig.hpp"

#include "yunreal/animation/clip_edit.hpp"

#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

[[nodiscard]] Mat4 trs(const JointPose& p) noexcept {
    Mat4 m = glm::mat4_cast(glm::normalize(p.rotation));
    m[0] *= p.scale.x;
    m[1] *= p.scale.y;
    m[2] *= p.scale.z;
    m[3] = Vec4(p.translation, 1.0f);
    return m;
}

[[nodiscard]] Quat rotation_of(const Mat4& m) noexcept {
    Mat3 r(m);
    for (int c = 0; c < 3; ++c) {
        const f32 l = glm::length(r[c]);
        if (l > 1e-12f) r[c] /= l;
    }
    return glm::normalize(glm::quat_cast(r));
}

[[nodiscard]] Vec3 safe_normalize(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-8f ? v / l : fallback;
}

} // namespace

Result<CharacterDesc> parse_character_desc(std::string_view json) {
    CharacterDesc d{};
    const std::string text(json);
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(d, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .character.json.", glz::format_error(ec, text));
    }
    if (d.version != 1) return make_error(ErrorCode::InvalidArgument, "Unsupported .character.json version.");
    return d;
}

Result<std::string> write_character_desc(const CharacterDesc& desc) {
    std::string out;
    if (auto ec = glz::write<glz::opts{.prettify = true}>(desc, out); ec) {
        return make_error(ErrorCode::InvalidArgument, "Failed to write .character.json.");
    }
    return out;
}

f32 twist_angle(const Quat& q, const Vec3& axis) noexcept {
    const Vec3 v(q.x, q.y, q.z);
    const f32 p = glm::dot(v, axis);
    // Twist quaternion = normalize(w, p * axis); its angle is 2 atan2(p, w) wrapped to [-pi, pi].
    f32 a = 2.0f * std::atan2(p, q.w);
    constexpr f32 kPi = 3.14159265358979f;
    if (a > kPi) a -= 2.0f * kPi;
    if (a < -kPi) a += 2.0f * kPi;
    return a;
}

i32 CharacterRig::find(std::string_view name) const noexcept { return find_joint(joints_, name); }

Result<CharacterRig> CharacterRig::create(const GltfRig& rig, const CharacterDesc& desc) {
    CharacterRig r;
    r.desc_ = desc;
    r.joints_ = rig.skin.joints;
    const usize n = r.joints_.size();
    if (n == 0 || n > 1024) return make_error(ErrorCode::InvalidArgument, "Character rig needs 1..1024 joints.");
    r.parents_.resize(n);
    for (usize j = 0; j < n; ++j) {
        r.parents_[j] = r.joints_[j].parent;
        if (r.parents_[j] >= static_cast<i32>(j)) {
            return make_error(ErrorCode::InvalidArgument, "Character rig parents must precede children.");
        }
    }
    r.inverse_bind_ = rig.skin.inverse_bind_matrices;
    std::vector<JointPose> rest(n);
    for (usize j = 0; j < n; ++j) {
        rest[j] = {r.joints_[j].translation, r.joints_[j].rotation, r.joints_[j].scale};
    }
    r.rest_model_.resize(n);
    r.local_to_model(rest, r.rest_model_);
    if (r.inverse_bind_.size() != n) {
        r.inverse_bind_.resize(n);
        for (usize j = 0; j < n; ++j) r.inverse_bind_[j] = glm::inverse(r.rest_model_[j]);
    }
    const auto need = [&](std::string_view name, u32& out) -> Result<void> {
        const i32 j = r.find(name);
        if (j < 0) return make_error(ErrorCode::InvalidArgument, "Character joint not in the rig: " + std::string(name));
        out = static_cast<u32>(j);
        return {};
    };
    if (auto e = need(desc.root, r.root_); !e) return std::unexpected(e.error());
    if (auto e = need(desc.pelvis, r.pelvis_); !e) return std::unexpected(e.error());
    for (const auto& s : desc.spine) {
        u32 j = 0;
        if (auto e = need(s, j); !e) return std::unexpected(e.error());
        r.spine_.push_back(j);
    }
    for (const auto& f : desc.feet) {
        Foot ft{};
        for (auto [name, dst] : {std::pair{&f.thigh, &ft.thigh}, std::pair{&f.calf, &ft.calf},
                                 std::pair{&f.foot, &ft.foot}, std::pair{&f.ball, &ft.ball}}) {
            if (auto e = need(*name, *dst); !e) return std::unexpected(e.error());
        }
        r.feet_.push_back(ft);
    }
    for (const auto& t : desc.twists) {
        Twist tw{};
        tw.ratio = t.ratio;
        if (auto e = need(t.name, tw.joint); !e) return std::unexpected(e.error());
        if (auto e = need(t.bone, tw.bone); !e) return std::unexpected(e.error());
        if (auto e = need(t.driver, tw.driver); !e) return std::unexpected(e.error());
        if (r.parents_[tw.joint] != static_cast<i32>(tw.bone)) {
            return make_error(ErrorCode::InvalidArgument, "Twist joint must be a child of its bone: " + t.name);
        }
        const i32 dp = r.parents_[tw.driver];
        if (dp < 0) return make_error(ErrorCode::InvalidArgument, "Twist driver needs a parent: " + t.driver);
        tw.driver_parent = static_cast<u32>(dp);
        // Bone axis (model space, rest): from the bone joint to its twist child's bone end. The
        // driver child (hand) when the driver is a child, else the first non-twist child.
        Vec3 axis_model(0.0f, 1.0f, 0.0f);
        i32 end = -1;
        if (tw.driver != tw.bone) {
            end = static_cast<i32>(tw.driver);
        } else {
            for (usize c = 0; c < n; ++c) {
                if (r.parents_[c] == static_cast<i32>(tw.bone) && c != tw.joint) {
                    bool is_twist = false;
                    for (const auto& o : desc.twists) is_twist = is_twist || o.name == r.joints_[c].name;
                    if (!is_twist) {
                        end = static_cast<i32>(c);
                        break;
                    }
                }
            }
        }
        if (end >= 0) {
            axis_model = safe_normalize(Vec3(r.rest_model_[static_cast<usize>(end)][3]) - Vec3(r.rest_model_[tw.bone][3]),
                                        axis_model);
        }
        tw.axis_driver_parent = safe_normalize(glm::inverse(rotation_of(r.rest_model_[tw.driver_parent])) * axis_model, axis_model);
        tw.axis_bone = safe_normalize(glm::inverse(rotation_of(r.rest_model_[tw.bone])) * axis_model, axis_model);
        tw.rest_rel = glm::normalize(glm::inverse(rotation_of(r.rest_model_[tw.driver_parent])) *
                                     rotation_of(r.rest_model_[tw.driver]));
        r.twists_.push_back(tw);
    }
    return r;
}

void CharacterRig::sample(const ClipDesc& clip, f32 time_sec, std::span<JointPose> out_local) const noexcept {
    const usize n = (std::min)(out_local.size(), joints_.size());
    const f32 t = std::clamp(time_sec, 0.0f, clip.duration_sec);
    for (usize j = 0; j < n; ++j) {
        const JointDesc& b = joints_[j];
        if (j >= clip.tracks.size()) {
            out_local[j] = {b.translation, b.rotation, b.scale};
            continue;
        }
        const JointTrack& tr = clip.tracks[j];
        out_local[j].translation = sample_vec3_keys(tr.translations, t, b.translation);
        out_local[j].rotation = sample_quat_keys(tr.rotations, t, b.rotation);
        out_local[j].scale = sample_vec3_keys(tr.scales, t, b.scale);
    }
}

void CharacterRig::blend(std::span<const JointPose> a, std::span<const JointPose> b, f32 w,
                         std::span<JointPose> out) noexcept {
    const usize n = (std::min)({a.size(), b.size(), out.size()});
    for (usize j = 0; j < n; ++j) {
        Quat qb = b[j].rotation;
        if (glm::dot(a[j].rotation, qb) < 0.0f) qb = -qb;
        out[j].translation = glm::mix(a[j].translation, b[j].translation, w);
        out[j].rotation = glm::normalize(glm::mix(a[j].rotation, qb, w)); // nlerp, like ozz blending
        out[j].scale = glm::mix(a[j].scale, b[j].scale, w);
    }
}

void CharacterRig::local_to_model(std::span<const JointPose> local, std::span<Mat4> out_model) const noexcept {
    const usize n = (std::min)({local.size(), out_model.size(), parents_.size()});
    for (usize j = 0; j < n; ++j) {
        const Mat4 l = trs(local[j]);
        out_model[j] = parents_[j] < 0 ? l : out_model[static_cast<usize>(parents_[j])] * l;
    }
}

void CharacterRig::apply_twist(std::span<Mat4> model) const noexcept {
    for (const Twist& t : twists_) {
        const Quat parent_rot = rotation_of(model[t.driver_parent]);
        const Quat driver_rot = rotation_of(model[t.driver]);
        // Driver rotation relative to its parent, relative to the rest relation.
        const Quat rel = glm::normalize(glm::inverse(t.rest_rel) * (glm::inverse(parent_rot) * driver_rot));
        const f32 angle = twist_angle(rel, glm::normalize(glm::inverse(t.rest_rel) * t.axis_driver_parent)) * t.ratio;
        // Twist joint = bone frame rolled by angle about the bone axis, at its rest offset.
        const Mat4 local_rest = glm::inverse(rest_model_[t.bone]) * rest_model_[t.joint];
        const Mat4 roll = glm::mat4_cast(glm::angleAxis(angle, t.axis_bone));
        model[t.joint] = model[t.bone] * roll * local_rest;
    }
}

void CharacterRig::apply_rigid_twist(std::span<Mat4> model) const noexcept {
    for (const Twist& t : twists_) {
        model[t.joint] = model[t.bone] * (glm::inverse(rest_model_[t.bone]) * rest_model_[t.joint]);
    }
}

void CharacterRig::palette(std::span<const Mat4> model, std::span<Mat4> out) const noexcept {
    const usize n = (std::min)({model.size(), out.size(), inverse_bind_.size()});
    for (usize j = 0; j < n; ++j) out[j] = model[j] * inverse_bind_[j];
}

JointPose CharacterRig::model_to_local(std::span<const Mat4> model, u32 joint) const noexcept {
    const i32 p = parents_[joint];
    const Mat4 l = p < 0 ? model[joint] : glm::inverse(model[static_cast<usize>(p)]) * model[joint];
    JointPose out{};
    out.translation = Vec3(l[3]);
    out.scale = Vec3(glm::length(Vec3(l[0])), glm::length(Vec3(l[1])), glm::length(Vec3(l[2])));
    out.rotation = rotation_of(l);
    return out;
}

Result<void> skin_vertices_dqs(std::span<const Mat4> palette, const SkinnedMeshData& mesh,
                               std::vector<Vec3>& out_positions) {
    const usize n = mesh.positions.size();
    if (mesh.joints.size() != n || mesh.weights.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "DQS: mesh arrays differ in size.");
    }
    struct Dq {
        Quat real;
        Quat dual;
    };
    std::vector<Dq> dq(palette.size());
    for (usize j = 0; j < palette.size(); ++j) {
        const Quat r = rotation_of(palette[j]);
        const Vec3 t(palette[j][3]);
        const Quat tq(0.0f, t.x, t.y, t.z);
        dq[j] = {r, (tq * r) * 0.5f};
    }
    out_positions.resize(n);
    for (usize i = 0; i < n; ++i) {
        Quat real(0.0f, 0.0f, 0.0f, 0.0f);
        Quat dual(0.0f, 0.0f, 0.0f, 0.0f);
        const Quat pivot = dq[mesh.joints[i][0] < dq.size() ? mesh.joints[i][0] : 0].real;
        for (int k = 0; k < 4; ++k) {
            const f32 w = mesh.weights[i][k];
            const u32 j = mesh.joints[i][static_cast<usize>(k)];
            if (w == 0.0f) continue;
            if (j >= dq.size()) return make_error(ErrorCode::InvalidArgument, "DQS: joint index past the palette.");
            const f32 s = glm::dot(pivot, dq[j].real) < 0.0f ? -w : w; // shortest path (antipodality)
            real = real + dq[j].real * s;
            dual = dual + dq[j].dual * s;
        }
        const f32 len = glm::length(real);
        if (len < 1e-8f) {
            out_positions[i] = mesh.positions[i];
            continue;
        }
        real = real / len;
        dual = dual / len;
        const Vec3 p = real * mesh.positions[i];
        const Quat t = (dual * glm::conjugate(real)) * 2.0f;
        out_positions[i] = p + Vec3(t.x, t.y, t.z);
    }
    return {};
}

} // namespace yr::animation
