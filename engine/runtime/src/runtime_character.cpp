// Item 202 (Phase D1-a): runtime glue of the character core. SkinnedCharacter entities follow their
// waypoint path (walk / stop with distance matching / reach with time warping), are posed by
// animation::CharacterAnimator (warping, foot IK on the physics ground, URO by screen height) and
// skinned on the GPU by render::CharacterSkinning in the "character_skinning" pass, which runs
// first in the frame so the G-Buffer, the CSM cascades and the RT BLAS refit read this frame's
// vertices. VatCrowd entities bake their clip once and draw as one instanced VAT draw. A scene
// without either component never creates the state object, the pass or any GPU resource.


#include "runtime_character_state.hpp"

#include "yunreal/ecs/transform_math.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/character_lod.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#endif

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

using namespace character_detail;

namespace {

/// Tangent frames along u of a mesh with UVs (Phase J-2b); empty without them.
[[nodiscard]] std::vector<Vec4> uv_tangents(const animation::SkinnedMeshData& m) {
    std::vector<Vec4> out;
    if (m.uvs.empty()) return out;
    std::vector<Vec3> along(m.positions.size(), Vec3(0.0f)), across(along);
    for (usize t = 0; t + 2 < m.indices.size(); t += 3) {
        const u32 i[3] = {m.indices[t], m.indices[t + 1], m.indices[t + 2]};
        const Vec3 e1 = m.positions[i[1]] - m.positions[i[0]], e2 = m.positions[i[2]] - m.positions[i[0]];
        const Vec2 u1 = m.uvs[i[1]] - m.uvs[i[0]], u2 = m.uvs[i[2]] - m.uvs[i[0]];
        const f32 det = u1.x * u2.y - u2.x * u1.y;
        if (std::abs(det) < 1e-14f) continue;
        for (const u32 v : i) {
            along[v] += (e1 * u2.y - e2 * u1.y) / det;
            across[v] += (e2 * u1.x - e1 * u2.x) / det;
        }
    }
    out.reserve(along.size());
    for (usize v = 0; v < along.size(); ++v) {
        const Vec3& n = m.normals[v];
        Vec3 t = along[v] - n * glm::dot(n, along[v]);
        const f32 l = glm::length(t);
        t = l > 1e-12f ? t / l : Vec3(1.0f, 0.0f, 0.0f);
        out.emplace_back(t, glm::dot(glm::cross(n, t), across[v]) < 0.0f ? -1.0f : 1.0f);
    }
    return out;
}

} // namespace

Result<EngineRuntime::Impl::CharacterRuntime::Asset*> EngineRuntime::Impl::CharacterRuntime::asset(
const std::filesystem::path& scene_dir, const std::string& rel, const std::string& face) {
    const std::string file_key = key_of(scene_dir / from_utf8(rel));
    std::string key = file_key;
    std::filesystem::path face_file;
    if (!face.empty()) { // still a name in the character's folder: other files are looked up next to it
        face_file = detail::resolve_scene_asset_path(scene_dir, face);
        std::string name = key_of(face_file);
        std::ranges::replace_if(name, [](char c) { return c == '/' || c == '\\' || c == ':'; }, '_');
        key += "#" + name;
    }
    if (auto it = assets.find(key); it != assets.end()) return &it->second;
    if (auto it = failed_assets.find(key); it != failed_assets.end()) return std::unexpected(it->second);
    const auto l0 = std::chrono::steady_clock::now();
    // One-time cost (GLB parse, mesh LODs, GPU upload): counted in load_ms, not in animate_ms.
    struct Timer {
        f64& acc;
        std::chrono::steady_clock::time_point t0;
        ~Timer() { acc += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
    } timer{load_ms, l0};
    const bool ready = prefetched != nullptr && prefetched->contains(file_key);
    auto a = ready ? prefetched->at(file_key) : animation::load_character_asset(from_utf8(file_key));
    if (!a) return std::unexpected(failed_assets.emplace(key, a.error()).first->second);
    Asset out{.asset = *a};
    if (!face.empty()) {
        if (auto r = sculpt(out, face_file, key); !r) return std::unexpected(failed_assets.emplace(key, r.error()).first->second);
        a = out.asset;
    }
    const animation::SkinnedMeshData& m = (*a)->rig.meshes.front();
    // Item 211: YR_SKINNED_LOD=1 builds the LODs from the qa_* pose displacements (bone-weight
    // aware) instead of positions only; unset = the position-only LODs below, unchanged.
    std::vector<animation::ClipDesc> lod_poses;
    if (const char* sk = std::getenv("YR_SKINNED_LOD"); sk != nullptr && sk[0] == '1') {
        for (const auto& c : (*a)->rig.clips) {
            if (c.name.starts_with("qa_")) lod_poses.push_back(c);
        }
    }
    auto skinned = lod_poses.empty() ? Result<animation::SkinnedLods>(make_error(ErrorCode::NotFound, "off"))
                                     : animation::generate_skinned_lods((*a)->crig, m, lod_poses);
    if (skinned) {
        out.indices = m.indices;
        u32 first = 0;
        out.lod[0] = {0u, static_cast<u32>(m.indices.size())};
        first = out.lod[0][1];
        for (u32 l = 0; l < 2u; ++l) {
            out.lod[l + 1] = {first, static_cast<u32>(skinned->indices[l].size())};
            out.indices.insert(out.indices.end(), skinned->indices[l].begin(), skinned->indices[l].end());
            first += out.lod[l + 1][1];
        }
    } else {
        asset::MeshAsset src;
        src.vertices.resize(m.positions.size());
        for (usize i = 0; i < m.positions.size(); ++i) src.vertices[i].position = {m.positions[i].x, m.positions[i].y, m.positions[i].z};
        src.indices = m.indices;
        const asset::MeshLods lods = asset::generate_mesh_lods(
            src, {.min_triangles = 2000, .target_ratio = {0.3f, 0.1f}, .target_error = {0.02f, 0.08f}});
        out.indices = m.indices;
        out.indices.insert(out.indices.end(), lods.indices.begin(), lods.indices.end());
        const u32 n0 = static_cast<u32>(m.indices.size());
        for (u32 l = 0; l < 3u; ++l) {
            out.lod[l] = lods.parts.empty() ? std::array<u32, 2>{0u, n0}
                                            : std::array<u32, 2>{lods.parts[0][l].first_index, lods.parts[0][l].index_count};
        }
    }
    auto mesh = skinning.add_mesh({.positions = m.positions, .normals = m.normals, .tangents = uv_tangents(m), .uvs = m.uvs,
                                   .joints = m.joints, .weights = m.weights, .indices = out.indices,
                                   .keep_rest = (*a)->crig.desc().correctives.has_value()},
                                  (*a)->crig.joint_count());
    if (!mesh) return std::unexpected(failed_assets.emplace(key, mesh.error()).first->second);
    out.mesh_id = *mesh;
    // Item 212: YR_ANIM_OZZ=1 evaluates the poses with ozz SoA jobs (=compress: optimizer-reduced
    // keys); unset = the scalar CharacterRig path, unchanged.
    if (const char* oz = std::getenv("YR_ANIM_OZZ"); oz != nullptr && oz[0] != '\0' && oz[0] != '0') {
        const animation::OzzPoseOptions opt{.optimize = std::string_view(oz) == "compress"};
        auto ozz = animation::OzzCharacterAnimations::create((*a)->crig, (*a)->rig.clips, opt);
        if (ozz) {
            out.ozz = *ozz;
        } else {
            spdlog::warn("YR_ANIM_OZZ: {} (scalar path kept)", describe(ozz.error()));
        }
    }
    return &assets.emplace(key, std::move(out)).first->second;
}

void EngineRuntime::Impl::CharacterRuntime::skip(u64 entity, const Error& e) {
    ++skipped;
    skip_error = describe(e);
    if (warned.insert(entity).second) spdlog::warn("Character entity #{} skipped: {}", entity, skip_error);
}

void EngineRuntime::Impl::CharacterRuntimeDeleter::operator()(CharacterRuntime* p) const noexcept { delete p; }

void EngineRuntime::Impl::release_characters() { characters.reset(); }

Result<void> EngineRuntime::Impl::update_characters(const CharacterFrameView& view,
                                                    std::vector<render::PbrDrawItem>& draws,
                                                    std::vector<render::RtDrawItem>* rt) {
    flecs::world& w = world.raw();
    bool any = false;
    w.each([&](const ecs::SkinnedCharacter& c) { any |= c.enabled && !c.character.empty(); });
    w.each([&](const ecs::VatCrowd& c) { any |= c.enabled && !c.character.empty() && c.count > 0; });
    if (!any) {
        if (characters) release_characters(); // scene changed: nothing left to draw
        return {};
    }
    if (!device) return {};
    if (!characters) {
        characters.reset(new CharacterRuntime());
        characters->device = device.get();
        characters->prefetched = &character_prefetch;
        if (auto r = characters->skinning.initialize(*device); !r) {
            characters->failed = true;
            characters->error = describe(r.error());
            spdlog::warn("Characters disabled for this scene: {}", characters->error);
        }
    }
    CharacterRuntime& cr = *characters;
    cr.pass_needed = false;
    if (cr.failed) return {};
    const auto t0 = std::chrono::steady_clock::now();
    const f64 load0 = cr.load_ms + cr.vat_bake_ms;
    const f32 dt = cr.last_sim_time < 0.0f ? 0.0f : std::clamp(sim_time_seconds - cr.last_sim_time, 0.0f, 10.0f);
    cr.soft_ms = 0.0;
    cr.correctives_ms = 0.0;
    cr.facial_ms = 0.0;
    cr.garment_ms = 0.0;
    cr.hair_draws.clear();
    cr.skin_draws.clear();
    cr.last_sim_time = sim_time_seconds;
    ++cr.frame;
    cr.skipped = 0;

    // Ground under a point: physics ray down (static level geometry), else the given fallback height.
    const auto ground = [&](const Vec3& from, f32 max_dist) -> std::optional<animation::GroundHit> {
        if (!physics_initialized) return std::nullopt;
        auto hit = physics_world.raycast(from, Vec3(0.0f, -1.0f, 0.0f), max_dist);
        if (!hit) return std::nullopt;
        return animation::GroundHit{.point = hit->point, .normal = hit->normal};
    };

    // Item 207: a character with invalid input (scene file or live edit) or a failed load / upload is
    // skipped with one warning; the frame and the other characters are unaffected.
    w.each([&](flecs::entity e, ecs::SkinnedCharacter& c, ecs::Transform& tr) {
        if (!c.enabled || c.character.empty()) return;
        if (auto r = animation::validate_skinned_character(c); !r) {
            cr.skip(e.id(), r.error());
            return;
        }
        auto a = cr.asset(active_scene_dir, c.character, c.face);
        if (!a && !c.face.empty()) { // drawn with its own face: a bad preset must not hide the character
            cr.skip(e.id(), a.error());
            a = cr.asset(active_scene_dir, c.character);
        }
        if (!a) {
            cr.skip(e.id(), a.error());
            return;
        }
        auto& inst = cr.instances[e.id()];
        if (!inst.anim || inst.key != (*a)->asset->path) {
            if (inst.anim) {
                cr.drop_garments(inst);
                cr.drop_hair(inst);
                cr.drop_skin(inst);
                cr.skinning.remove_instance(inst.skin);
            }
            auto s = cr.skinning.add_instance((*a)->mesh_id);
            if (!s) {
                cr.instances.erase(e.id()); // its old skin (if any) is already removed
                cr.skip(e.id(), s.error());
                return;
            }
            inst = {};
            inst.key = (*a)->asset->path;
            inst.anim = std::make_unique<animation::CharacterAnimator>((*a)->asset);
            if ((*a)->ozz) inst.anim->attach_ozz((*a)->ozz);
            inst.skin = *s;
        }
        inst.seen = cr.frame;
        const animation::CharacterAsset& asset = *(*a)->asset;
        // Draws: this instance's skinned vertex buffer (G-Buffer, CSM) and its BLAS (refit).
        const auto emit = [&](const Mat4& m, u32 interval) {
            const render::CharacterSkinView v = cr.skinning.view(inst.skin);
            render::PbrMaterialData mat{};
            mat.base_color_factor = c.base_color;
            mat.roughness_factor = c.roughness;
            mat.metallic_factor = c.metallic;
            mat.emissive_factor = c.emissive;
            if (!c.material.empty()) detail::apply_material_file(active_scene_dir, c.material, mat);
            const auto model_arr = to_arr(m);
            const usize first_garment = draws.size();
            if (inst.garments) {
                cr.emit_garments(inst, active_scene_dir, model_arr, inst.has_prev ? inst.prev_model : model_arr, c.ray_traced, draws, rt);
            }
            const auto& lod = (*a)->lod[CharacterRuntime::lod_level(interval)];
            render::PbrDrawItem d{.model_matrix = model_arr,
                                  .prev_model_matrix = inst.has_prev ? inst.prev_model : model_arr,
                                  .vertex_buffer = v.vertex_buffer,
                                  .index_buffer = v.index_buffer,
                                  .index_count = lod[1],
                                  .first_index = lod[0],
                                  .material = mat};
            d.deform.prev_positions = v.prev_positions;
            d.deform.shadow_range = (*a)->lod[(std::min)(CharacterRuntime::lod_level(interval) + 1u, 2u)];
            if (v.face_shade.is_valid()) { // item 225: animated face, eyelids need the caster at the drawn LOD
                d.deform.face_shade = v.face_shade;
                d.deform.face_history = v.prev_positions.is_valid();
                if (!d.deform.face_history) d.deform.prev_positions = v.history_positions;
                d.deform.shadow_range = lod;
            }
            // Phase I-4: bounds of a standing person; other proportions only shift the sweep's ends.
            const auto* fade = e.try_get<ecs::CameraFade>(); // Phase K: too close to the camera
            const SurfaceFxDraw fx = !e.has<ecs::SurfaceFx>() && fade == nullptr
                                         ? SurfaceFxDraw{}
                                         : surface_fx_for(e, m, {-0.55f, 0.0f, -0.4f, 0.55f, 1.9f, 0.4f}, view.camera, fx_wait);
            d.material.fx = fx.surface;
            if (fade != nullptr) {
                for (usize i = first_garment; i < draws.size(); ++i) draws[i].material.fx = fx.surface;
            }
            for (const auto& extra : {fx.cloak, fx.see_through}) {
                if (!extra) continue;
                render::PbrDrawItem overlay = d;
                overlay.deform = {}; // the transparent pass reads the skinned vertices as they are
                overlay.material.transparent = true;
                overlay.material.alpha_cutoff = 0.0f;
                overlay.material.fx = extra;
                draws.push_back(std::move(overlay));
            }
            if (inst.skin_look && !fx.hidden && !fx.surface && !fx.cloak) { // an effect on the surface keeps the ordinary look
                cr.emit_skin(inst, d, m, [this](const std::filesystem::path& p, bool srgb) { return get_or_upload_texture(p, srgb); }, draws);
            }
            if (!fx.hidden) draws.push_back(std::move(d));
            if (inst.hair && !fx.hidden && (fade == nullptr || fade->amount < 0.5f)) cr.emit_hair(inst, m, draws);
            inst.prev_model = model_arr;
            inst.has_prev = true;
            if (rt && c.ray_traced && cr.rt_mode != "off" && !fx.hidden) {
                rt->push_back(render::RtDrawItem{
                    .vertex_buffer = v.vertex_buffer,
                    .index_buffer = v.index_buffer,
                    .vertex_count = v.vertex_count,
                    .vertex_stride_bytes = sizeof(asset::Vertex),
                    .index_count = (*a)->lod[0][1], // LOD0 for rays (the BLAS topology never changes)
                    .model_matrix = model_arr,
                    .base_color = mat.base_color_factor,
                    .emissive = mat.emissive_factor,
                    .roughness = mat.roughness_factor,
                    .metallic = mat.metallic_factor,
                    .update = !inst.skinned ? render::RtGeometryUpdate::Static
                              : cr.rt_mode == "rebuild" ? render::RtGeometryUpdate::Rebuild
                                                        : render::RtGeometryUpdate::Refit,
                });
            }
            cr.pass_needed = true;
        };
        // Item 205: a scrubbing forensic timeline poses the character from its keyframe cache;
        // nothing advances (path, animator and URO keep their live state for the resume).
        Mat4 scrub_model(1.0f);
        if (forensic_character_pose(e.id(), static_cast<u32>(inst.anim->palette().size()), scrub_model, cr.scrub_palette)) {
            if (auto r = cr.skinning.set_palette(inst.skin, cr.scrub_palette); !r) {
                cr.skip(e.id(), r.error()); // item 207: this character only
                return;
            }
            if (!c.garments.empty() || inst.garments) {
                if (auto r = cr.update_garments(inst, c.garments, **a, active_scene_dir, 0.0f, scrub_model, cr.scrub_palette); !r) {
                    cr.skip(e.id(), r.error());
                    return;
                }
            }
            if (!c.hair.empty() || inst.hair) {
                if (auto r = cr.update_hair(inst, c.hair, **a, active_scene_dir, cr.scrub_palette); !r) cr.skip(e.id(), r.error());
            }
            if (!c.skin.empty() || inst.skin_look) {
                if (auto r = cr.update_skin(inst, c.skin, **a, active_scene_dir, cr.scrub_palette); !r) cr.skip(e.id(), r.error());
            }
            inst.skinned = true;
            emit(scrub_model, 1u);
            return;
        }

        // Path following (gameplay): feet position, facing, speed, stop distance.
        Vec3 p(tr.position[0], tr.position[1], tr.position[2]);
        if (!inst.facing_init) {
            inst.facing = glm::radians(tr.rotation_euler_deg[1]);
            inst.facing_init = true;
        }
        animation::AnimatorInput in{};
        f32 travel = inst.facing;
        const f32 stop_len = asset.stop && !asset.stop->distance_m.empty() ? asset.stop->distance_m.back() : 0.0f;
        // Sub-stepped at 30 Hz so a long sim.step (MCP) walks the path like the game loop would.
        SequenceCharacter seq; // item 239: an active cutscene drives this character, gameplay motion holds
        const bool sequenced = sequence_character(e, seq);
        if (seq.moved) travel = inst.facing = glm::radians(tr.rotation_euler_deg[1]);
        for (f32 left = c.path.empty() || sequenced ? 0.0f : dt; left > 0.0f;) {
            const f32 h = (std::min)(left, 1.0f / 30.0f);
            left -= h;
            in.speed_mps = 0.0f;
            in.stopping = false;
            in.reach = false;
            c.waypoint = (std::min)(c.waypoint, static_cast<u32>(c.path.size() - 1u));
            const Vec3 target(c.path[c.waypoint][0], p.y, c.path[c.waypoint][2]);
            const Vec3 to = target - p;
            const f32 dist = glm::length(Vec3(to.x, 0.0f, to.z));
            const bool last = !c.loop && c.waypoint + 1u == c.path.size();
            if (dist > 1e-3f) travel = std::atan2(to.x, to.z);
            if (inst.pause_left > 0.0f) {
                inst.pause_left -= h;
            } else if (last && dist <= stop_len + 1e-3f) {
                // Distance matching: decelerate over the stop clip's travel, the clip follows the distance.
                const f32 v = c.speed_mps * std::clamp(dist / (std::max)(stop_len, 1e-3f), 0.2f, 1.0f);
                const f32 step = (std::min)(dist, v * h);
                if (dist > 1e-3f) p += glm::normalize(Vec3(to.x, 0.0f, to.z)) * step;
                in.stopping = true;
                in.stop_remaining_m = (std::max)(0.0f, dist - step);
            } else if (dist > 1e-3f) {
                const f32 step = (std::min)(dist, c.speed_mps * h);
                p += glm::normalize(Vec3(to.x, 0.0f, to.z)) * step;
                in.speed_mps = c.speed_mps;
                if (step >= dist - 1e-4f && !last) {
                    c.waypoint = (c.waypoint + 1u) % static_cast<u32>(c.path.size());
                    inst.pause_left = c.pause_s;
                }
            }
            if (last && dist <= 1e-3f && c.reach_at_end && !inst.reached) {
                in.reach = true;
                in.time_to_contact = (std::max)(0.0f, c.reach_contact_s - inst.reach_timer);
                inst.reach_timer += h;
            }
            if (in.speed_mps > 0.0f || in.stopping) {
                const f32 max_turn = glm::radians(c.turn_rate_deg) * h;
                inst.facing = wrap_pi(inst.facing + std::clamp(wrap_pi(travel - inst.facing), -max_turn, max_turn));
            }
        }
        if (dt > 0.0f) {
            inst.last_motion = in;
            inst.last_motion.travel_yaw = travel;
        } else if (!c.path.empty() && !sequenced) { // paused (editor / MCP between sim.step): keep the gait, not idle
            in = inst.last_motion;
            travel = inst.last_motion.travel_yaw;
        }
        if (!seq.moved) { // sequenced: the authored height and rotation as they are
            if (auto g = ground(p + Vec3(0.0f, 1.0f, 0.0f), 3.0f)) p.y = g->point.y;
            tr.position = {p.x, p.y, p.z};
            tr.rotation_euler_deg[1] = glm::degrees(inst.facing);
        }
        in.travel_yaw = travel;
        in.facing_yaw = inst.facing;
        in.solver = c.ik_solver == "fabrik" ? animation::FootIkSolver::Fabrik : animation::FootIkSolver::TwoBone;
        in.rigid_twist = c.twist == "rigid";
        in.joint_limits = c.joint_limits;
        in.self_collision = c.self_collision;
        if (!c.pose_clip.empty()) {
            const auto it = std::ranges::find_if(asset.rig.clips, [&](const auto& cl) { return cl.name == c.pose_clip; });
            in.pose_clip = it == asset.rig.clips.end() ? -1 : static_cast<i32>(it - asset.rig.clips.begin());
            in.pose_time = c.pose_time_s;
        }
        if (seq.animation != nullptr) {
            const auto resolve = [&](const std::string& name, f32& time, bool loop) -> i32 {
                const auto it = std::ranges::find_if(asset.rig.clips, [&](const auto& cl) { return cl.name == name; });
                if (it == asset.rig.clips.end()) return -1;
                if (loop && it->duration_sec > 0.0f) time = std::fmod(time, it->duration_sec);
                return static_cast<i32>(it - asset.rig.clips.begin());
            };
            in.pose_time = seq.animation->time_s;
            in.pose_clip = resolve(seq.animation->clip, in.pose_time, seq.animation->loop);
            in.pose_from_time = seq.animation->from_time_s;
            in.pose_from_clip = seq.animation->from_clip.empty()
                                    ? -1
                                    : resolve(seq.animation->from_clip, in.pose_from_time, seq.animation->from_loop);
            in.pose_blend = seq.animation->blend;
        }

        // URO: update interval from the projected height; skipped frames keep the last palette.
        const Mat4 model = ecs::world_matrix(e, tr);
        const f32 dist_cam = glm::length(Vec3(model[3]) - view.camera);
        in.lod = forced_lod(sequenced ? "full" : c.lod, animation::screen_height_px(asset.crig.desc().height_m, dist_cam, view.fov_y_rad,
                                                               view.viewport_height));
        in.lod.foot_ik = in.lod.foot_ik && c.foot_ik;
        if (!c.garments.empty()) in.lod.interval = 1; // cloth needs every pose: a skipped frame would jump through it
        inst.lod_interval = in.lod.interval;
        inst.pending_dt += dt;
        inst.skinned = !inst.has_prev || ((cr.frame + mix(e.id())) % in.lod.interval) == 0u;
        if (inst.skinned) {
            const f32 step_dt = inst.pending_dt;
            inst.pending_dt = 0.0f;
            std::span<const Mat4> active_palette;
            if (inst.anim_graph) {
                // Phase G3-a: ozz v0.17 AnimGraph drives this instance (off by default when null).
                if (auto r = inst.anim_graph->evaluate(step_dt); !r) {
                    cr.skip(e.id(), r.error());
                    return;
                }
                if (inst.anim_graph->root_motion_enabled()) {
                    const anim::RootMotionDelta& rm = inst.anim_graph->stats().root_motion;
                    const Quat facing_q = glm::angleAxis(inst.facing, Vec3(0.0f, 1.0f, 0.0f));
                    const Vec3 world_delta = facing_q * rm.translation;
                    p += world_delta;
                    inst.root_motion_accum += world_delta;
                    const f32 dyaw = 2.0f * std::atan2(rm.rotation.y, rm.rotation.w);
                    inst.facing = wrap_pi(inst.facing + dyaw);
                    inst.root_motion_yaw_rad += dyaw;
                    tr.position = {p.x, p.y, p.z};
                    tr.rotation_euler_deg[1] = glm::degrees(inst.facing);
                }
                active_palette = inst.anim_graph->skinning_palette();
            } else {
                inst.anim->update(step_dt, in, model, ground);
                active_palette = inst.anim->palette();
            }
            if (auto r = cr.skinning.set_palette(inst.skin, active_palette); !r) {
                cr.skip(e.id(), r.error()); // instance kept (seen), not drawn this frame
                return;
            }
            if (c.pose_correctives > 0.0f && in.lod.interval == 1u) { // Phase J-2b, off by default; far characters stay plain
                if (auto r = cr.update_correctives(inst, c.pose_correctives, **a, active_palette); !r) {
                    cr.skip(e.id(), r.error()); // drawn uncorrected: a bad file must not hide the character
                }
            } else {
                inst.correctives.reset();
            }
            forensic_record_character(e.id(), model, active_palette); // item 205 (keyframes only)
            if (inst.facial) { // Item 221, only after a facial.play / facial.set on this character
                if (auto r = cr.update_facial(inst, **a, step_dt); !r) {
                    cr.skip(e.id(), r.error());
                    return;
                }
            }
            if (!c.soft_tissue.empty() || !inst.soft_key.empty()) { // Item 204, off by default
                if (auto r = cr.update_soft(inst, c, **a, step_dt, model, in.lod.interval); !r) {
                    cr.skip(e.id(), r.error()); // item 207 rule: a soft upload failure skips this character only
                    return;
                }
            }
            if (!c.garments.empty() || inst.garments) { // Phase I-1b, off by default
                if (auto r = cr.update_garments(inst, c.garments, **a, active_scene_dir, step_dt, model, active_palette); !r) {
                    cr.skip(e.id(), r.error()); // drawn without them: a bad garment file must not hide the character
                }
            }
            if (!c.hair.empty() || inst.hair) { // Phase J-1, off by default
                if (auto r = cr.update_hair(inst, c.hair, **a, active_scene_dir, active_palette); !r) {
                    cr.skip(e.id(), r.error()); // drawn bald: a bad recipe must not hide the character
                }
            }
            if (!c.skin.empty() || inst.skin_look) { // Phase J-3, off by default
                if (auto r = cr.update_skin(inst, c.skin, **a, active_scene_dir, active_palette); !r) {
                    cr.skip(e.id(), r.error()); // drawn with the plain material
                }
            }
            if (!inst.anim_graph && inst.anim->stats().state == animation::LocoState::Reach &&
                inst.anim->stats().clip_time >= asset.rig.clips[static_cast<usize>(asset.clip_reach)].duration_sec) {
                inst.reached = true;
            }
        }
        static constexpr const char* kStates[] = {"idle", "walk", "stop", "reach"};
        const std::string state = inst.anim_graph ? inst.anim_graph->stats().active_state
                                                  : std::string(kStates[static_cast<u32>(inst.anim->stats().state)]);
        if (c.state != state) {
            c.state = state;
            c.state_time_s = 0.0f;
        }
        c.state_time_s += dt;

        const Mat4 draw_model = inst.anim_graph && inst.anim_graph->root_motion_enabled() ? ecs::world_matrix(e, tr) : model;
        emit(draw_model, in.lod.interval);
    });
    for (auto it = cr.instances.begin(); it != cr.instances.end();) {
        if (it->second.seen != cr.frame) {
            cr.drop_garments(it->second);
            cr.drop_hair(it->second);
            cr.drop_skin(it->second);
            cr.skinning.remove_instance(it->second.skin);
            it = cr.instances.erase(it);
        } else {
            ++it;
        }
    }

    // VAT crowds (runtime_character_crowd.cpp).
    if (auto r = cr.update_crowds(w, active_scene_dir, view, dt, ground, draws); !r) return std::unexpected(r.error());
    cr.animate_ms = (std::max)(0.0, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() -
                                        (cr.load_ms + cr.vat_bake_ms - load0));
    cr.animate_ms_max = (std::max)(cr.animate_ms_max, cr.animate_ms);
    return {};
}

Result<void> EngineRuntime::Impl::register_character_pass(render::RenderGraph& graph) {
    if (!characters || !characters->pass_needed || !characters->skinning.initialized()) return {};
    if (auto r = graph.add_resource({.name = "character_skin_token", .format = "R16_FLOAT", .fixed_width = 1u,
                                     .fixed_height = 1u, .uav = true});
        !r && r.error().code != ErrorCode::AlreadyExists) {
        return r;
    }
    const render::RdgPassDesc pass{.name = "character_skinning", .type = render::RdgPassType::Compute,
                                   .reads = {}, .writes = {"character_skin_token"}};
    CharacterRuntime* cr = characters.get();
    auto cb = [cr](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext&) -> Result<void> {
        return cr->skinning.record(cmd);
    };
    // First in declaration order: Kahn's sort runs ready passes by declaration, so the vertices are
    // written before the CSM cascades, the G-Buffer and rt_accel_build (BLAS refit) read them.
    auto added = graph.add_pass_before("shadow_cascades", pass, cb);
    if (!added && added.error().code == ErrorCode::NotFound) added = graph.add_pass_before("gbuffer", pass, cb);
    if (!added && added.error().code == ErrorCode::NotFound) added = graph.add_pass(pass, cb);
    if (!added) return added;
    return graph.mark_output("character_skin_token");
}

#else

void EngineRuntime::Impl::CharacterRuntimeDeleter::operator()(CharacterRuntime*) const noexcept {}
struct EngineRuntime::Impl::CharacterRuntime {};
void EngineRuntime::Impl::release_characters() {}
Result<void> EngineRuntime::Impl::update_characters(const CharacterFrameView&, std::vector<render::PbrDrawItem>&,
                                                    std::vector<render::RtDrawItem>*) {
    return {};
}
Result<void> EngineRuntime::Impl::register_character_pass(render::RenderGraph&) { return {}; }

#endif

} // namespace yr::runtime
