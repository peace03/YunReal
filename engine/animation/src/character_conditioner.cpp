#include "yunreal/animation/character_conditioner.hpp"

#include "character_clips_internal.hpp"
#include "character_surface_internal.hpp"
#include "yunreal/animation/rig_qa.hpp"

#include <glaze/glaze.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

namespace yr::animation {

using character_detail::Humanoid;

namespace {

constexpr f32 kPi = 3.14159265358979f;

using Sparse = std::vector<std::pair<u32, f32>>;

[[nodiscard]] Vec3 v3(const std::array<f32, 3>& a) noexcept { return {a[0], a[1], a[2]}; }

[[nodiscard]] f32 smooth(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

/// Angle (deg) of the upper arm below the horizontal plane.
[[nodiscard]] f32 arm_angle_deg(const Vec3& shoulder, const Vec3& elbow) noexcept {
    const Vec3 d = elbow - shoulder;
    const f32 l = glm::length(d);
    return l > 1e-6f ? std::asin(std::clamp(-d.y / l, -1.0f, 1.0f)) * 180.0f / kPi : 0.0f;
}

[[nodiscard]] std::vector<Vec3> vertex_normals(std::span<const Vec3> p, std::span<const u32> idx) {
    std::vector<Vec3> n(p.size(), Vec3(0.0f));
    for (usize t = 0; t + 2 < idx.size(); t += 3) {
        const Vec3 fn = glm::cross(p[idx[t + 1]] - p[idx[t]], p[idx[t + 2]] - p[idx[t]]);
        for (int k = 0; k < 3; ++k) n[idx[t + static_cast<usize>(k)]] += fn;
    }
    for (auto& v : n) {
        const f32 l = glm::length(v);
        v = l > 1e-12f ? v / l : Vec3(0.0f, 1.0f, 0.0f);
    }
    return n;
}

/// Subtree mask of joint j (parents precede children).
[[nodiscard]] std::vector<u8> subtree(std::span<const CharacterSourceJoint> joints, u32 j) {
    std::vector<u8> m(joints.size(), 0);
    m[j] = 1;
    for (usize k = j + 1; k < joints.size(); ++k) {
        if (joints[k].parent >= 0 && m[static_cast<usize>(joints[k].parent)]) m[k] = 1;
    }
    return m;
}

struct TwistSpec {
    const char* bone;
    const char* child;
    const char* driver; ///< "" = the bone itself
    const char* name;
    f32 at;             ///< position along the bone
    bool distal;        ///< weight moves toward the bone end (forearm) or its start (upper arm, thigh)
};

constexpr TwistSpec kTwists[] = {
    {"upperarm_l", "lowerarm_l", "", "upperarm_twist_01_l", 0.25f, false},
    {"upperarm_r", "lowerarm_r", "", "upperarm_twist_01_r", 0.25f, false},
    {"lowerarm_l", "hand_l", "hand_l", "lowerarm_twist_01_l", 0.6f, true},
    {"lowerarm_r", "hand_r", "hand_r", "lowerarm_twist_01_r", 0.6f, true},
    {"thigh_l", "calf_l", "", "thigh_twist_01_l", 0.25f, false},
    {"thigh_r", "calf_r", "", "thigh_twist_01_r", 0.25f, false},
};

/// Phase J-2: retargets the chosen clips of `r` onto `anim` and appends them (twist joints: empty tracks).
[[nodiscard]] Result<void> add_retargeted_clips(const CharacterRetargetSource& r, std::span<const JointDesc> anim, usize joint_count,
                                                std::vector<ClipDesc>& clips, CharacterConditionReport& rep) {
    auto rig = load_gltf_rig(r.path, {.load_meshes = false});
    if (!rig) return std::unexpected(rig.error());
    if (!rep.retargeted) rep.retargeted.emplace();
    const auto has = [](std::span<const ClipDesc> list, const std::string& name) {
        return std::ranges::any_of(list, [&](const ClipDesc& c) { return c.name == name; });
    };
    for (const std::string& name : r.clips) {
        if (!has(rig->clips, name)) return make_error(ErrorCode::NotFound, "Retarget source has no clip " + name + ".", r.path);
    }
    for (const ClipDesc& c : rig->clips) {
        if (r.clips.empty() ? c.name.starts_with("qa_") : std::ranges::find(r.clips, c.name) == r.clips.end()) continue;
        auto rt = retarget_humanoid_clip(rig->skin.joints, c, anim, r.options);
        if (!rt) return std::unexpected(rt.error());
        rt->clip.name = r.prefix + c.name;
        rt->report.clip = rt->clip.name;
        if (has(clips, rt->clip.name)) {
            return make_error(ErrorCode::InvalidArgument, "Retargeted clip name is taken (choose another prefix): " + rt->clip.name + ".", r.path);
        }
        rt->clip.tracks.resize(joint_count);
        rep.clips.push_back(rt->clip.name);
        rep.retargeted->push_back(std::move(rt->report));
        clips.push_back(std::move(rt->clip));
    }
    return {};
}

} // namespace

namespace character_detail {

/// `<name>.provenance.json` (same keys as the Asset Conditioner's, plus the source file hashes).
struct CharacterProvenance {
    std::string format = "yun.provenance";
    std::string version = "1.0";
    std::string asset;
    std::string source;
    std::string license;
    std::string author;
    std::string source_url;
    std::string title;
    std::string basis; ///< self-generated: how it was made (item 207)
    std::string tool = "yr::animation::condition_character 1.0 (item 202)";
    std::string unit = "meters";
    f32 scale = 1.0f;
    std::vector<CharacterSourceFile> files;
    std::string modifications;
};

} // namespace character_detail

Result<CharacterSource> parse_character_source(const std::string& json) {
    CharacterSource s{};
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(s, json); ec) {
        return make_error(ErrorCode::ParseError, "Invalid character .source.json.", glz::format_error(ec, json));
    }
    return s;
}

Result<ConditionedCharacter> condition_character_source(const CharacterSource& src, const CharacterConditionOptions& o,
                                                        const PoseCorrectives* correctives) {
    const usize nv = src.positions.size();
    const usize nj = src.joints.size();
    if (auto r = validate_character_source(src, o); !r) return std::unexpected(r.error());
    if (correctives) {
        if (auto r = validate_pose_correctives(*correctives, static_cast<u32>(nj)); !r) return std::unexpected(r.error());
        if (correctives->vertex_count != nv || src.up != "y") {
            return make_error(ErrorCode::InvalidArgument, "Pose correctives need the source's vertex count and a Y-up source.");
        }
    }
    std::vector<character_detail::ArmTurn> turns;
    ConditionedCharacter out;
    CharacterConditionReport& rep = out.report;
    rep.name = o.name.empty() ? src.name : o.name;
    rep.license = src.license.spdx;

    // 1. Units and axes: meters, Y up.
    const auto to_engine = [&](const std::array<f32, 3>& a) {
        Vec3 p = v3(a) * src.unit_scale;
        if (src.up == "z") p = Vec3(p.x, p.z, -p.y);
        return p;
    };
    // Within 10 km after scaling: finite heights, extents and bone lengths downstream.
    const auto sane = [](const Vec3& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 1.0e4f &&
               std::abs(p.y) <= 1.0e4f && std::abs(p.z) <= 1.0e4f;
    };
    std::vector<Vec3> pos(nv);
    for (usize i = 0; i < nv; ++i) {
        pos[i] = to_engine(src.positions[i]);
        if (!sane(pos[i])) return make_error(ErrorCode::InvalidArgument, "Character vertex not finite / within 1e4 m: " + std::to_string(i));
    }
    std::vector<CharacterSourceJoint> joints = src.joints;
    std::vector<Vec3> head(nj), tail(nj);
    for (usize j = 0; j < nj; ++j) {
        head[j] = to_engine(joints[j].head);
        tail[j] = to_engine(joints[j].tail);
        if (!sane(head[j]) || !sane(tail[j])) {
            return make_error(ErrorCode::InvalidArgument, "Character joint head / tail not finite / within 1e4 m.", joints[j].name);
        }
    }
    std::vector<JointDesc> probe(nj);
    for (usize j = 0; j < nj; ++j) probe[j] = {.name = joints[j].name, .parent = joints[j].parent};
    auto hum = character_detail::find_humanoid(probe);
    if (!hum) return std::unexpected(hum.error());
    const Humanoid& h = *hum;
    f32 lo = std::numeric_limits<f32>::max(), hi = -lo;
    for (const auto& p : pos) {
        lo = (std::min)(lo, p.y);
        hi = (std::max)(hi, p.y);
    }
    rep.source_height_m = hi - lo;
    const f32 target_height = o.target_height_m.value_or(src.body_measurements ? 0.0f : 1.78f);
    rep.scale = target_height > 0.0f && rep.source_height_m > 1e-4f ? target_height / rep.source_height_m : 1.0f;
    const Vec3 origin(head[h.pelvis].x, lo, head[h.pelvis].z);
    const auto place = [&](Vec3 p) { return (p - origin) * rep.scale; };
    for (auto& p : pos) p = place(p);
    for (usize j = 0; j < nj; ++j) {
        head[j] = place(head[j]);
        tail[j] = place(tail[j]);
    }
    head[h.root] = Vec3(0.0f);
    rep.height_m = (hi - lo) * rep.scale;
    if (src.body_measurements) {
        rep.body_measurements = src.body_measurements;
        BodyMeasurements& m = *rep.body_measurements;
        for (f32* v : {&m.height, &m.shoulder_width, &m.chest, &m.waist, &m.hip, &m.arm_length, &m.inseam, &m.neck}) *v *= rep.scale;
    }

    // Sparse source weights (all influences) + histogram.
    std::vector<Sparse> w(nv);
    for (usize i = 0; i < nv; ++i) {
        f32 sum = 0.0f;
        for (const auto& jw : src.influences[i]) {
            const f32 jf = jw[0];
            // Range-checked as a float before the cast (NaN / inf / >= nj never reach static_cast).
            if (!(jf >= 0.0f && jf < static_cast<f32>(nj)) || !(jw[1] > 0.0f) || !std::isfinite(jw[1])) continue;
            w[i].push_back({static_cast<u32>(jf), jw[1]});
            sum += jw[1];
        }
        if (w[i].empty()) return make_error(ErrorCode::InvalidArgument, "Character vertex without weights: " + std::to_string(i));
        if (!std::isfinite(sum)) {
            return make_error(ErrorCode::InvalidArgument, "Character vertex weight sum is not finite: " + std::to_string(i));
        }
        ++rep.influence_histogram[(std::min)(w[i].size(), usize{7})];
    }

    // 2. A-pose: rotate each arm chain about its shoulder to arm_angle_deg below horizontal (LBS with
    // the full source weights, so the shoulder blends like the source rig).
    for (int s = 0; s < 2; ++s) {
        const u32 up = h.upperarm[static_cast<usize>(s)];
        const u32 lw = h.lowerarm[static_cast<usize>(s)];
        const f32 before = arm_angle_deg(head[up], head[lw]);
        rep.arm_angle_before_deg[static_cast<usize>(s)] = before;
        const f32 delta = (o.arm_angle_deg - before) * kPi / 180.0f;
        if (std::abs(delta) > 1e-4f) {
            const Vec3 d = glm::normalize(head[lw] - head[up]);
            Vec3 axis = glm::cross(d, Vec3(0.0f, -1.0f, 0.0f));
            if (glm::length(axis) < 1e-6f) axis = Vec3(0.0f, 0.0f, s == 0 ? -1.0f : 1.0f);
            const Quat q = glm::angleAxis(delta, glm::normalize(axis));
            const auto mask = subtree(joints, up);
            const Vec3 pivot = head[up];
            if (correctives) turns.push_back({.q = q, .joints = mask, .blend = std::vector<f32>(nv, 0.0f)});
            for (usize i = 0; i < nv; ++i) {
                f32 m = 0.0f;
                for (const auto& [j, wt] : w[i]) m += mask[j] ? wt : 0.0f;
                f32 total = 0.0f;
                for (const auto& [j, wt] : w[i]) total += wt;
                if (m <= 0.0f || total <= 0.0f) continue;
                const Vec3 moved = pivot + q * (pos[i] - pivot);
                pos[i] = glm::mix(pos[i], moved, m / total);
                if (correctives) turns.back().blend[i] = m / total;
            }
            for (usize j = 0; j < nj; ++j) {
                if (!mask[j]) continue;
                head[j] = pivot + q * (head[j] - pivot);
                tail[j] = pivot + q * (tail[j] - pivot);
            }
        }
        rep.arm_angle_after_deg[static_cast<usize>(s)] = arm_angle_deg(head[up], head[lw]);
    }

    // 3. Skeleton (identity rest rotations) + deform-only twist joints.
    std::vector<JointDesc> skel(nj);
    for (usize j = 0; j < nj; ++j) {
        const i32 p = joints[j].parent;
        skel[j] = {.name = joints[j].name, .parent = p,
                   .translation = p < 0 ? head[j] : head[j] - head[static_cast<usize>(p)]};
    }
    std::vector<JointDesc> anim = skel;
    CharacterDesc& desc = out.desc;
    for (const auto& j : skel) desc.animation_joints.push_back(j.name);
    if (o.twist_joints) {
        for (const TwistSpec& t : kTwists) {
            const i32 bone = find_joint(skel, t.bone);
            const i32 child = find_joint(skel, t.child);
            if (bone < 0 || child < 0) continue;
            const Vec3 a = head[static_cast<usize>(bone)];
            const Vec3 b = head[static_cast<usize>(child)];
            if (o.twists_per_bone > 1) { // Phase J-2b
                const std::string_view name = t.name;
                const std::string stem(name.substr(0, name.size() - 4)), side(name.substr(name.size() - 2));
                character_detail::add_spread_twist({.stem = stem.c_str(), .side = side.c_str(), .driver = t.distal ? t.driver : t.bone,
                                                    .proximal = !t.distal, .bone = static_cast<u32>(bone), .a = a, .b = b},
                                                   o.twists_per_bone, pos, skel, head, desc.twists, w);
                continue;
            }
            const u32 tj = static_cast<u32>(skel.size());
            skel.push_back({.name = t.name, .parent = bone, .translation = (b - a) * t.at});
            head.push_back(a + (b - a) * t.at);
            const f32 ratio = std::string_view(t.driver).empty()
                                  ? (std::string_view(t.bone).starts_with("thigh") ? o.thigh_twist_ratio : o.upperarm_twist_ratio)
                                  : o.forearm_twist_ratio;
            desc.twists.push_back({.name = t.name, .bone = t.bone,
                                   .driver = std::string_view(t.driver).empty() ? t.bone : t.driver, .ratio = ratio});
            const Vec3 ab = b - a;
            const f32 len2 = (std::max)(glm::dot(ab, ab), 1e-12f);
            for (usize i = 0; i < nv; ++i) {
                for (auto& [j, wt] : w[i]) {
                    if (j != static_cast<u32>(bone)) continue;
                    const f32 u = std::clamp(glm::dot(pos[i] - a, ab) / len2, 0.0f, 1.0f);
                    const f32 share = t.distal ? smooth((u - 0.15f) / 0.75f) : 1.0f - smooth((u - 0.05f) / 0.75f);
                    const f32 moved = wt * share;
                    wt -= moved;
                    if (moved > 0.0f) w[i].push_back({tj, moved});
                    break;
                }
            }
        }
    }
    rep.animation_joints = static_cast<u32>(nj);
    rep.twist_joints = static_cast<u32>(skel.size() - nj);

    // 4. At most max_influences per vertex, tiny weights dropped, sum 1.
    SkinnedMeshData mesh{.name = rep.name};
    mesh.positions = pos;
    for (const auto& t : src.triangles) mesh.indices.insert(mesh.indices.end(), {t[0], t[1], t[2]});
    mesh.normals = vertex_normals(mesh.positions, mesh.indices);
    mesh.joints.resize(nv);
    mesh.weights.resize(nv);
    std::vector<u8> used(skel.size(), 0);
    f64 dropped_sum = 0.0;
    for (usize i = 0; i < nv; ++i) {
        Sparse l = w[i];
        std::erase_if(l, [](const auto& p) { return p.second <= 0.0f; });
        std::stable_sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        f32 total = 0.0f;
        for (const auto& p : l) total += p.second;
        f32 kept = 0.0f;
        std::array<u32, 4> jj{0, 0, 0, 0};
        Vec4 ww(0.0f);
        u32 k = 0;
        for (const auto& p : l) {
            if (k >= o.max_influences || (k > 0 && p.second / total < o.min_weight)) break;
            jj[k] = p.first;
            ww[static_cast<int>(k)] = p.second;
            kept += p.second;
            ++k;
        }
        if (k < l.size()) ++rep.truncated_vertices;
        const f64 dropped = total > 0.0f ? 1.0 - static_cast<f64>(kept) / total : 0.0;
        rep.dropped_weight_max = (std::max)(rep.dropped_weight_max, dropped);
        dropped_sum += dropped;
        ww /= kept;
        rep.max_weight_sum_error = (std::max)(rep.max_weight_sum_error, std::abs(static_cast<f64>(ww.x + ww.y + ww.z + ww.w) - 1.0));
        mesh.joints[i] = jj;
        mesh.weights[i] = ww;
        for (u32 q = 0; q < k; ++q) used[jj[q]] = 1;
    }
    rep.dropped_weight_mean = dropped_sum / static_cast<f64>(nv);
    for (usize j = 0; j < skel.size(); ++j) {
        if (used[j] || j >= nj) desc.deform_joints.push_back(skel[j].name);
    }
    rep.deform_joints = static_cast<u32>(desc.deform_joints.size());
    rep.vertices = static_cast<u32>(nv);
    rep.triangles = static_cast<u32>(mesh.indices.size() / 3);

    // 5. Clips on the animation layer; twist joints get empty tracks (rest = follow the bone).
    std::vector<ClipDesc> clips;
    if (o.clips) {
        auto gen = character_detail::generate_clips(anim, h);
        if (!gen) return std::unexpected(gen.error());
        for (auto& c : gen->clips) {
            c.tracks.resize(skel.size());
            rep.clips.push_back(c.name);
            clips.push_back(std::move(c));
        }
        desc.events = std::move(gen->events);
        desc.locomotion = std::move(gen->locomotion);
    }

    for (const CharacterRetargetSource& r : o.retarget) { // Phase J-2
        if (auto ok = add_retargeted_clips(r, anim, skel.size(), clips, rep); !ok) return std::unexpected(ok.error());
    }

    // 6. Character description.
    desc.rig = rep.name + ".glb";
    desc.root = skel[h.root].name;
    desc.pelvis = skel[h.pelvis].name;
    desc.spine = {skel[h.spine[0]].name, skel[h.spine[1]].name, skel[h.spine[2]].name};
    for (int s = 0; s < 2; ++s) {
        const usize k = static_cast<usize>(s);
        desc.feet.push_back({.name = s == 0 ? "l" : "r", .thigh = skel[h.thigh[k]].name, .calf = skel[h.calf[k]].name,
                             .foot = skel[h.foot[k]].name, .ball = skel[h.ball[k]].name});
    }
    desc.height_m = rep.height_m;
    desc.ankle_height_m = head[h.foot[0]].y;

    std::vector<Mat4> inverse_bind(skel.size());
    for (usize j = 0; j < skel.size(); ++j) inverse_bind[j] = glm::translate(Mat4(1.0f), -head[j]);
    out.rig = GltfRigExport{.name = rep.name, .joints = skel, .inverse_bind = inverse_bind, .mesh = mesh,
                            .clips = clips, .base_color = o.base_color,
                            .generator = "YunReal character.condition (item 202)"};

    if (o.hair) { // Phase J-1: grown once here to check it; the runtime grows it again from the recipe
        auto groom = build_hair_groom(skel, inverse_bind, mesh, *o.hair, skel[h.head].name);
        if (!groom) return std::unexpected(groom.error());
        rep.hair = groom->qa;
        if (!groom->qa.passed) rep.warnings.push_back("hair: the groom does not pass its checks (see hair in this report)");
        desc.hair = rep.name + ".hair.json";
    }

    // 7. QA: extreme poses (LBS rigid twist vs deform layer vs DQS) + rig_qa on the deform skeleton.
    if (o.qa && o.clips) {
        GltfRig gr{.skin = {.joints = skel, .inverse_bind_matrices = inverse_bind}, .clips = clips, .meshes = {mesh}};
        auto rig = CharacterRig::create(gr, desc);
        if (!rig) return std::unexpected(rig.error());
        for (const auto& c : clips) {
            if (!c.name.starts_with("qa_")) continue;
            auto m = measure_extreme_pose(*rig, mesh, c);
            if (!m) return std::unexpected(m.error());
            rep.extreme_passed = rep.extreme_passed && m->passed;
            rep.extreme_poses.push_back(std::move(*m));
        }
        if (o.skinned_lods) {
            std::vector<ClipDesc> qa_poses;
            for (const auto& c : clips) {
                if (c.name.starts_with("qa_")) qa_poses.push_back(c);
            }
            auto sl = measure_skinned_lods(*rig, mesh, qa_poses);
            if (!sl) return std::unexpected(sl.error());
            rep.skinned_lod = std::move(*sl);
        }
        RigQaOptions qa{};
        for (const char* j : {"upperarm_l", "upperarm_r", "lowerarm_l", "lowerarm_r", "hand_l", "hand_r", "thigh_l",
                              "thigh_r", "calf_l", "calf_r", "spine_02", "neck_01"}) {
            if (find_joint(skel, j) >= 0) qa.joints.push_back(j);
        }
        auto rq = analyze_rig(skel, inverse_bind, mesh, qa);
        if (rq) {
            rep.rig_qa_passed = rq->passed;
            rep.rig_qa_max_twist_volume_loss = rq->max_twist_volume_loss;
            rep.rig_qa_issues = static_cast<u32>(rq->issues.size());
        } else {
            rep.warnings.push_back("rig_qa: " + rq.error().message);
        }
    }

    // 8. Phase J-2b: pose correctives in the conditioned bind pose, then UV seams (last: the QA sees the shared mesh).
    if (correctives) {
        out.correctives = *correctives;
        character_detail::rebind_correctives(*out.correctives, src.unit_scale * rep.scale, turns);
        desc.correctives = rep.name + ".correctives.bin";
    }
    if (!src.uvs.empty()) {
        const std::vector<u32> copies = character_detail::split_uv_seams(out.rig.mesh, src.uvs, src.uv_triangles);
        rep.uv_seam_vertices = static_cast<u32>(copies.size());
        rep.vertices = static_cast<u32>(out.rig.mesh.positions.size());
        if (out.correctives) append_vertex_copies(*out.correctives, copies);
    }
    return out;
}

Result<CharacterConditionReport> condition_character(const CharacterConditionOptions& o) {
    namespace fs = std::filesystem;
    const auto from_utf8 = [](const std::string& s) {
        return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
    };
    const fs::path src_path = from_utf8(o.source_path);
    std::ifstream in(src_path, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Character source not found.", o.source_path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto src = parse_character_source(text);
    if (!src) return std::unexpected(src.error());
    std::optional<PoseCorrectives> correctives;
    if (!src->pose_correctives.empty()) { // a plain file name in the source's folder
        const fs::path file = from_utf8(src->pose_correctives);
        if (file != file.filename()) return make_error(ErrorCode::InvalidArgument, "pose_correctives must be a file name.", src->pose_correctives);
        const auto u = (src_path.parent_path() / file).u8string();
        auto c = read_pose_correctives(std::string(reinterpret_cast<const char*>(u.data()), u.size()));
        if (!c) return std::unexpected(c.error());
        correctives = std::move(*c);
    }
    auto cc = condition_character_source(*src, o, correctives ? &*correctives : nullptr);
    if (!cc) return std::unexpected(cc.error());
    CharacterConditionReport& rep = cc->report;
    const fs::path dir = from_utf8(o.output_dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto utf8 = [](const fs::path& p) {
        const auto u = p.u8string();
        return std::string(reinterpret_cast<const char*>(u.data()), u.size());
    };
    const fs::path glb = dir / from_utf8(rep.name + ".glb");
    if (auto r = write_gltf_rig(utf8(glb), cc->rig); !r) return std::unexpected(r.error());
    const auto write_text = [&](const fs::path& p, const std::string& s) -> Result<void> {
        std::ofstream f(p, std::ios::binary);
        if (!f) return make_error(ErrorCode::IoError, "Cannot write " + utf8(p));
        f << s;
        return {};
    };
    auto cj = write_character_desc(cc->desc);
    if (!cj) return std::unexpected(cj.error());
    const fs::path char_path = dir / from_utf8(rep.name + ".character.json");
    if (auto r = write_text(char_path, *cj); !r) return std::unexpected(r.error());
    if (cc->correctives) {
        rep.correctives_path = utf8(dir / from_utf8(*cc->desc.correctives));
        if (auto r = write_pose_correctives(rep.correctives_path, *cc->correctives); !r) return std::unexpected(r.error());
    }
    if (o.hair) {
        auto hj = write_hair_recipe(*o.hair);
        if (!hj) return std::unexpected(hj.error());
        if (auto r = write_text(dir / from_utf8(*cc->desc.hair), *hj); !r) return std::unexpected(r.error());
    }
    character_detail::CharacterProvenance prov{.asset = rep.name, .source = src_path.filename().string(), .license = src->license.spdx,
           .author = src->license.author, .source_url = src->license.source_url, .title = src->license.title,
           .basis = src->license.basis,
           .scale = rep.scale, .files = src->files,
           .modifications = (src->modifications.empty() ? std::string("body group only, triangulated") : src->modifications) +
                            ", A-pose arms, 4 weights per vertex, twist joints, procedural clips"};
    for (const CharacterRetargetSource& r : o.retarget) prov.modifications += ", clips retargeted from " + utf8(from_utf8(r.path).filename());
    std::string pj;
    (void)glz::write<glz::opts{.prettify = true}>(prov, pj);
    const fs::path prov_path = dir / from_utf8(rep.name + ".provenance.json");
    if (auto r = write_text(prov_path, pj); !r) return std::unexpected(r.error());
    if (rep.body_measurements) {
        std::string mj;
        (void)glz::write<glz::opts{.prettify = true}>(*rep.body_measurements, mj);
        if (auto r = write_text(dir / from_utf8(rep.name + ".body_measurements.json"), mj); !r) return std::unexpected(r.error());
    }
    rep.glb_path = utf8(glb);
    rep.character_path = utf8(char_path);
    rep.provenance_path = utf8(prov_path);
    const fs::path rp = dir / from_utf8(rep.name + ".condition_report.json");
    rep.report_path = utf8(rp);
    if (auto r = write_text(rp, to_json(rep)); !r) return std::unexpected(r.error());
    return rep;
}

std::string to_json(const CharacterConditionReport& report) {
    std::string out;
    (void)glz::write<glz::opts{.prettify = true}>(report, out);
    return out;
}

} // namespace yr::animation
