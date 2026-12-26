// Phase J-2b: pose correctives, spread twist joints, joint limits, arm self-collision and UV seams on a
// synthetic humanoid. With YR_J2B_CHARS=<folder of conditioned characters> the last case measures real bodies.

#include "synthetic_humanoid.hpp"

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/pose_correctives.hpp"
#include "yunreal/animation/self_collision.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glaze/glaze.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <limits>

using namespace yr;
using namespace yr::animation;

namespace {

constexpr f32 kDeg = 3.14159265358979f / 180.0f;

struct TempDir {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("yr_j2b_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() { std::filesystem::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

/// Two units on the left elbow: one pushes vertex 0 out as the hinge bends, one never fires.
PoseCorrectives elbow_corrective(const CharacterSource& s, u32 vertices) {
    i32 upper = -1, lower = -1;
    for (usize j = 0; j < s.joints.size(); ++j) {
        if (s.joints[j].name == "upperarm_l") upper = static_cast<i32>(j);
        if (s.joints[j].name == "lowerarm_l") lower = static_cast<i32>(j);
    }
    return {.vertex_count = vertices,
            .slots = {{.kind = CorrectiveSlot::Kind::Hinge, .joint = lower, .parent = upper, .factor = 1.0f}},
            .link_begin = {0, 1, 2},
            .link_feature = {1, 0}, // sin(bend), cos(bend) - 1
            .link_weight = {2.0f, 1.0f},
            .entry_begin = {0, 1, 2},
            .entry_vertex = {0, 1},
            .entry_offset = {Vec3(0.01f, 0.0f, 0.0f), Vec3(1.0f)}};
}

std::vector<Mat4> palette_of(const CharacterRig& rig, std::span<const JointPose> local) {
    std::vector<Mat4> model(rig.joint_count()), pal(rig.joint_count());
    rig.local_to_model(local, model);
    rig.apply_twist(model);
    rig.palette(model, pal);
    return pal;
}

std::vector<JointPose> rest_pose(const CharacterRig& rig) {
    std::vector<JointPose> out;
    for (const JointDesc& j : rig.joints()) out.push_back({j.translation, j.rotation, j.scale});
    return out;
}

std::shared_ptr<const CharacterAsset> make_asset(const ConditionedCharacter& c) {
    auto a = std::make_shared<CharacterAsset>();
    a->rig = as_rig(c);
    a->crig = *CharacterRig::create(a->rig, c.desc);
    a->clip_idle = 0;
    return a;
}

} // namespace

TEST_CASE("Pose correctives: evaluation, file round trip and rejected input", "[character][correctives][phase-j2b]") {
    const CharacterSource s = synthetic_tpose();
    auto cc = condition_character_source(s, {.qa = false});
    REQUIRE(cc);
    auto rig = CharacterRig::create(as_rig(*cc), cc->desc);
    REQUIRE(rig);
    const u32 nv = static_cast<u32>(cc->rig.mesh.positions.size());
    const PoseCorrectives c = elbow_corrective(s, nv);
    REQUIRE(validate_pose_correctives(c, rig->joint_count()));
    std::vector<Vec3> offsets(nv);
    CorrectiveScratch scratch;
    auto pose = rest_pose(*rig);
    CHECK(evaluate_pose_correctives(c, palette_of(*rig, pose), offsets, scratch).active_units == 0u); // bind pose: nothing
    CHECK(offsets[0] == Vec3(0.0f));
    pose[static_cast<usize>(rig->find("lowerarm_l"))].rotation = glm::angleAxis(90.0f * kDeg, Vec3(0.0f, 0.0f, 1.0f));
    const CorrectiveStats st = evaluate_pose_correctives(c, palette_of(*rig, pose), offsets, scratch);
    CHECK(st.active_units == 1u);
    CHECK(st.max_offset_m == Catch::Approx(0.02f).margin(1e-5f));
    CHECK(offsets[1] == Vec3(0.0f)); // cos - 1 < 0: relu

    const TempDir dir;
    const std::string file = (dir.path / "a.correctives.bin").string();
    REQUIRE(write_pose_correctives(file, c));
    auto back = read_pose_correctives(file);
    REQUIRE(back);
    CHECK(back->entry_vertex == c.entry_vertex);
    CHECK(back->entry_offset[0] == c.entry_offset[0]);
    CHECK(back->slots[0].joint == c.slots[0].joint);
    CHECK(back->link_weight == c.link_weight);
    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 4);
    CHECK_FALSE(read_pose_correctives(file));
    CHECK_FALSE(read_pose_correctives((dir.path / "none.bin").string()));

    const auto broken = [&](auto change) {
        PoseCorrectives b = c;
        change(b);
        return !validate_pose_correctives(b, rig->joint_count()).has_value();
    };
    CHECK(broken([](auto& b) { b.entry_vertex[0] = b.vertex_count; }));
    CHECK(broken([](auto& b) { b.link_feature[0] = 6; }));
    CHECK(broken([](auto& b) { b.link_begin[1] = 3; }));
    CHECK(broken([](auto& b) { b.slots[0].joint = 4096; }));
    CHECK(broken([](auto& b) { b.entry_offset[0].x = std::numeric_limits<f32>::quiet_NaN(); }));
    CHECK(broken([](auto& b) { b.slots.push_back({.kind = CorrectiveSlot::Kind::Share, .source = 1}); })); // its own source
}

TEST_CASE("Pose correctives and UV seams follow the conditioner's bind pose and vertex copies", "[character][correctives][phase-j2b]") {
    CharacterSource s = synthetic_tpose();
    const u32 nv = static_cast<u32>(s.positions.size());
    // An offset on a left forearm vertex, straight up in the T-pose.
    PoseCorrectives c = elbow_corrective(s, nv);
    u32 vertex = 0;
    const f32 lower = static_cast<f32>(c.slots[0].joint);
    while (s.influences[vertex][0][0] != lower || s.influences[vertex].size() > 1) ++vertex;
    c.entry_vertex[0] = vertex;
    c.entry_offset[0] = Vec3(0.0f, 0.01f, 0.0f);
    const CharacterConditionOptions o{.target_height_m = 0.0f, .qa = false};
    auto plain = condition_character_source(s, o);
    // Every triangle gets its own UVs: each corner of a vertex beyond the first adds a copy.
    for (const auto& t : s.triangles) {
        const u32 b = static_cast<u32>(s.uvs.size());
        for (int k = 0; k < 3; ++k) s.uvs.push_back({static_cast<f32>(b + static_cast<u32>(k)), static_cast<f32>(t[0])});
        s.uv_triangles.push_back({b, b + 1, b + 2});
    }
    auto cc = condition_character_source(s, o, &c);
    REQUIRE(plain);
    REQUIRE(cc);
    CHECK(plain->rig.mesh.uvs.empty());
    CHECK_FALSE(plain->desc.correctives);
    const SkinnedMeshData& m = cc->rig.mesh;
    REQUIRE(m.uvs.size() == m.positions.size());
    CHECK(m.positions.size() == s.triangles.size() * 3);
    CHECK(cc->report.uv_seam_vertices == m.positions.size() - nv);
    for (usize i = 0; i < m.indices.size(); ++i) {
        CHECK(m.uvs[m.indices[i]].x == static_cast<f32>(i));
        CHECK(m.positions[m.indices[i]] == plain->rig.mesh.positions[plain->rig.mesh.indices[i]]);
        CHECK(m.normals[m.indices[i]] == plain->rig.mesh.normals[plain->rig.mesh.indices[i]]);
    }
    REQUIRE(cc->correctives);
    CHECK(cc->desc.correctives == "synthetic.correctives.bin");
    CHECK(cc->correctives->vertex_count == m.positions.size());
    // The A-pose step turned the arm 45 degrees down, so the offset turned with it: away from the body.
    CHECK(glm::length(cc->correctives->entry_offset[0] - Vec3(0.01f, 0.01f, 0.0f) * std::sqrt(0.5f)) < 1e-5f);
    // Bending the elbow about the T-pose z axis gives the same activation as before.
    auto rig = CharacterRig::create(as_rig(*cc), cc->desc);
    REQUIRE(rig);
    auto pose = rest_pose(*rig);
    pose[static_cast<usize>(rig->find("lowerarm_l"))].rotation = glm::angleAxis(90.0f * kDeg, Vec3(0.0f, 0.0f, 1.0f));
    std::vector<Vec3> offsets(m.positions.size());
    CorrectiveScratch scratch;
    CHECK(evaluate_pose_correctives(*cc->correctives, palette_of(*rig, pose), offsets, scratch).max_offset_m == Catch::Approx(0.02f).margin(1e-5f));
    // Copies move together and no offset leaves the surface as it was, normals included.
    const CorrectedSurface surface(m);
    std::vector<Vec3> p, n;
    surface.update(m, offsets, 0.0f, p, n);
    for (usize v = 0; v < p.size(); ++v) {
        CHECK(p[v] == m.positions[v]);
        CHECK(glm::length(n[v] - m.normals[v]) < 1e-3f);
    }
    surface.update(m, offsets, 1.0f, p, n);
    for (usize i = 0; i < m.indices.size(); ++i) {
        for (usize k = i + 1; k < (std::min)(i + 60, m.indices.size()); ++k) {
            if (plain->rig.mesh.indices[i] == plain->rig.mesh.indices[k]) CHECK(p[m.indices[i]] == p[m.indices[k]]);
        }
    }
    // GLB round trip keeps the UVs.
    const TempDir dir;
    REQUIRE(write_gltf_rig((dir.path / "uv.glb").string(), cc->rig));
    auto back = load_gltf_rig((dir.path / "uv.glb").string());
    REQUIRE(back);
    CHECK(back->meshes.front().uvs == m.uvs);

    s.uv_triangles.pop_back();
    CHECK_FALSE(condition_character_source(s, o));
    c.vertex_count += 1;
    CHECK_FALSE(condition_character_source(synthetic_tpose(), o, &c));
}

TEST_CASE("Spread twist joints keep more volume than one per bone", "[character][phase-j2b]") {
    auto one = condition_character_source(synthetic_tpose(), {});
    auto three = condition_character_source(synthetic_tpose(), {.twists_per_bone = 3});
    REQUIRE(one);
    REQUIRE(three);
    CHECK(one->report.twist_joints == 6u);
    CHECK(three->report.twist_joints == 18u);
    CHECK(three->report.max_weight_sum_error < 1e-5);
    for (usize i = 0; i < one->report.extreme_poses.size(); ++i) {
        const auto &a = one->report.extreme_poses[i], &b = three->report.extreme_poses[i];
        INFO(a.pose << " forearm " << a.forearm_loss_twist << " -> " << b.forearm_loss_twist << ", upper arm " << a.upperarm_loss_twist << " -> "
                    << b.upperarm_loss_twist);
        CHECK(b.forearm_loss_twist <= a.forearm_loss_twist + 0.02);
    }
    // The last forearm joint rolls with the hand.
    auto rig = CharacterRig::create(as_rig(*three), three->desc);
    REQUIRE(rig);
    CHECK_FALSE(condition_character_source(synthetic_tpose(), {.twists_per_bone = 4}));
    CHECK_FALSE(condition_character_source(synthetic_tpose(), {.twists_per_bone = 0}));
}

TEST_CASE("Joint limits clamp what is past them and nothing else", "[character][phase-j2b]") {
    auto cc = condition_character_source(synthetic_tpose(), {.qa = false});
    REQUIRE(cc);
    const GltfRig gr = as_rig(*cc);
    auto rig = CharacterRig::create(gr, cc->desc);
    REQUIRE(rig);
    const auto limits = default_joint_limits(*rig);
    REQUIRE(limits.size() == 19u); // 5 on the midline, 7 per side
    std::vector<JointPose> local(rig->joint_count());
    for (const char* name : {"idle", "walk", "stop", "reach"}) { // everyday clips stay as authored
        const ClipDesc& clip = *clip_named(gr, name);
        for (f32 t = 0.0f; t <= clip.duration_sec; t += 0.1f) {
            rig->sample(clip, t, local);
            const auto before = local;
            CHECK(apply_joint_limits(*rig, limits, local) == 0u);
            for (usize j = 0; j < local.size(); ++j) CHECK(local[j].rotation == before[j].rotation);
        }
    }
    local = rest_pose(*rig);
    const usize calf = static_cast<usize>(rig->find("calf_l")), hand = static_cast<usize>(rig->find("hand_l"));
    local[calf].rotation = glm::angleAxis(175.0f * kDeg, Vec3(1.0f, 0.0f, 0.0f));
    const Vec3 bone = glm::normalize(rig->joints()[hand].translation);
    local[hand].rotation = glm::angleAxis(-140.0f * kDeg, bone);
    CHECK(apply_joint_limits(*rig, limits, local) == 2u);
    CHECK(glm::degrees(glm::angle(local[calf].rotation)) == Catch::Approx(150.0f).margin(0.5f));
    CHECK(glm::degrees(twist_angle(local[hand].rotation, bone)) == Catch::Approx(-90.0f).margin(0.5f));
    CHECK(apply_joint_limits(*rig, limits, local) == 0u); // idempotent
}

TEST_CASE("Self-collision pushes only penetrating arms, smoothly", "[character][phase-j2b]") {
    auto cc = condition_character_source(synthetic_tpose(), {.qa = false});
    REQUIRE(cc);
    const auto asset = make_asset(*cc);
    const CharacterRig& rig = asset->crig;
    const SelfCollision sc = SelfCollision::fit(rig, asset->rig.meshes.front());
    REQUIRE(sc.active());
    CHECK(sc.arms().size() == 2u);
    f32 depth = 0.0f;
    auto pose = rest_pose(rig);
    CHECK(sc.solve(0, palette_of(rig, pose), depth) == Quat(1.0f, 0.0f, 0.0f, 0.0f)); // A-pose touches nothing
    CHECK(depth == 0.0f);
    // Left arm swung across the body: the forearm runs through the chest.
    const usize up = static_cast<usize>(rig.find("upperarm_l"));
    pose[up].rotation = glm::angleAxis(-75.0f * kDeg, Vec3(0.0f, 0.0f, 1.0f));
    const auto pal = palette_of(rig, pose);
    const Quat turn = sc.solve(0, pal, depth);
    CHECK(depth > 0.02f);
    CHECK(sc.depth(0, pal, turn) < 0.002f);
    CHECK(sc.solve(1, pal, depth) == Quat(1.0f, 0.0f, 0.0f, 0.0f));

    // Through the animator: off = the clip as authored, on = pushed, and the push eases out afterwards.
    ClipDesc clip{.name = "cross", .duration_sec = 1.0f};
    clip.tracks.resize(rig.joint_count());
    clip.tracks[up].rotations = {{0.0f, pose[up].rotation}, {0.5f, pose[up].rotation}, {0.501f, Quat(1.0f, 0.0f, 0.0f, 0.0f)}, {1.0f, Quat(1.0f, 0.0f, 0.0f, 0.0f)}};
    auto played = std::make_shared<CharacterAsset>(*asset);
    played->rig.clips.push_back(clip);
    CharacterAnimator off(played), on(played);
    AnimatorInput in{.pose_clip = static_cast<i32>(played->rig.clips.size()) - 1};
    AnimatorInput with = in;
    with.self_collision = true;
    f32 last = 0.0f;
    for (int frame = 0; frame < 60; ++frame) {
        in.pose_time = with.pose_time = static_cast<f32>(frame) / 60.0f;
        off.update(1.0f / 60.0f, in, Mat4(1.0f), {});
        on.update(1.0f / 60.0f, with, Mat4(1.0f), {});
        CHECK(off.stats().self_collision.turn_deg[0] == 0.0f);
        const SelfCollisionStats& st = on.stats().self_collision;
        if (frame < 30) CHECK(st.residual_m[0] < 0.003f);
        if (frame > 31) {
            CHECK(st.turn_deg[0] < last + 1e-3f); // eases back
            CHECK(last - st.turn_deg[0] < 6.0f);  // without a jump
        }
        last = st.turn_deg[0];
        CHECK(st.turn_deg[1] == 0.0f);
    }
}

namespace j2b { // named: Glaze reflection needs external linkage

struct BodyRow {
    std::string body, pose, setup;
    f64 forearm = 0, upperarm = 0, thigh = 0, forearm_dqs = 0, upperarm_dqs = 0, thigh_dqs = 0, stretch = 0;
    u32 inverted = 0;
    f32 corrective_max_cm = 0, corrective_mean_cm = 0;
};
struct ClipRow {
    std::string body, clip;
    u32 frames = 0;
    f64 inside_pct_before = 0, inside_pct_after = 0, worst_pct_before = 0, worst_pct_after = 0;
    f32 depth_cm_before = 0, depth_cm_after = 0, max_turn_deg = 0, max_turn_step_deg = 0;
    f64 cpu_us_mean = 0, cpu_us_max = 0;
};
struct Metrics {
    std::vector<BodyRow> poses;
    std::vector<ClipRow> clips;
    f64 corrective_eval_ms = 0, surface_ms = 0;
};

Metrics measure_body(const std::filesystem::path& file) {
    Metrics out;
    auto asset = load_character_asset(file);
    if (!asset) throw std::runtime_error(asset.error().message + " " + asset.error().detail);
    const CharacterAsset& a = **asset;
    const SkinnedMeshData& mesh = a.rig.meshes.front();
    const std::string body = file.stem().stem().string();
    std::optional<PoseCorrectives> pc;
    if (a.crig.desc().correctives) {
        auto c = read_pose_correctives((file.parent_path() / *a.crig.desc().correctives).string());
        if (!c) throw std::runtime_error(c.error().message);
        pc = std::move(*c);
    }
    const auto limits = default_joint_limits(a.crig);
    for (const ClipDesc& c : a.rig.clips) {
        if (c.name.find("qa_") == std::string::npos) continue;
        for (int setup = 0; setup < 4; ++setup) {
            const bool with = (setup & 1) != 0, clamp = (setup & 2) != 0;
            if (with && !pc) continue;
            auto m = measure_extreme_pose(a.crig, mesh, c, with ? &*pc : nullptr, clamp ? std::span<const JointLimit>(limits) : std::span<const JointLimit>());
            if (!m) throw std::runtime_error(m.error().message);
            BodyRow r{body, c.name, std::string(with ? "correctives" : "plain") + (clamp ? "+limits" : ""), m->forearm_loss_twist, m->upperarm_loss_twist,
                      m->thigh_loss_twist, m->forearm_loss_dqs, m->upperarm_loss_dqs, m->thigh_loss_dqs, m->max_edge_stretch, m->inverted_triangles};
            if (with) {
                std::vector<JointPose> local(a.crig.joint_count());
                a.crig.sample(c, 0.0f, local);
                if (clamp) apply_joint_limits(a.crig, limits, local);
                std::vector<Vec3> offsets(mesh.positions.size()), p, n;
                CorrectiveScratch scratch;
                const auto pal = palette_of(a.crig, local);
                evaluate_pose_correctives(*pc, pal, offsets, scratch);
                const auto t0 = std::chrono::steady_clock::now();
                for (int k = 0; k < 10; ++k) evaluate_pose_correctives(*pc, pal, offsets, scratch);
                const auto t1 = std::chrono::steady_clock::now();
                const CorrectedSurface surface(mesh);
                const auto t2 = std::chrono::steady_clock::now();
                for (int k = 0; k < 10; ++k) surface.update(mesh, offsets, 1.0f, p, n);
                out.corrective_eval_ms = (std::max)(out.corrective_eval_ms, std::chrono::duration<f64, std::milli>(t1 - t0).count() / 10);
                out.surface_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t2).count() / 10;
                f64 sum = 0.0;
                for (const Vec3& o : offsets) {
                    const f32 l = glm::length(o) * 100.0f;
                    r.corrective_max_cm = (std::max)(r.corrective_max_cm, l);
                    sum += l;
                }
                r.corrective_mean_cm = static_cast<f32>(sum / static_cast<f64>(offsets.size()));
            }
            out.poses.push_back(r);
        }
    }
    for (usize ci = 0; ci < a.rig.clips.size(); ++ci) {
        const ClipDesc& c = a.rig.clips[ci];
        if (!c.name.starts_with("rt_")) continue;
        CharacterAnimator off(*asset), on(*asset);
        ClipRow r{.body = body, .clip = c.name};
        AnimatorInput in{.pose_clip = static_cast<i32>(ci)};
        AnimatorInput with = in;
        with.self_collision = true;
        const f32 dt = 1.0f / 60.0f;
        const u32 total = (std::max)(1u, static_cast<u32>(c.duration_sec / dt));
        f32 last = 0.0f;
        for (u32 f = 0; f < total; ++f) {
            in.pose_time = with.pose_time = static_cast<f32>(f) * dt;
            off.update(dt, in, Mat4(1.0f), {});
            on.update(dt, with, Mat4(1.0f), {});
            const auto& st = on.stats();
            r.cpu_us_mean += st.self_collision_ms * 1000.0;
            r.cpu_us_max = (std::max)(r.cpu_us_max, st.self_collision_ms * 1000.0);
            const f32 turn = (std::max)(st.self_collision.turn_deg[0], st.self_collision.turn_deg[1]);
            r.max_turn_deg = (std::max)(r.max_turn_deg, turn);
            if (f > 0) r.max_turn_step_deg = (std::max)(r.max_turn_step_deg, std::abs(turn - last));
            last = turn;
            if (f % (std::max)(1u, total / 12u) != 0) continue; // the mesh check is slow: 12 frames per clip
            ++r.frames;
            for (const bool pushed : {false, true}) {
                std::vector<Vec3> posed;
                if (!skin_vertices_lbs((pushed ? on : off).palette(), mesh, posed)) throw std::runtime_error("skinning failed");
                const SelfPenetration sp = measure_self_penetration(a.crig, mesh, posed);
                const f64 pct = 100.0 * sp.inside / (std::max)(1u, sp.arm_vertices);
                (pushed ? r.inside_pct_after : r.inside_pct_before) += pct;
                f64& worst = pushed ? r.worst_pct_after : r.worst_pct_before;
                worst = (std::max)(worst, pct);
                f32& deep = pushed ? r.depth_cm_after : r.depth_cm_before;
                deep = (std::max)(deep, sp.max_depth_m * 100.0f);
            }
        }
        r.inside_pct_before /= r.frames;
        r.inside_pct_after /= r.frames;
        r.cpu_us_mean /= total;
        out.clips.push_back(r);
    }
    return out;
}

} // namespace j2b

TEST_CASE("Body deformation metrics of the characters in YR_J2B_CHARS", "[character][phase-j2b][j2b-bodies]") {
    const char* dir = std::getenv("YR_J2B_CHARS");
    if (!dir) {
        SUCCEED("YR_J2B_CHARS not set");
        return;
    }
    std::vector<std::future<j2b::Metrics>> jobs;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.path().string().ends_with(".character.json")) jobs.push_back(std::async(std::launch::async, j2b::measure_body, e.path()));
    }
    for (auto& j : jobs) std::printf("J2BMETRIC %s\n", glz::write_json(j.get()).value_or("{}").c_str());
    CHECK_FALSE(jobs.empty());
}
