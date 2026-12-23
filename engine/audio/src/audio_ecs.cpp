// Apply half of the pipeline (item 175): FrameInput -> listener, ECS voices (with lazy
// registration when async), commands from the public API, then the per-frame environment.
// Runs inline (synchronous) or on the audio thread (audio_async.cpp), never on both.
#include "audio_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

namespace yr::audio {

namespace {

constexpr f32 kAudibleMargin = 1.1f; // lazy release hysteresis beyond max_distance

bool audible(const VoiceDesc& d, const Vec3& listener, const Vec3& pos, f32 margin) {
    if (!d.spatial || d.attenuation == Attenuation::None || !(d.max_distance > 0.0f)) return true;
    return glm::length(pos - listener) <= d.max_distance * margin;
}

f32 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace

VoiceHandle AudioEngine::Impl::resolve_handle(VoiceHandle h) const {
    if ((h.index & kLazyBit) == 0 || h.index == VoiceHandle::invalid_index) return h;
    const auto it = lazy_map.find(h.index & ~kLazyBit);
    return it != lazy_map.end() ? it->second : VoiceHandle{};
}

void AudioEngine::Impl::apply_commands(FrameInput& in) {
    for (Command& c : in.commands) {
        switch (c.kind) {
        case Command::Kind::PlayClip:
        case Command::Kind::PlayTone:
        case Command::Kind::PlayWav: {
            Result<VoiceHandle> r = c.kind == Command::Kind::PlayTone ? play_tone(c.a, c.b, c.desc)
                                    : c.kind == Command::Kind::PlayWav ? play_file(c.path, c.desc, MA_SOUND_FLAG_DECODE)
                                                                       : play_any(c.text, c.path, c.desc);
            if (r) {
                lazy_map[c.lazy] = *r;
            } else {
                ++stats.async_errors;
            }
            break;
        }
        case Command::Kind::Stop:
            stop(resolve_handle(VoiceHandle{c.lazy, static_cast<u32>(c.b)}));
            lazy_map.erase(c.lazy & ~kLazyBit);
            break;
        case Command::Kind::SetPosition:
            if (Voice* v = find(resolve_handle(VoiceHandle{c.lazy, static_cast<u32>(c.b)}))) {
                ma_sound_set_position(&v->sound, c.position.x, c.position.y, c.position.z);
                v->position = c.position;
            }
            break;
        case Command::Kind::SetVolume:
            if (Voice* v = find(resolve_handle(VoiceHandle{c.lazy, static_cast<u32>(c.b)}))) set_volume(*v, c.a);
            break;
        case Command::Kind::SetEcsPlaying: {
            const u64 id = c.entity;
            const auto it = ecs_voices.find(id);
            virtual_sources.erase(id);
            virtual_since.erase(id);
            if (!c.flag) {
                pending_starts.erase(id);
                if (it != ecs_voices.end()) stop(it->second);
                ecs_voices[id] = VoiceHandle{}; // parked: the source sync will not restart it
                break;
            }
            if (it != ecs_voices.end()) {
                if (Voice* v = find(it->second); v != nullptr && !finished(*v)) break; // already playing
                stop(it->second);
                ecs_voices.erase(it);
            }
            pending_starts.insert(id); // started (even if !play_on_start) by the next source sync
            break;
        }
        case Command::Kind::SetParameter:
            parameters[c.text] = c.a;
            break;
        }
    }
    if (lazy_map.size() > 4096) { // finished one-shots never get a Stop: prune dead entries
        std::erase_if(lazy_map, [&](const auto& kv) { return find(kv.second) == nullptr; });
    }
}

Result<void> AudioEngine::Impl::apply_sources(const FrameInput& in) {
    for (const u64 id : in.removed_sources) {
        if (const auto it = ecs_voices.find(id); it != ecs_voices.end()) {
            stop(it->second);
            ecs_voices.erase(it);
        }
        source_configs.erase(id);
        virtual_sources.erase(id);
        virtual_since.erase(id);
    }
    for (const SourceConfig& cfg : in.source_configs) source_configs[cfg.entity] = cfg;

    const bool lazy = in.options.async_pipeline;
    const u64 now = ma_engine_get_time_in_pcm_frames(&engine);
    std::optional<Error> failure;
    const auto start = [&](const SourceConfig& cfg, const SourceInput& s, u64 seek) -> bool {
        VoiceDesc d = cfg.desc;
        d.position = s.position;
        Result<VoiceHandle> voice = play_any(cfg.clip, cfg.path, d);
        if (!voice) {
            if (!failure) failure = voice.error();
            if (voice.error().code != ErrorCode::OutOfMemory) {
                ecs_voices[s.entity] = VoiceHandle{}; // 영구 오류만 재시도 방지 (OutOfMemory는 다음 sync에서 재시도)
            }
            return false;
        }
        Voice* v = find(*voice);
        v->entity_id = s.entity;
        v->steps_seen = s.steps;
        if (seek > 0 && v->proc == nullptr && !v->is_tone) {
            ma_uint64 len = 0;
            if (ma_sound_get_length_in_pcm_frames(&v->sound, &len) == MA_SUCCESS && len > 0) {
                ma_sound_seek_to_pcm_frame(&v->sound, seek % len); // resume the loop phase
            }
        }
        ecs_voices[s.entity] = *voice;
        return true;
    };

    for (const SourceInput& s : in.sources) {
        const auto cit = source_configs.find(s.entity);
        if (cit == source_configs.end()) continue;
        const SourceConfig& cfg = cit->second;
        if (auto it = ecs_voices.find(s.entity); it != ecs_voices.end()) {
            Voice* v = find(it->second);
            if (v == nullptr) continue; // parked or finished
            if (lazy && cfg.desc.looping && !audible(cfg.desc, listener.position, s.position, kAudibleMargin)) {
                // Lazy release: drop the voice, remember the loop phase.
                ma_uint64 cursor = 0;
                (void)ma_sound_get_cursor_in_pcm_frames(&v->sound, &cursor);
                virtual_since[s.entity] = now - (std::min<u64>)(cursor, now);
                stop(it->second);
                ecs_voices.erase(it);
                virtual_sources.insert(s.entity);
                ++stats.lazy_releases;
                continue;
            }
            v->position = s.position;
            const Vec3 p = v->path_diffracted ? v->apparent : s.position;
            ma_sound_set_position(&v->sound, p.x, p.y, p.z);
            if (v->proc) {
                for (u32 k = 0; k < kProceduralSlots; ++k) {
                    if (s.drive_mask & (1u << k)) v->proc->graph->set_drive(k, s.drive[k]);
                }
                for (u32 n = s.steps - v->steps_seen; n > 0 && n < 8; --n) v->proc->graph->trigger();
                v->steps_seen = s.steps;
            }
            if (s.occlusion >= 0.0f && v->has_lpf) {
                v->occlusion_target = s.occlusion;
                if (!v->occlusion_sampled) {
                    v->occlusion = s.occlusion;
                    v->occlusion_sampled = true;
                }
            }
            continue;
        }
        if (virtual_sources.contains(s.entity)) {
            if (audible(cfg.desc, listener.position, s.position, 1.0f)) {
                const auto vs = virtual_since.find(s.entity);
                const u64 seek = vs != virtual_since.end() ? now - vs->second : 0;
                if (start(cfg, s, seek)) {
                    virtual_sources.erase(s.entity);
                    virtual_since.erase(s.entity);
                    ++stats.lazy_registrations;
                }
            }
            continue;
        }
        const bool requested = pending_starts.erase(s.entity) > 0;
        if ((!cfg.play_on_start && !requested) || cfg.clip.empty()) continue;
        if (lazy && !audible(cfg.desc, listener.position, s.position, 1.0f)) {
            if (cfg.desc.looping) {
                virtual_sources.insert(s.entity); // registered on entering the audible range
                virtual_since[s.entity] = now;
            } else {
                ecs_voices[s.entity] = VoiceHandle{}; // inaudible one-shot: culled, never played
            }
            continue;
        }
        if (start(cfg, s, 0) && lazy) ++stats.lazy_registrations;
    }
    if (failure) return std::unexpected<Error>(*failure);
    return {};
}

Result<void> AudioEngine::Impl::apply(FrameInput& in) {
    const auto t0 = std::chrono::steady_clock::now();
    if (!initialized) return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    frame_options = in.options;
    if (in.listener_found) {
        const Vec3 vel = listener.velocity; // update_motion owns the velocity
        listener = in.listener;
        listener.velocity = in.full ? vel : in.listener.velocity;
        ma_engine_listener_set_position(&engine, 0, listener.position.x, listener.position.y, listener.position.z);
        ma_engine_listener_set_direction(&engine, 0, listener.forward.x, listener.forward.y, listener.forward.z);
        ma_engine_listener_set_world_up(&engine, 0, listener.up.x, listener.up.y, listener.up.z);
    }
    sync_bus_routing();
    listener_volume = in.listener_volume;
    apply_engine_volume();
    if (in.geometry_changed) {
        geometry.build(in.geometry_boxes,
                       in.geometry_meshes ? *in.geometry_meshes : std::vector<AcousticMesh>{});
        tracer.reset();
        room_valid = false;
        stats.acoustic_triangles = geometry.triangle_count();
        if (SteamAudio* s = live_steam.load(std::memory_order_acquire); s != nullptr && !in.options.steam_reverb.empty()) {
            s->set_geometry(in.geometry_boxes, in.geometry_meshes ? *in.geometry_meshes : std::vector<AcousticMesh>{});
        }
    }
    apply_commands(in);
    Result<void> synced = apply_sources(in);
    Result<void> ambience{};
    if (in.full) {
        const f32 dt = std::isfinite(in.dt) ? std::clamp(in.dt, 0.0f, 1.0f) : 0.0f;
        update_motion(dt);
        update_acoustics(dt);
        update_cue_paths(in);
        update_occlusion(dt, !in.options.async_pipeline);
        update_reverb(in, dt);
        ambience = update_ambience(in, dt);
    }
    update_spatial_output();
    ++stats.frames_applied;
    stats.apply_ms = ms_since(t0);
    stats.apply_ms_max = (std::max)(stats.apply_ms_max, stats.apply_ms);
    return synced ? ambience : synced;
}

namespace {

Result<void> run_update(AudioEngine::Impl& m, ecs::World& world, f32 dt, bool full) {
    const auto t0 = std::chrono::steady_clock::now();
    if (!m.initialized) return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 1.0f) : 0.0f;
    Result<void> result{};
    if (FrameInput* f = m.command_frame()) {
        m.gather(world, dt, full, *f);
        m.update_mixer(*f);
        const bool keep = f->options.async_pipeline;
        m.submit();
        if (!keep) m.stop_async(); // flushes, then later frames apply inline
    } else {
        if (!m.sync_frame) m.sync_frame = std::make_unique<FrameInput>();
        FrameInput& sf = *m.sync_frame;
        sf.clear_all();
        m.gather(world, dt, full, sf);
        m.update_mixer(sf);
        ++m.game.submitted;
        result = m.apply(sf);
        if (sf.options.async_pipeline) m.start_async();
    }
    const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m.game.main_ms = ms;
    m.game.main_ms_max = (std::max)(m.game.main_ms_max, ms);
    return result;
}

} // namespace

Result<void> AudioEngine::sync_from_ecs(ecs::World& world) {
    return run_update(*impl_, world, 0.0f, false);
}

Result<void> AudioEngine::update(ecs::World& world, f32 dt) {
    return run_update(*impl_, world, dt, true);
}

void AudioEngine::set_ecs_voice_playing(u64 entity_id, bool playing) {
    Impl& m = *impl_;
    if (m.set_cue_playing(entity_id, playing)) return;
    Command c;
    c.kind = Command::Kind::SetEcsPlaying;
    c.entity = entity_id;
    c.flag = playing;
    if (FrameInput* f = m.command_frame()) {
        f->commands.push_back(std::move(c));
        return;
    }
    FrameInput tmp;
    tmp.commands.push_back(std::move(c));
    m.apply_commands(tmp);
}

void AudioEngine::set_static_acoustic_meshes(std::vector<AcousticMesh> meshes) {
    impl_->game.static_meshes =
        meshes.empty() ? nullptr : std::make_shared<const std::vector<AcousticMesh>>(std::move(meshes));
    ++impl_->game.static_meshes_version;
}

void AudioEngine::set_surface_hardness_query(SurfaceHardnessQuery query) {
    impl_->surface_hardness_query = std::move(query);
}

void AudioEngine::set_occlusion_query(OcclusionQuery query) {
    impl_->occlusion_query = std::move(query);
}

void AudioEngine::set_ambience_parameter(std::string_view name, f32 value) {
    if (!std::isfinite(value) || name.empty()) return;
    Impl& m = *impl_;
    if (m.mixer) m.mixer->set_rtpc(name, value);
    if (FrameInput* f = m.command_frame()) {
        Command c;
        c.kind = Command::Kind::SetParameter;
        c.text = std::string(name);
        c.a = value;
        f->commands.push_back(std::move(c));
        return;
    }
    m.parameters[std::string(name)] = value;
}

} // namespace yr::audio
