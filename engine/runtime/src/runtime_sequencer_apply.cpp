// Item 239 (Phase G2-c): writes the evaluated sequence state onto the scene: camera, transforms, lights,
// characters (pose hook + facial layer) and audio voices. Gameplay values are kept aside by entity name
// and come back at the end, so an override never reaches a save or a scene.patch (SequencerSuspend).
#include "runtime_sequencer_state.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "runtime_character_state.hpp"
#endif

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace {

[[nodiscard]] flecs::entity find_entity(ecs::World& world, const std::string& name) {
    return flecs::entity(world.raw(), name.empty() ? 0 : detail::find_scene_entity<ecs::Transform>(world, name));
}

/// The camera the renderer draws from.
[[nodiscard]] flecs::entity scene_camera(ecs::World& world) {
    flecs::entity out;
    world.raw().each([&](flecs::entity e, const ecs::Camera& cam, const ecs::Transform&) {
        if (!out.is_valid() || cam.primary) out = e;
    });
    return out;
}

[[nodiscard]] sequencer::CameraPose pose_of(const ecs::Transform& tr, f32 fov) {
    return {.position = {tr.position[0], tr.position[1], tr.position[2]}, .yaw_deg = tr.rotation_euler_deg[1],
            .pitch_deg = tr.rotation_euler_deg[0], .fov_deg = fov, .roll_deg = tr.rotation_euler_deg[2]};
}

[[nodiscard]] camera::Pose to_pose(const sequencer::CameraPose& p) {
    return {.position = p.position, .yaw_deg = p.yaw_deg, .pitch_deg = p.pitch_deg, .roll_deg = p.roll_deg, .fov_deg = p.fov_deg};
}

struct LightRef {
    f32* intensity = nullptr;
    std::array<f32, 3>* color = nullptr;
};

[[nodiscard]] LightRef light_of(flecs::entity e) {
    if (!e.is_valid() || !e.is_alive()) return {};
    if (auto* p = e.try_get_mut<ecs::PointLight>()) return {&p->intensity_lumens, &p->color};
    if (auto* d = e.try_get_mut<ecs::DirectionalLight>()) return {&d->intensity_lux, &d->color};
    return {};
}

} // namespace

// ---- camera ----------------------------------------------------------------------------------------

sequencer::CameraPose EngineRuntime::Impl::sequence_gameplay_pose() {
    SequencerRuntime::CameraHold& h = sequencer_rt->camera;
    if (h.held) return pose_of(h.live, h.live_fov);
    const flecs::entity e = scene_camera(world);
    return e.is_valid() ? pose_of(e.get<ecs::Transform>(), e.get<ecs::Camera>().fov_deg) : sequencer::CameraPose{};
}

void EngineRuntime::Impl::write_sequence_camera(const sequencer::CameraPose& pose, f32 weight,
                                                const camera::Inertializer* inertia) {
    SequencerRuntime::CameraHold& h = sequencer_rt->camera;
    const flecs::entity e = scene_camera(world);
    if (!e.is_valid()) return;
    auto& tr = e.get_mut<ecs::Transform>();
    auto& cam = e.get_mut<ecs::Camera>();
    // Anything other than our last write comes from gameplay (director, script, patch): keep it as live.
    if (!h.held || tr.position != h.written.position || tr.rotation_euler_deg != h.written.rotation_euler_deg ||
        cam.fov_deg != h.written_fov) {
        h.live = tr;
        h.live_fov = cam.fov_deg;
        h.held = true;
    }
    const sequencer::CameraPose live = pose_of(h.live, h.live_fov);
    sequencer::CameraPose p = weight >= 1.0f ? pose : sequencer::blend_pose(live, pose, weight);
    if (inertia != nullptr) {
        const camera::Pose q = inertia->apply(to_pose(live));
        p = {.position = q.position, .yaw_deg = q.yaw_deg, .pitch_deg = q.pitch_deg, .fov_deg = q.fov_deg, .roll_deg = q.roll_deg};
    }
    tr.position = {p.position.x, p.position.y, p.position.z};
    tr.rotation_euler_deg = {p.pitch_deg, p.yaw_deg, p.roll_deg};
    cam.fov_deg = std::clamp(p.fov_deg, 5.0f, 150.0f);
    h.written = tr;
    h.written_fov = cam.fov_deg;
    if (sequencer_rt->installed) {
        sequencer_rt->shown.push(sequencer_rt->camera_clock, to_pose(p));
        sequencer_rt->live_history.push(sequencer_rt->camera_clock, to_pose(live));
    }
}

void EngineRuntime::Impl::release_sequence_camera() {
    SequencerRuntime::CameraHold& h = sequencer_rt->camera;
    if (!h.held) return;
    h.held = false;
    const flecs::entity e = scene_camera(world);
    if (!e.is_valid()) return;
    auto& tr = e.get_mut<ecs::Transform>();
    auto& cam = e.get_mut<ecs::Camera>();
    if (tr.position != h.written.position || tr.rotation_euler_deg != h.written.rotation_euler_deg || cam.fov_deg != h.written_fov) return;
    tr = h.live;
    cam.fov_deg = h.live_fov;
}

void EngineRuntime::Impl::sequence_end_blend_out() {
    sequencer_rt->blend_out_s = 0.0f;
    release_sequence_camera();
}

void EngineRuntime::Impl::apply_sequence_blend_out() {
    SequencerRuntime& rt = *sequencer_rt;
    if (rt.inertia.duration() > 0.0f) {
        write_sequence_camera(rt.pose, 1.0f, &rt.inertia);
        return;
    }
    const f32 u = std::clamp(rt.blend_out_t / rt.blend_out_s, 0.0f, 1.0f);
    write_sequence_camera(rt.pose, 1.0f - u * u * (3.0f - 2.0f * u));
}

void EngineRuntime::Impl::tick_sequence_blend_out(f32 dt) {
    SequencerRuntime& rt = *sequencer_rt;
    if (rt.blend_out_s <= 0.0f) return;
    rt.blend_out_t += dt;
    rt.inertia.advance(dt);
    if (rt.blend_out_t >= rt.blend_out_s || (rt.inertia.duration() > 0.0f && !rt.inertia.active())) sequence_end_blend_out();
    else apply_sequence_blend_out();
}

EngineRuntime::Impl::SequenceOptics EngineRuntime::Impl::sequence_optics() const {
    SequenceOptics o;
    if (!sequencer_rt || sequencer_rt->suspended > 0) return o;
    const SequencerRuntime& rt = *sequencer_rt;
    const bool playing = rt.installed && rt.state.camera.active;
    if (!playing && rt.blend_out_s <= 0.0f) return o;
    o.any = true;
    o.focus_m = rt.pose.focus_m > 0.0f ? rt.pose.focus_m : 10.0f;
    if (!playing) {
        const f32 u = std::clamp(rt.blend_out_t / rt.blend_out_s, 0.0f, 1.0f);
        o.gameplay = u * u * (3.0f - 2.0f * u);
        // The cutscene's blur closes down instead of switching off.
        if (rt.pose.f_stop > 0.0f) o.f_stop = rt.pose.f_stop / std::max(1.0f - o.gameplay, 0.01f);
        return o;
    }
    const sequencer::CameraShot& shot = rt.player.sequence().camera[rt.state.camera.shot.index];
    o.gameplay = 0.0f;
    o.f_stop = rt.pose.f_stop;
    o.shutter_angle_deg = shot.shutter_angle_deg;
    o.focus_entity = shot.focus_entity;
    o.move = shot.move.empty() ? "locked" : shot.move;
    o.move_strength = shot.move_strength;
    return o;
}

// ---- transforms, lights, faces ---------------------------------------------------------------------

void EngineRuntime::Impl::apply_sequence_state() {
    SequencerRuntime& rt = *sequencer_rt;
    if (!rt.installed || rt.suspended > 0) return;
    const sequencer::Sequence& seq = rt.player.sequence();

    // A track that is not active yet (scrubbed back before its first key) shows the gameplay value.
    std::erase_if(rt.base_transforms, [&](const auto& kv) {
        if (std::ranges::find(rt.state.transforms, kv.first, &sequencer::TransformState::entity) != rt.state.transforms.end()) return false;
        if (const flecs::entity e = find_entity(world, kv.first); e.is_valid()) e.get_mut<ecs::Transform>() = kv.second;
        return true;
    });
    for (const auto& [name, base] : rt.base_lights) {
        const LightRef l = light_of(find_entity(world, name));
        if (l.intensity == nullptr) continue;
        *l.intensity = base.intensity; // a channel without a key at t keeps the gameplay value
        *l.color = base.color;
    }
    for (const sequencer::TransformState& t : rt.state.transforms) {
        const flecs::entity e = find_entity(world, t.entity);
        if (!e.is_valid()) continue;
        auto& tr = e.get_mut<ecs::Transform>();
        rt.base_transforms.try_emplace(t.entity, tr);
        tr.position = {t.position.x, t.position.y, t.position.z};
        tr.rotation_euler_deg = {t.rotation_euler_deg.x, t.rotation_euler_deg.y, t.rotation_euler_deg.z};
    }
    for (const sequencer::LightState& s : rt.state.lights) {
        const LightRef l = light_of(find_entity(world, s.entity));
        if (l.intensity == nullptr) continue;
        rt.base_lights.try_emplace(s.entity, SequencerRuntime::Light{*l.intensity, *l.color});
        if (s.intensity) *l.intensity = *s.intensity;
        if (s.color) *l.color = *s.color;
    }

    rt.pose = sequencer::resolve_camera(seq, rt.state, rt.base_pose, [this](const std::string& name) -> std::optional<Vec3> {
        const flecs::entity e = find_entity(world, name);
        if (!e.is_valid()) return std::nullopt;
        return Vec3(ecs::world_matrix(e)[3]);
    }, config.height > 0u ? static_cast<f32>(config.width) / static_cast<f32>(config.height) : 16.0f / 9.0f);
    if (rt.state.camera.active) write_sequence_camera(rt.pose, 1.0f);
    else release_sequence_camera();

#ifdef YR_RUNTIME_HAS_PHASE3
    std::set<std::string> talking;
    for (const sequencer::DialogueState& d : rt.state.dialogue) {
        const sequencer::DialogueCue& cue = seq.dialogue[d.index];
        if (cue.lipsync.empty()) continue;
        const auto clip = sequence_facial_clip(cue.lipsync);
        if (!clip) continue;
        facial::ArkitWeights weights{};
        facial::ClipSampler(clip.get()).sample(d.time_s, weights);
        // Not found is normal before the first frame of the character: applied again with the next one.
        if (facial_each(cue.speaker, true, [&](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
                f.player.set_pose("sequence", weights, {.fade_in_s = 0.0f, .fade_out_s = 0.0f});
            })) {
            talking.insert(cue.speaker);
        }
    }
    for (const std::string& name : rt.lips) {
        if (talking.contains(name)) continue;
        (void)facial_each(name, false, [](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
            f.player.stop("sequence", 0.0f);
        });
    }
    rt.lips = std::move(talking);
#endif
}

void EngineRuntime::Impl::release_sequence_overrides(bool finish) {
    SequencerRuntime& rt = *sequencer_rt;
    const sequencer::Sequence& seq = rt.player.sequence();
    const auto keeps = [&](const auto& tracks, const std::string& name) {
        return finish && std::ranges::any_of(tracks, [&](const auto& t) { return t.entity == name && t.on_end == "keep"; });
    };
    for (const auto& [name, base] : rt.base_transforms) {
        const flecs::entity e = find_entity(world, name);
        if (!e.is_valid()) continue;
        auto& tr = e.get_mut<ecs::Transform>();
        const bool keep = keeps(seq.transforms, name);
        if (!keep) tr = base;
#ifdef YR_RUNTIME_HAS_PHASE3
        if (keep) { // stay there: a gameplay path from before the cutscene would walk back
            if (auto* c = e.try_get_mut<ecs::SkinnedCharacter>(); c != nullptr && !c->path.empty()) {
                c->path = {tr.position};
                c->waypoint = 0;
                c->loop = false;
            }
        }
        if (characters) {
            if (const auto it = characters->instances.find(e.id()); it != characters->instances.end()) it->second.facing_init = false;
        }
#endif
    }
    for (const auto& [name, base] : rt.base_lights) {
        const LightRef l = light_of(find_entity(world, name));
        if (l.intensity == nullptr || keeps(seq.lights, name)) continue;
        *l.intensity = base.intensity;
        *l.color = base.color;
    }
    rt.base_transforms.clear();
    rt.base_lights.clear();
#ifdef YR_RUNTIME_HAS_PHASE3
    for (const std::string& name : rt.lips) {
        (void)facial_each(name, false, [](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
            f.player.stop("sequence", 0.1f);
        });
    }
#endif
    rt.lips.clear();
    stop_sequence_voices();
}

EngineRuntime::Impl::SequencerSuspend::SequencerSuspend(Impl& impl) : self(impl) {
    if (!self.sequencer_rt || self.sequencer_rt->suspended++ > 0) return;
    if (self.sequencer_rt->installed) {
        // Voices keep playing: a patch takes a moment, not a pause.
        auto voices = std::move(self.sequencer_rt->voices);
        self.sequencer_rt->voices.clear();
        self.release_sequence_overrides(false);
        self.sequencer_rt->voices = std::move(voices);
    }
    self.release_sequence_camera();
}

EngineRuntime::Impl::SequencerSuspend::~SequencerSuspend() {
    if (!self.sequencer_rt || self.sequencer_rt->suspended == 0 || --self.sequencer_rt->suspended > 0) return;
    if (self.sequencer_rt->installed) self.apply_sequence_state();
    else if (self.sequencer_rt->blend_out_s > 0.0f) self.apply_sequence_blend_out();
}

void EngineRuntime::Impl::sequencer_scene_rebuilt() {
    if (!sequencer_rt || sequencer_rt->suspended > 0) return; // SequencerSuspend re-applies
    // Hot reload: the file's values are the new gameplay values.
    sequencer_rt->base_transforms.clear();
    sequencer_rt->base_lights.clear();
    sequencer_rt->camera.held = false;
    if (sequencer_rt->installed) apply_sequence_state();
}

void EngineRuntime::Impl::update_sequencer_frame() {
    if (!sequencer_rt) return;
    SequencerRuntime& rt = *sequencer_rt;
    if (rt.installed) apply_sequence_state(); // after the camera directors
    else if (rt.blend_out_s > 0.0f) apply_sequence_blend_out();
    // A cut or a time jump: TAA and exposure must not mix the previous picture into the new one.
    const sequencer::CameraState& cam = rt.state.camera;
    const u64 shot = rt.installed && cam.active ? (rt.play_id << 32u) + cam.shot.index + 1u : 0u;
    const bool blending = rt.installed ? cam.blend < 1.0f : rt.blend_out_s > 0.0f;
    constexpr f64 kJumpS = 0.25; // more than a slow frame of playback or a scrub step
    const f64 t = rt.installed ? rt.player.time() : rt.frame_t;
    if ((shot != rt.frame_shot && !blending) || (shot != 0u && shot >> 32u == rt.frame_shot >> 32u && std::abs(t - rt.frame_t) > kJumpS)) {
        postfx_pipeline.reset_history();
        has_prev_view_proj = false;
    }
    rt.frame_shot = shot;
    rt.frame_t = t;
#ifdef YR_RUNTIME_HAS_PHASE3
    // Face shapes of coming speakers (one-time CPU cost) before their first line.
    if (rt.face_warm.empty() || !characters) return;
    for (auto& [id, inst] : characters->instances) {
        const auto warm = rt.face_warm.find(facial_label(world.raw(), id));
        const auto asset = characters->assets.find(inst.key);
        if (warm == rt.face_warm.end() || asset == characters->assets.end()) continue;
        characters->build_face(asset->second);
        rt.face_warm.erase(warm);
        break; // one per frame
    }
#endif
}

bool EngineRuntime::Impl::sequence_character(flecs::entity e, SequenceCharacter& out) const {
    if (!sequence_installed() || sequencer_rt->suspended > 0) return false;
    const std::string name = e.name().c_str();
    const sequencer::SequenceState& s = sequencer_rt->state;
    const auto t = std::ranges::find(s.transforms, name, &sequencer::TransformState::entity);
    const auto a = std::ranges::find(s.animation, name, &sequencer::AnimationState::entity);
    out.moved = t != s.transforms.end();
    out.animation = a != s.animation.end() ? &*a : nullptr;
    return out.moved || out.animation != nullptr;
}

std::optional<std::vector<std::string>> EngineRuntime::Impl::character_clip_names(const std::string& entity) {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (const flecs::entity e = find_entity(world, entity); e.is_valid() && characters) {
        const auto inst = characters->instances.find(e.id());
        if (inst != characters->instances.end() && inst->second.anim) {
            std::vector<std::string> out;
            for (const auto& c : inst->second.anim->asset().rig.clips) out.push_back(c.name);
            return out;
        }
    }
#endif
    (void)entity;
    return std::nullopt; // not a character, or no frame rendered yet
}

void EngineRuntime::Impl::teleport_entity(flecs::entity e, const ecs::Transform& tr) {
    ensure_sequencer();
    sequencer_rt->teleported.insert(trigger_key(e));
    e.set<ecs::Transform>(tr);
#ifdef YR_RUNTIME_HAS_PHASE3
    if (auto* c = e.try_get_mut<ecs::SkinnedCharacter>(); c != nullptr && !c->path.empty()) {
        c->path = {tr.position};
        c->waypoint = 0;
        c->loop = false;
    }
    if (characters) {
        if (const auto it = characters->instances.find(e.id()); it != characters->instances.end()) it->second.facing_init = false;
    }
#endif
}

// ---- audio -----------------------------------------------------------------------------------------

void EngineRuntime::Impl::stop_sequence_voices() {
    if (!sequencer_rt) return;
#ifdef YR_RUNTIME_HAS_PHASE3
    if (audio_initialized) {
        for (const auto& [key, v] : sequencer_rt->voices) audio_engine.stop(v.handle);
    }
#endif
    sequencer_rt->voices.clear();
}

void EngineRuntime::Impl::sync_sequence_audio() {
#ifdef YR_RUNTIME_HAS_PHASE3
    SequencerRuntime& rt = *sequencer_rt;
    if (!audio_initialized) return;
    constexpr f32 kMaxDriftS = 0.15f;
    for (auto it = rt.voices.begin(); it != rt.voices.end();) {
        const bool wanted = std::ranges::any_of(rt.state.audio, [&](const sequencer::AudioState& a) {
            return a.key == it->first && a.clip == it->second.clip;
        });
        if (!wanted) audio_engine.stop(it->second.handle);
        it = wanted ? std::next(it) : rt.voices.erase(it);
    }
    for (const sequencer::AudioState& a : rt.state.audio) {
        const flecs::entity e = find_entity(world, a.entity);
        const Vec3 at = e.is_valid() ? Vec3(ecs::world_matrix(e)[3]) + Vec3(0.0f, 1.5f, 0.0f) : Vec3(0.0f);
        auto it = rt.voices.find(a.key);
        if (it != rt.voices.end() && !a.loop) {
            // The sound card and the simulation clock drift apart (slow frames): start again in sync.
            const auto pos = audio_engine.voice_time(it->second.handle);
            if (pos && std::abs(*pos - a.time_s) > kMaxDriftS) {
                audio_engine.stop(it->second.handle);
                rt.voices.erase(it);
                it = rt.voices.end();
            }
        }
        if (it == rt.voices.end()) {
            SequencerRuntime::Voice v{.handle = {}, .clip = a.clip, .volume = a.volume};
            auto r = audio_engine.play_clip(a.clip, {.position = at, .volume = a.volume, .looping = a.loop,
                                                     .spatial = e.is_valid(), .min_distance = 3.0f, .start_s = a.time_s,
                                                     .bus = e.is_valid() ? audio::Bus::Voice : a.loop ? audio::Bus::Bgm : audio::Bus::Sfx});
            if (r) v.handle = *r;
            else log_warn("Sequence audio '" + a.clip + "': " + describe(r.error())); // once: the entry stays
            rt.voices.emplace(a.key, std::move(v));
            continue;
        }
        if (e.is_valid()) (void)audio_engine.set_voice_position(it->second.handle, at);
        if (it->second.volume != a.volume) {
            it->second.volume = a.volume;
            (void)audio_engine.set_voice_volume(it->second.handle, a.volume);
        }
    }
#endif
}

} // namespace yr::runtime
