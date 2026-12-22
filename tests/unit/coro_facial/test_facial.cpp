// Item 221 (Phase F2-a): yr_facial — channel table, clips, player, sparse morphs, procedural
// ARKit shapes on the D1-a character, viseme lipsync fallback.

#include "yunreal/facial/blendshapes.hpp"
#include "yunreal/facial/face_shapes.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/facial/facial_player.hpp"
#include "yunreal/facial/viseme.hpp"

#ifdef YR_F2A_HAS_ANIMATION
#include "yunreal/animation/gltf_rig.hpp"
#endif

#include <glm/gtc/matrix_transform.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <set>

using namespace yr;
using namespace yr::facial;

TEST_CASE("facial: ARKit table is complete and mirrors pair up", "[facial]") {
    std::set<std::string_view> names(kArkitNames.begin(), kArkitNames.end());
    REQUIRE(names.size() == kArkitCount);
    for (u32 i = 0; i < kArkitCount; ++i) {
        REQUIRE(arkit_index(kArkitNames[i]) == i);
        const u32 m = arkit_mirror(i);
        REQUIRE(arkit_mirror(m) == i);
        const std::string_view n = kArkitNames[i], mn = kArkitNames[m];
        if (n.ends_with("Left")) REQUIRE(mn == std::string(n.substr(0, n.size() - 4)) + "Right");
        if (!n.ends_with("Left") && !n.ends_with("Right")) REQUIRE(m == i);
    }
    REQUIRE(arkit_is_mouth(arkit::jawOpen));
    REQUIRE_FALSE(arkit_is_mouth(arkit::eyeBlinkLeft));
}

TEST_CASE("facial: clip JSON round trip, validation and key reduction", "[facial]") {
    std::vector<ArkitWeights> frames(91);
    for (usize k = 0; k < frames.size(); ++k) {
        const f32 t = static_cast<f32>(k) / 30.0f;
        frames[k][arkit::jawOpen] = 0.5f + 0.5f * std::sin(2.0f * std::numbers::pi_v<f32> * 1.5f * t);
        frames[k][arkit::eyeBlinkLeft] = (k > 40 && k < 46) ? 1.0f : 0.0f;
    }
    const FacialClip clip = clip_from_frames(frames, 30.0f, 0.01f);
    REQUIRE(clip.tracks.size() == 2);
    usize keys = 0;
    for (const auto& t : clip.tracks) keys += t.keys.size();
    REQUIRE(keys < 2 * frames.size() / 2); // at least 2x fewer keys than dense
    ClipSampler s(&clip);
    f32 max_err = 0.0f;
    ArkitWeights w{};
    for (usize k = 0; k < frames.size(); ++k) {
        s.sample(static_cast<f32>(k) / 30.0f, w);
        max_err = std::max(max_err, std::abs(w[arkit::jawOpen] - frames[k][arkit::jawOpen]));
        max_err = std::max(max_err, std::abs(w[arkit::eyeBlinkLeft] - frames[k][arkit::eyeBlinkLeft]));
    }
    REQUIRE(max_err <= 0.0115f); // tolerance + value quantisation
    std::printf("F2AMETRIC clip_reduction dense_keys=%zu kept_keys=%zu max_err=%.4f\n", frames.size() * 2, keys, max_err);

    auto json = clip_to_json(clip);
    REQUIRE(json);
    auto back = parse_clip(*json);
    REQUIRE(back);
    REQUIRE(back->tracks.size() == clip.tracks.size());
    REQUIRE(back->tracks[0].keys.size() == clip.tracks[0].keys.size());
    REQUIRE_FALSE(parse_clip(R"({"tracks":[{"channel":"jawOpenX","keys":[[0,1]]}]})"));
    REQUIRE_FALSE(parse_clip(R"({"duration_s":1,"tracks":[{"channel":"jawOpen","keys":[[0.5,1],[0.2,0]]}]})"));
    REQUIRE_FALSE(parse_clip(R"({"duration_s":1,"bogus":1})"));
}

TEST_CASE("facial: player layers, masks, fades and blink", "[facial]") {
    auto clip = std::make_shared<FacialClip>();
    clip->name = "speech";
    clip->duration_s = 1.0f;
    clip->tracks.push_back({"jawOpen", {{0.0f, 0.0f}, {0.5f, 1.0f}, {1.0f, 0.0f}}});
    clip->tracks.push_back({"browInnerUp", {{0.0f, 1.0f}, {1.0f, 1.0f}}});
    FacialPlayer p;
    p.play("speech", clip, {.fade_in_s = 0.0f, .fade_out_s = 0.0f, .mask = ChannelMask::Mouth});
    ArkitWeights joy = emotion_pose("joy");
    p.set_pose("emotion", joy, {.weight = 0.5f, .fade_in_s = 0.2f});
    p.update(0.25f);
    REQUIRE(p.weights()[arkit::jawOpen] == Catch::Approx(0.5f).margin(1e-4));
    REQUIRE(p.weights()[arkit::browInnerUp] == Catch::Approx(0.5f * 0.1f).margin(1e-4)); // speech mask drops the brow track
    REQUIRE(p.weights()[arkit::mouthSmileLeft] == Catch::Approx(0.3f).margin(1e-4));     // emotion fully faded in after 0.2 s
    p.update(0.25f);
    REQUIRE(p.weights()[arkit::jawOpen] == Catch::Approx(1.0f).margin(1e-4));
    p.update(0.6f); // past the end: finished, fade out 0 -> removed
    REQUIRE_FALSE(p.any_clip_playing());
    REQUIRE_FALSE(p.playing("speech"));
    REQUIRE(p.weights()[arkit::jawOpen] == 0.0f);

    FacialPlayer a, b;
    a.set_auto_blink(2.0f, 7);
    b.set_auto_blink(2.0f, 7);
    f32 peak = 0.0f;
    for (int i = 0; i < 600; ++i) {
        a.update(1.0f / 60.0f);
        b.update(1.0f / 60.0f);
        REQUIRE(a.weights()[arkit::eyeBlinkLeft] == b.weights()[arkit::eyeBlinkLeft]);
        peak = std::max(peak, a.weights()[arkit::eyeBlinkRight]);
    }
    REQUIRE(peak > 0.9f);
}

TEST_CASE("facial: sparse accumulation equals the dense reference; LBS morph offsets", "[facial]") {
    BlendshapeSet set;
    set.vertex_count = 6;
    set.targets.resize(kArkitCount);
    set.targets[arkit::jawOpen] = {"jawOpen", {1, 3}, {Vec3(0, -1, 0), Vec3(0, -2, 0)}, {}};
    set.targets[arkit::mouthSmileLeft] = {"mouthSmileLeft", {3, 5}, {Vec3(1, 0, 0), Vec3(0, 0, 1)}, {}};
    REQUIRE(finalize_blendshapes(set));
    REQUIRE(set.union_vertices == std::vector<u32>{1, 3, 5});
    ArkitWeights w{};
    w[arkit::jawOpen] = 0.5f;
    w[arkit::mouthSmileLeft] = 0.25f;
    std::vector<Vec3> acc(3);
    REQUIRE(accumulate_blendshapes(set, w, acc) == 2);
    const std::vector<Vec3> base(6, Vec3(1.0f));
    const auto dense = apply_blendshapes_dense(set, base, w);
    for (usize k = 0; k < 3; ++k) REQUIRE(glm::length(base[set.union_vertices[k]] + acc[k] - dense[set.union_vertices[k]]) < 1e-6f);

    // Palette: joint 0 rotates 90 deg about +Y; vertex 3 is 50/50 joint 0 / joint 1 (identity).
    std::vector<Mat4> palette = {glm::rotate(Mat4(1.0f), std::numbers::pi_v<f32> * 0.5f, Vec3(0, 1, 0)), Mat4(1.0f)};
    std::vector<std::array<u32, 4>> joints(6, {0, 1, 0, 0});
    std::vector<Vec4> weights(6, Vec4(1, 0, 0, 0));
    weights[3] = Vec4(0.5f, 0.5f, 0, 0);
    std::vector<Vec4> off(3);
    skin_morph_offsets(set.union_vertices, acc, joints, weights, palette, off);
    // Exact: LBS(p + d) - LBS(p) == blended linear part * d
    for (usize k = 0; k < 3; ++k) {
        const u32 v = set.union_vertices[k];
        auto lbs = [&](const Vec3& p) {
            Vec3 r(0.0f);
            for (u32 q = 0; q < 4; ++q) r += weights[v][static_cast<glm::length_t>(q)] * Vec3(palette[joints[v][q]] * Vec4(p, 1.0f));
            return r;
        };
        REQUIRE(glm::length(lbs(base[v] + acc[k]) - lbs(base[v]) - Vec3(off[k])) < 1e-5f);
    }
}

TEST_CASE("facial: phoneme split and viseme classes", "[facial]") {
    const auto s = split_phonemes("həlˈO, wˈɜɹld.");
    const std::vector<std::string> want = {"h", "ə", "l", "O", "ʊ", "|", "w", "ɜ", "ɹ", "l", "d"};
    REQUIRE(s == want);
    REQUIRE(viseme_of("m") == "PP");
    REQUIRE(viseme_of("ʃ") == "CH");
    REQUIRE(viseme_pose("aa")[arkit::jawOpen] > viseme_pose("I")[arkit::jawOpen]);
}

TEST_CASE("facial: viseme bake aligns a synthetic utterance", "[facial]") {
    // "mˈɑ sˈɑ" synthesised: 0.15 s silence, m (voiced hum, quiet), ɑ (loud harmonic), pause,
    // s (white-ish noise), ɑ, silence. Alignment must find the hum before the first vowel and the
    // noise before the second, and the bilabial must close the lips.
    const u32 sr = 24000;
    std::vector<f32> pcm;
    u32 rng = 1;
    auto noise = [&] {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<f32>(rng >> 8) / static_cast<f32>(1u << 23) - 1.0f;
    };
    auto seg = [&](f32 secs, f32 amp, f32 f0, f32 noise_amp) {
        const usize n = static_cast<usize>(secs * sr);
        for (usize i = 0; i < n; ++i) {
            const f32 t = static_cast<f32>(pcm.size()) / sr;
            f32 v = 0.0f;
            for (int h = 1; h <= 6; ++h) v += std::sin(2.0f * std::numbers::pi_v<f32> * f0 * static_cast<f32>(h) * t) / static_cast<f32>(h);
            pcm.push_back(amp * v + noise_amp * noise() + 0.0005f * noise());
        }
    };
    seg(0.15f, 0.0f, 0.0f, 0.0f);
    seg(0.10f, 0.025f, 120.0f, 0.0f); // m (nasal murmur ~ -24 dB under the vowel)
    seg(0.25f, 0.4f, 120.0f, 0.0f);  // ɑ
    seg(0.15f, 0.0f, 0.0f, 0.0f);    // pause
    seg(0.14f, 0.0f, 0.0f, 0.12f);   // s
    seg(0.25f, 0.4f, 130.0f, 0.0f);  // ɑ
    seg(0.20f, 0.0f, 0.0f, 0.0f);
    VisemeBakeReport rep;
    auto clip = bake_viseme_clip("mˈɑ, sˈɑ.", pcm, sr, {}, &rep);
    REQUIRE(clip);
    REQUIRE(validate_clip(*clip));
    REQUIRE(rep.phonemes == 4);
    auto find = [&](std::string_view ph, usize nth) -> const PhonemeSpan* {
        usize seen = 0;
        for (const auto& sp : rep.spans) {
            if (sp.phoneme == ph && seen++ == nth) return &sp;
        }
        return nullptr;
    };
    const PhonemeSpan* m = find("m", 0);
    const PhonemeSpan* a1 = find("ɑ", 0);
    const PhonemeSpan* s = find("s", 0);
    const PhonemeSpan* a2 = find("ɑ", 1);
    REQUIRE((m && a1 && s && a2));
    std::printf("F2AMETRIC viseme_align m=[%.2f,%.2f] a=[%.2f,%.2f] s=[%.2f,%.2f] a=[%.2f,%.2f] align_ms=%.2f bake_ms=%.2f\n", m->start_s,
                m->end_s, a1->start_s, a1->end_s, s->start_s, s->end_s, a2->start_s, a2->end_s, rep.align_ms, rep.bake_ms);
    REQUIRE(std::abs(a1->start_s - 0.25f) < 0.05f);
    REQUIRE(std::abs(s->start_s - 0.65f) < 0.05f);
    REQUIRE(std::abs(a2->start_s - 0.79f) < 0.05f);
    // Lips: open in the vowels, closed (mouthClose ~ jawOpen) at the bilabial.
    ClipSampler cs(&*clip);
    ArkitWeights w{};
    cs.sample(0.5f * (a1->start_s + a1->end_s), w);
    REQUIRE(w[arkit::jawOpen] > 0.35f);
    cs.sample(0.5f * (m->start_s + m->end_s) - 0.03f, w);
    REQUIRE(w[arkit::jawOpen] - w[arkit::mouthClose] < 0.08f);
}

#ifdef YR_F2A_HAS_ANIMATION
TEST_CASE("facial: procedural ARKit shapes on the D1-a character", "[facial][facial-shapes]") {
    auto rig = animation::load_gltf_rig(YR_F2A_CHARACTER_GLB);
    REQUIRE(rig);
    const auto& mesh = rig->meshes.front();
    const i32 head = animation::find_joint(rig->skin.joints, "head");
    REQUIRE(head >= 0);
    std::vector<f32> hw(mesh.positions.size(), 0.0f);
    for (usize v = 0; v < hw.size(); ++v) {
        for (u32 q = 0; q < 4; ++q) {
            if (mesh.joints[v][q] == static_cast<u32>(head)) hw[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
        }
    }
    FaceBuildParams params;
    params.head_joint = Vec3(0.0f, 1.618f, 0.0017f);
    FaceBuildReport rep;
    auto set = build_arkit_face_shapes(mesh.positions, mesh.normals, mesh.indices, hw, params, &rep);
    REQUIRE(set);
    const FaceLandmarks& l = rep.landmarks;
    std::printf("F2AMETRIC face_shapes nonempty=%u union=%u head=%u max_delta_mm=%.2f symmetry_mm=%.3f build_ms=%.1f mouth=(%.3f,%.3f,%.3f) "
                "eyeL=(%.3f,%.3f) eyeR=(%.3f,%.3f) pivot=(%.3f,%.3f) rims u%u l%u eye %u/%u\n",
                rep.nonempty_targets, rep.union_vertices, rep.head_vertices, rep.max_delta_m * 1000.0f, rep.symmetry_error_m * 1000.0f,
                rep.build_ms, l.mouth_center.x, l.mouth_center.y, l.mouth_center.z, l.eye_left.x, l.eye_left.y, l.eye_right.x, l.eye_right.y,
                l.jaw_pivot.y, l.jaw_pivot.z, l.mouth_rim_upper, l.mouth_rim_lower, l.eye_rim_left, l.eye_rim_right);
    REQUIRE(rep.nonempty_targets == kArkitCount - 1); // all but tongueOut
    REQUIRE(set->targets[arkit::tongueOut].vertices.empty());
    REQUIRE(l.eye_left.x > 0.02f);  // character's left = +x
    REQUIRE(l.eye_right.x < -0.02f);
    REQUIRE(std::abs(l.mouth_center.x) < 0.003f);
    REQUIRE(l.mouth_center.y < l.eye_left.y);
    REQUIRE(rep.symmetry_error_m < 0.0015f);
    for (u32 c = 0; c < kArkitCount; ++c) {
        // jaw rotation moves the chin most (24 deg about the hinge ~ 4-5 cm); everything else is local
        const f32 limit = c == arkit::jawOpen || c == arkit::mouthClose ? 0.06f : 0.012f;
        if (rep.target_max_m[c] >= limit) std::printf("F2AMETRIC target %s max_mm=%.2f\n", std::string(kArkitNames[c]).c_str(), rep.target_max_m[c] * 1000.0f);
        REQUIRE(rep.target_max_m[c] < limit);
    }
    // Locality: no target touches a vertex without head influence.
    for (const u32 v : set->union_vertices) REQUIRE(hw[v] >= 0.05f);
    // jawOpen opens the lips: lower rim goes down, upper rim stays.
    const LipRims rims = face_lip_rims(mesh.positions, mesh.normals, mesh.indices, hw, params);
    REQUIRE((!rims.upper.empty() && !rims.lower.empty()));
    ArkitWeights w{};
    auto gap = [&](const ArkitWeights& ww) {
        const auto p = apply_blendshapes_dense(*set, mesh.positions, ww);
        f32 up = 0.0f, lo = 0.0f;
        for (const u32 v : rims.upper) up += p[v].y;
        for (const u32 v : rims.lower) lo += p[v].y;
        return up / static_cast<f32>(rims.upper.size()) - lo / static_cast<f32>(rims.lower.size());
    };
    const f32 g0 = gap(w);
    w[arkit::jawOpen] = 1.0f;
    const f32 g1 = gap(w);
    w[arkit::mouthClose] = 1.0f;
    const f32 g2 = gap(w);
    std::printf("F2AMETRIC lip_gap_mm neutral=%.2f jawOpen=%.2f jawOpen+mouthClose=%.2f\n", g0 * 1000.0f, g1 * 1000.0f, g2 * 1000.0f);
    REQUIRE(g1 - g0 > 0.012f);              // >= 12 mm opening
    REQUIRE(std::abs(g2 - g0) < 0.003f);    // closed again
    // Optional dump for offline inspection / the lipsync comparison: YR_F2A_DUMP_SHAPES=<file> (raw:
    // count, per target u32 n + n x (u32 vertex, 3 x f32 delta), then the lip rims: u32 n + indices,
    // upper then lower).
    if (const char* dump = std::getenv("YR_F2A_DUMP_SHAPES")) {
        if (FILE* fp = std::fopen(dump, "wb")) {
            const u32 count = kArkitCount;
            std::fwrite(&count, 4, 1, fp);
            for (const auto& t : set->targets) {
                const u32 nn = static_cast<u32>(t.vertices.size());
                std::fwrite(&nn, 4, 1, fp);
                for (u32 k = 0; k < nn; ++k) {
                    std::fwrite(&t.vertices[k], 4, 1, fp);
                    std::fwrite(&t.deltas[k], 12, 1, fp);
                }
            }
            for (const auto* r : {&rims.upper, &rims.lower}) {
                const u32 nn = static_cast<u32>(r->size());
                std::fwrite(&nn, 4, 1, fp);
                std::fwrite(r->data(), 4, nn, fp);
            }
            std::fclose(fp);
        }
    }
    // Sparse accumulate cost (runtime path) for a full lipsync frame.
    ArkitWeights busy{};
    for (u32 c = 0; c < kArkitCount; ++c) busy[c] = 0.3f;
    std::vector<Vec3> acc(set->union_vertices.size());
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; ++i) (void)accumulate_blendshapes(*set, busy, acc);
    const f64 us = std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count() / 200.0;
    std::printf("F2AMETRIC accumulate_all52_us=%.1f union=%zu\n", us, acc.size());
}
#endif
