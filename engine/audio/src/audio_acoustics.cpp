// Item 175: per-frame acoustics on the applying thread. Listener rays accumulate the room
// estimate (reverb / early taps in audio_graph.cpp); every spatial voice gets a listener -> source
// path ~10 times per second (round-robin, bounded per frame): occlusion through walls, or the
// shortest edge-diffraction detour, which also moves the voice to the apparent direction.
// update_spatial_output() points every HRTF node at its voice.
#include "audio_internal.hpp"
#include "audio_nodes.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio {

namespace {

constexpr f32 kPathPeriod = 0.1f;    // s between path updates per voice
constexpr u32 kPathsPerFrame = 16;   // bounded work per apply
constexpr f32 kPathSmoothing = 0.08f; // s

f32 smoothing(f32 dt, f32 tau) {
    return 1.0f - std::exp(-dt / tau);
}

f32 top_cutoff(u32 rate) {
    return (std::min)(20000.0f, 0.45f * static_cast<f32>(rate));
}

} // namespace

void AudioEngine::Impl::update_acoustics(f32 dt) {
    stats.occluded_voices = 0;
    stats.diffracted_voices = 0;
    const bool on = acoustics_on() && !geometry.empty();
    if (!on) {
        room_valid = false;
        // Turning acoustics off returns voices to their real position and full band.
        for (auto& vp : voices) {
            Voice& v = *vp;
            if (!v.alive || !v.acoustic_sampled) continue;
            v.acoustic_sampled = false;
            v.path_diffracted = v.path_occluded = false;
            v.path_gain = 1.0f;
            ma_sound_set_position(&v.sound, v.position.x, v.position.y, v.position.z);
            ma_sound_set_volume(&v.sound, v.base_volume);
            if (v.has_lpf && !v.occlusion_sampled) {
                const ma_lpf_config cfg = ma_lpf_config_init(ma_format_f32, v.hrtf ? 1u : desc.channels,
                                                             desc.sample_rate, top_cutoff(desc.sample_rate), 2);
                ma_lpf_node_reinit(&cfg, &v.lpf);
                v.lpf_cutoff = top_cutoff(desc.sample_rate);
            }
        }
        return;
    }
    if (dt > 0.0f || tracer.samples() == 0) {
        tracer.trace(geometry, listener.position, frame_options.acoustic_rays);
        room = tracer.room();
        room_valid = true;
    }

    const f32 hi = top_cutoff(desc.sample_rate);
    const f32 a = smoothing(dt, kPathSmoothing);
    u32 budget = kPathsPerFrame;
    const u32 n = static_cast<u32>(voices.size());
    for (u32 k = 0; k < n; ++k) {
        Voice& v = *voices[(acoustic_cursor + k) % n];
        if (!v.alive || !v.spatial) continue;
        v.acoustic_timer -= dt;
        if ((!v.acoustic_sampled || v.acoustic_timer <= 0.0f) && budget > 0) {
            --budget;
            const SoundPath path = find_sound_path(geometry, listener.position, v.position);
            v.path_gain_target = path.gain;
            v.path_log_hz_target = std::log(std::clamp(path.lowpass_hz, 20.0f, hi));
            v.apparent_target = path.apparent_position;
            v.path_occluded = path.occluded;
            v.path_diffracted = path.diffracted;
            v.acoustic_timer = kPathPeriod;
            if (!v.acoustic_sampled) { // first sample snaps (no fade-in at scene load)
                v.path_gain = v.path_gain_target;
                v.path_log_hz = v.path_log_hz_target;
                v.apparent = v.apparent_target;
                v.acoustic_sampled = true;
            }
        }
        if (!v.acoustic_sampled) continue;
        if (!v.path_diffracted) v.apparent_target = v.position; // follow a moving source directly
        v.path_gain += (v.path_gain_target - v.path_gain) * a;
        v.path_log_hz += (v.path_log_hz_target - v.path_log_hz) * a;
        v.apparent += (v.apparent_target - v.apparent) * a;
        stats.occluded_voices += v.path_occluded ? 1u : 0u;
        stats.diffracted_voices += v.path_diffracted ? 1u : 0u;
        ma_sound_set_position(&v.sound, v.apparent.x, v.apparent.y, v.apparent.z);
        ma_sound_set_volume(&v.sound, v.base_volume * std::clamp(v.path_gain, 0.0f, 1.0f));
        if (v.has_lpf) {
            const f32 target = std::exp(v.path_log_hz);
            if (v.lpf_cutoff <= 0.0f || std::abs(target / v.lpf_cutoff - 1.0f) >= 0.02f) {
                const ma_lpf_config cfg =
                    ma_lpf_config_init(ma_format_f32, v.hrtf ? 1u : desc.channels, desc.sample_rate, target, 2);
                ma_lpf_node_reinit(&cfg, &v.lpf); // coefficients only (see apply_cutoff)
                v.lpf_cutoff = target;
            }
        }
    }
    acoustic_cursor = n > 0 ? (acoustic_cursor + 1) % n : 0;
}

void AudioEngine::Impl::update_spatial_output() {
    Vec3 right = glm::cross(listener.forward, listener.up);
    right = glm::length(right) > 1e-6f ? glm::normalize(right) : Vec3(1.0f, 0.0f, 0.0f);
    const Vec3 fwd = glm::length(listener.forward) > 1e-6f ? glm::normalize(listener.forward) : Vec3(0, 0, -1);
    const Vec3 up = glm::cross(right, fwd);
    for (auto& vp : voices) {
        Voice& v = *vp;
        if (!v.alive || !v.hrtf) continue;
        const Vec3 p = v.acoustic_sampled ? v.apparent : v.position;
        const Vec3 rel = p - listener.position;
        hrtf_node_set_direction(v.hrtf.get(), Vec3(glm::dot(rel, right), glm::dot(rel, up), glm::dot(rel, fwd)));
    }
}

} // namespace yr::audio
