// Item 221 (Phase F2-a): facial animation of skinned characters. A character gets a FacialPlayer
// only when facial.play / facial.set names it; the first call builds the procedural ARKit-52 face
// shapes of its asset (counted in load_ms). Every skinned frame the player's 52 weights morph the
// face union vertices in bind space, skin_morph_offsets rotates the deltas by the vertex's LBS blend
// (exactly morph-before-skinning) and the offsets go to the facial stage of CharacterSkinning (item
// 225), which runs between the skinning and the soft tissue dispatch, together with the morphed
// normals and the eyelid shading record (gbuffer_face.slang). Soft tissue on the same character
// swings about the morphed shape (runtime_character_soft.cpp). facial.bake_lipsync is the offline
// phoneme -> viseme fallback.

#include "runtime_character_state.hpp"

#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/facial/viseme.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::runtime {


Result<std::filesystem::path> EngineRuntime::Impl::f2a_tool_path(const std::string& path) const {
    namespace fs = std::filesystem;
    if (path.empty()) return make_error(ErrorCode::InvalidArgument, "Empty path.");
    fs::path p = fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    if (p.is_relative()) p = (active_scene_dir.empty() ? fs::current_path() : active_scene_dir) / p;
    std::error_code abs_ec;
    p = fs::absolute(p, abs_ec).lexically_normal(); // a relative --scene leaves active_scene_dir relative
    std::vector<fs::path> roots = config.allowed_path_roots;
    if (roots.empty()) {
        roots = config.writable_roots;
        roots.push_back(fs::current_path());
        if (!active_scene_dir.empty()) roots.push_back(active_scene_dir);
    }
    for (const auto& r : roots) {
        std::error_code ec;
        const fs::path root = fs::absolute(r, ec).lexically_normal();
        const fs::path rel = p.lexically_relative(root);
        if (!ec && !rel.empty() && *rel.begin() != "..") return p;
    }
    return make_error(ErrorCode::InvalidArgument, "Path outside the allowed roots.", path);
}

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

// Item 225 eyelid shading at eyeBlink = 1 (all scale with the weight; 0 = the plain surface).
constexpr f32 kSquintCrease = 0.35f;     ///< crease share of eyeSquint
constexpr f32 kLowerLidCrease = 0.6f;    ///< the lower lid folds less
constexpr f32 kLidContactAo = 0.45f;     ///< occlusion where the lids (and the eye behind them) touch
constexpr f32 kLidContactWidth = 0.18f;  ///< its width in units of the eye opening
constexpr f32 kLidRoughness = 0.08f;     ///< stretched / folded lid skin is less glossy
constexpr f32 kLidShadowInsetM = 0.0015f; ///< caster inset against self shadowing of the folded lid

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

} // namespace

void EngineRuntime::Impl::CharacterRuntime::build_face(Asset& a) {
    if (a.face_built) return;
    a.face_built = true;
    const auto t0 = Clock::now();
    const animation::GltfRig& rig = a.asset->rig;
    const i32 head = animation::find_joint(rig.skin.joints, "head");
    if (rig.meshes.empty() || head < 0 || static_cast<usize>(head) >= rig.skin.inverse_bind_matrices.size()) {
        a.face_error = "facial: the character has no skinned mesh or no 'head' joint";
        return;
    }
    const animation::SkinnedMeshData& mesh = rig.meshes.front();
    std::vector<f32> head_weight(mesh.positions.size(), 0.0f);
    for (usize v = 0; v < head_weight.size(); ++v) {
        for (u32 q = 0; q < 4; ++q) {
            if (mesh.joints[v][q] == static_cast<u32>(head)) head_weight[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
        }
    }
    facial::FaceBuildParams params;
    params.head_joint = Vec3(glm::inverse(rig.skin.inverse_bind_matrices[static_cast<usize>(head)])[3]);
    auto set = facial::build_arkit_face_shapes(mesh.positions, mesh.normals, mesh.indices, head_weight, params, &a.face_report,
                                               &a.face_regions);
    if (set) {
        if (auto r = facial::build_blendshape_normals(*set, mesh.positions, mesh.normals, mesh.indices); !r) {
            set = std::unexpected(r.error());
        }
    }
    if (set) {
        a.face = std::make_shared<const facial::BlendshapeSet>(std::move(*set));
    } else {
        a.face_error = describe(set.error());
        spdlog::warn("Facial shapes disabled for {}: {}", a.asset->path, a.face_error);
    }
    load_ms += ms_since(t0);
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_facial(Instance& inst, Asset& a, f32 dt) {
    Facial& f = *inst.facial;
    auto t0 = Clock::now();
    f.player.update(dt);
    if (!a.face) return {};
    const facial::BlendshapeSet& set = *a.face;
    const facial::FaceRegions& regions = a.face_regions;
    const usize n = set.union_vertices.size();
    if (!f.embedded) {
        std::vector<render::CharacterFaceVertex> verts(n);
        for (usize k = 0; k < n; ++k) {
            const u32 v = set.union_vertices[k];
            verts[k] = {.vertex = v, .lid_u = regions.lid[v].x, .lid_v = std::abs(regions.lid[v].y)};
        }
        const auto e0 = Clock::now();
        if (auto r = skinning.set_face_vertices(inst.skin, verts); !r) return r;
        f.deltas.assign(n, Vec3(0.0f));
        f.normals.assign(n, Vec3(0.0f));
        f.offsets.assign(n, Vec4(0.0f));
        f.frame.assign(n, {});
        f.embedded = true;
        load_ms += ms_since(e0); // first call creates the pipeline: a load, not a frame cost
        t0 += Clock::now() - e0;
    }
    const std::span<const Mat4> palette = inst.anim->palette();
    const animation::SkinnedMeshData& mesh = a.asset->rig.meshes.front();
    const facial::ArkitWeights& w = f.player.weights();
    f.applied_targets = facial::accumulate_blendshapes(set, w, f.deltas);
    facial::skin_morph_offsets(set.union_vertices, f.deltas, mesh.joints, mesh.weights, palette, f.offsets);
    f32 mx = 0.0f;
    for (usize k = 0; k < n; ++k) {
        const Vec3 o(f.offsets[k]);
        mx = (std::max)(mx, glm::dot(o, o));
        f.frame[k] = {.offset = Vec4(o, 1.0f)};
    }
    f.max_offset_m = std::sqrt(mx);
    f.max_normal_turn_deg = 0.0f;
    if (f.shading) {
        f.max_normal_turn_deg = glm::degrees(facial::accumulate_blendshape_normals(set, w, mesh.normals, f.normals));
        const auto weight = [&w](std::string_view name) {
            const auto i = facial::arkit_index(name);
            return i ? std::clamp(w[*i], 0.0f, 1.0f) : 0.0f;
        };
        const f32 blink[2] = {weight("eyeBlinkLeft"), weight("eyeBlinkRight")};
        const f32 squint[2] = {weight("eyeSquintLeft"), weight("eyeSquintRight")};
        glm::mat3 blend(0.0f);
        const u32* blended = nullptr; // most of the face is rigid to the head: reuse the last blend
        for (usize k = 0; k < n; ++k) {
            const u32 v = set.union_vertices[k];
            if (blended == nullptr || mesh.weights[v] != mesh.weights[*blended] || mesh.joints[v] != mesh.joints[*blended]) {
                blend = glm::mat3(0.0f);
                for (glm::length_t q = 0; q < 4; ++q) {
                    const f32 jw = mesh.weights[v][q];
                    const u32 j = mesh.joints[v][static_cast<usize>(q)];
                    if (jw > 0.0f && j < palette.size()) blend += jw * glm::mat3(palette[j]);
                }
                blended = &set.union_vertices[k];
            }
            const Vec3 sn = blend * f.normals[k];
            const f32 len = glm::length(sn);
            const Vec3 normal = len > 1e-12f ? sn / len : f.normals[k];
            // Lid coordinates: v = height from the margin; everything below is 0 at blink = squint = 0.
            const Vec4 lid = regions.lid[v];
            const f32 closed = (std::max)(lid.z * blink[0], lid.w * blink[1]);
            const f32 crease = (lid.y < 0.0f ? kLowerLidCrease : 1.0f) * (std::max)(closed, kSquintCrease * (std::max)(lid.z * squint[0], lid.w * squint[1]));
            render::CharacterFaceFrame& out = f.frame[k];
            if (closed > 0.0f) {
                const f32 margin = lid.y / kLidContactWidth;
                out.offset.w = 1.0f - kLidContactAo * closed * std::exp(-margin * margin);
            }
            out.normal = Vec4(normal, kLidRoughness * crease);
            out.shadow = Vec4(normal * (-kLidShadowInsetM * closed), crease);
        }
    }
    if (auto r = skinning.set_face_frame(inst.skin, f.frame, f.shading); !r) return r;
    f.update_ms = ms_since(t0);
    f.update_ms_max = (std::max)(f.update_ms_max, f.update_ms);
    ++f.updates;
    facial_ms += f.update_ms;
    return {};
}

Result<u32> EngineRuntime::Impl::facial_play_clip(const std::string& entity, std::shared_ptr<const facial::FacialClip> clip,
                                                  const std::string& layer, f32 fade_in_s, f32 fade_out_s) {
    return facial_each(entity, true, [&](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
        f.player.play(layer, clip, {.fade_in_s = fade_in_s, .fade_out_s = fade_out_s, .mask = facial::ChannelMask::All});
    });
}

bool EngineRuntime::Impl::facial_layer_playing(const std::string& entity, const std::string& layer) const {
    if (!characters) return false;
    for (const auto& [id, inst] : characters->instances) {
        if (!inst.facial || (!entity.empty() && facial_label(world.raw(), id) != entity)) continue;
        return inst.facial->player.playing(layer);
    }
    return false;
}

#else

Result<u32> EngineRuntime::Impl::facial_play_clip(const std::string&, std::shared_ptr<const facial::FacialClip>,
                                                  const std::string&, f32, f32) {
    return make_error(ErrorCode::UnsupportedFeature, "facial needs the phase 3 subsystems.");
}
bool EngineRuntime::Impl::facial_layer_playing(const std::string&, const std::string&) const { return false; }

#endif

} // namespace yr::runtime
