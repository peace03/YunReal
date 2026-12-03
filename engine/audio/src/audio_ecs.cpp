#include "audio_internal.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace yr::audio {

Result<void> AudioEngine::sync_from_ecs(ecs::World& world) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    flecs::world& w = world.raw();
    bool listener_found = false; // first active listener wins (same rule as runtime_audio.cpp)
    w.each([&](const ecs::AudioListener& l, const ecs::Transform& t) {
        if (!l.active || listener_found) {
            return;
        }
        listener_found = true;
        const Quat q(glm::radians(Vec3(t.rotation_euler_deg[0], t.rotation_euler_deg[1], t.rotation_euler_deg[2])));
        ListenerState s;
        s.position = Vec3(t.position[0], t.position[1], t.position[2]);
        s.forward = q * Vec3(0, 0, -1);
        s.up = q * Vec3(0, 1, 0);
        s.velocity = m.listener.velocity; // update() owns the velocity
        set_listener(s);
        // F2: 설정값(master_volume)을 덮어쓰지 않고 곱한다.
        m.listener_volume = std::isfinite(l.master_volume) ? (std::max)(l.master_volume, 0.0f) : 1.0f;
    });
    if (!listener_found) {
        m.listener_volume = 1.0f; // listener removed/deactivated: settings volume alone
    }
    m.apply_engine_volume();

    // Drop voices of destroyed entities.
    std::erase_if(m.ecs_voices, [&](const auto& kv) {
        const flecs::entity e(w, kv.first);
        if (e.is_alive() && e.has<ecs::AudioSource>()) {
            return false;
        }
        stop(kv.second);
        return true;
    });

    std::optional<Error> failure;
    w.each([&](flecs::entity e, const ecs::AudioSource& src, const ecs::Transform& t) {
        const Vec3 pos(t.position[0], t.position[1], t.position[2]);
        if (auto it = m.ecs_voices.find(e.id()); it != m.ecs_voices.end()) {
            if (m.find(it->second) != nullptr) {
                (void)set_voice_position(it->second, pos);
            }
            return;
        }
        const bool requested = m.pending_starts.erase(e.id()) > 0;
        if ((!src.play_on_start && !requested) || src.clip.empty()) {
            return;
        }
        VoiceDesc d;
        d.position = pos;
        d.volume = src.volume;
        d.pitch = src.pitch;
        d.looping = src.looping;
        d.spatial = src.spatial;
        d.attenuation = parse_attenuation(src.attenuation);
        d.min_distance = src.min_distance;
        d.max_distance = src.max_distance;
        d.rolloff = src.rolloff;
        d.doppler_factor = src.doppler_factor;
        d.occlusion_enabled = src.occlusion_enabled;
        d.occlusion_lpf_min_hz = src.occlusion_lpf_min_hz;
        d.occlusion_gain_db = src.occlusion_gain_db;
        Result<VoiceHandle> voice = play_clip(src.clip, d);
        if (!voice) {
            if (!failure) failure = voice.error();
            if (voice.error().code != ErrorCode::OutOfMemory) {
                m.ecs_voices[e.id()] = VoiceHandle{}; // 영구 오류만 재시도 방지 (OutOfMemory는 다음 sync에서 재시도)
            }
            return;
        }
        m.find(*voice)->entity_id = e.id();
        m.ecs_voices[e.id()] = *voice;
    });
    if (failure) {
        return std::unexpected<Error>(*failure);
    }
    return {};
}

Result<void> AudioEngine::update(ecs::World& world, f32 dt) {
    Impl& m = *impl_;
    Result<void> synced = sync_from_ecs(world);
    if (!m.initialized) {
        return synced;
    }
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 1.0f) : 0.0f;
    m.update_motion(dt);
    m.update_occlusion(dt);
    m.update_reverb(world, dt);
    Result<void> ambience = m.update_ambience(world, dt);
    return synced ? ambience : synced;
}

void AudioEngine::set_ecs_voice_playing(u64 entity_id, bool playing) {
    Impl& m = *impl_;
    const auto it = m.ecs_voices.find(entity_id);
    if (!playing) {
        m.pending_starts.erase(entity_id);
        if (it != m.ecs_voices.end()) {
            stop(it->second);
        }
        m.ecs_voices[entity_id] = VoiceHandle{}; // parked: sync_from_ecs will not restart it
        return;
    }
    if (it != m.ecs_voices.end()) {
        if (Voice* v = m.find(it->second); v != nullptr && !m.finished(*v)) {
            return; // already playing
        }
        stop(it->second);
        m.ecs_voices.erase(it);
    }
    m.pending_starts.insert(entity_id); // started (even if !play_on_start) by the next sync
}

void AudioEngine::set_occlusion_query(OcclusionQuery query) {
    impl_->occlusion_query = std::move(query);
}

void AudioEngine::set_ambience_parameter(std::string_view name, f32 value) {
    if (std::isfinite(value) && !name.empty()) {
        impl_->parameters[std::string(name)] = value;
    }
}

AudioStats AudioEngine::stats() const {
    const Impl& m = *impl_;
    AudioStats s = m.stats;
    s.active_voices = 0;
    for (const auto& v : m.voices) {
        s.active_voices += v->alive ? 1u : 0u;
    }
    return s;
}

} // namespace yr::audio
