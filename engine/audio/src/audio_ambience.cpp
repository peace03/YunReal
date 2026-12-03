#include "audio_internal.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace yr::audio {

namespace {

constexpr int kMaxOneShotsPerUpdate = 4; // catch-up bound after a long frame

f32 edge(f32 x) {
    return std::sin(std::clamp(x, 0.0f, 1.0f) * 0.5f * std::numbers::pi_v<f32>);
}

bool in_range(f32 p, f32 lo, f32 hi) {
    return p >= lo && p <= hi;
}

} // namespace

f32 ambient_gain(f32 p, f32 range_min, f32 range_max, f32 fade_width) {
    if (!(fade_width > 0.0f)) {
        return in_range(p, range_min, range_max) ? 1.0f : 0.0f;
    }
    // sin ramp up across range_min, down across range_max: an adjacent layer's ramp is the
    // matching cos, so the summed power stays 1 through the crossfade.
    return edge((p - range_min) / fade_width + 0.5f) * edge((range_max - p) / fade_width + 0.5f);
}

f32 AudioEngine::Impl::parameter_value(const std::string& name) const {
    if (name == "altitude") {
        return listener.position.y;
    }
    const auto it = parameters.find(name);
    return it != parameters.end() ? it->second : 0.0f;
}

void AudioEngine::Impl::reset_ambience() {
    for (auto& [id, st] : layers) {
        stop(st.voice);
    }
    layers.clear();
    for (const VoiceHandle h : oneshot_voices) {
        stop(h);
    }
    oneshot_voices.clear();
    oneshots.clear();
    ambience_time = 0.0;
}

Result<void> AudioEngine::Impl::update_ambience(ecs::World& world, f32 dt) {
    flecs::world& w = world.raw();
    std::optional<Error> failure;

    // --- Looping beds -------------------------------------------------------------------
    std::erase_if(layers, [&](auto& kv) {
        const flecs::entity e(w, kv.first);
        if (e.is_alive() && e.has<ecs::AmbientLayer>()) return false;
        stop(kv.second.voice);
        return true;
    });
    w.each([&](flecs::entity e, const ecs::AmbientLayer& layer) {
        LayerState& st = layers[e.id()];
        const f32 target = layer.parameter.empty()
                               ? 1.0f
                               : ambient_gain(parameter_value(layer.parameter), layer.range_min,
                                              layer.range_max, layer.fade_width);
        Voice* v = find(st.voice);
        if (v == nullptr) {
            if (st.failed || layer.clip.empty()) return;
            // Starts at the target gain; volume 0 keeps running so the loop phase is preserved.
            VoiceDesc d{.volume = 0.0f, .looping = true, .spatial = false};
            Result<VoiceHandle> r = layer.clip.starts_with("tone:")
                                        ? play_tone(std::strtof(layer.clip.c_str() + 5, nullptr), 1.0f, d)
                                        : play_file(resolve(layer.clip), d, MA_SOUND_FLAG_STREAM);
            if (!r) {
                if (r.error().code == ErrorCode::OutOfMemory) {
                    ++stats.oneshots_skipped; // max_voices: not an error, retry next update
                    return;
                }
                if (!failure) failure = r.error();
                st.failed = true;
                return;
            }
            st.voice = *r;
            st.gain = target;
            v = find(st.voice);
        } else if (std::isfinite(layer.fade_seconds) && layer.fade_seconds > 0.0f) {
            const f32 step = dt / layer.fade_seconds;
            st.gain += std::clamp(target - st.gain, -step, step);
        } else {
            st.gain = target;
        }
        if (!std::isfinite(st.gain)) st.gain = 0.0f; // NaN parameter/range: silence, never NaN volume
        const f32 volume = std::isfinite(layer.volume) ? (std::max)(layer.volume, 0.0f) : 0.0f;
        ma_sound_set_volume(&v->sound, volume * std::clamp(st.gain, 0.0f, 1.0f));
    });

    // --- Random one-shots ---------------------------------------------------------------
    ambience_time += dt;
    std::erase_if(oneshots, [&](const auto& kv) {
        const flecs::entity e(w, kv.first);
        return !(e.is_alive() && e.has<ecs::AmbientOneShot>());
    });
    std::erase_if(oneshot_voices, [&](VoiceHandle h) {
        Voice* v = find(h);
        return v == nullptr || finished(*v);
    });
    w.each([&](flecs::entity e, const ecs::AmbientOneShot& shot) {
        const f32 lo = std::isfinite(shot.interval_min_s) ? (std::max)(shot.interval_min_s, 0.05f) : 0.05f;
        const f32 hi = std::isfinite(shot.interval_max_s) ? (std::max)(shot.interval_max_s, lo) : lo;
        auto [it, inserted] = oneshots.try_emplace(e.id());
        OneShotState& st = it->second;
        if (inserted) {
            const std::string_view name{e.name()};
            const u64 key = name.empty() ? e.id() : std::hash<std::string_view>{}(name);
            st.rng.seed(desc.seed * 0x9E3779B97F4A7C15ull ^ key);
            st.next_time = ambience_time + st.rng.range_f32(lo, hi);
        }
        for (int n = 0; n < kMaxOneShotsPerUpdate && ambience_time >= st.next_time; ++n) {
            st.next_time += st.rng.range_f32(lo, hi);
            // Every random draw happens even when the shot is skipped: the schedule stays seeded.
            const u64 pick = st.rng.next_u64();
            const f32 angle = st.rng.range_f32(0.0f, 2.0f * std::numbers::pi_v<f32>);
            const f32 radius = st.rng.range_f32(shot.radius_min_m, (std::max)(shot.radius_min_m, shot.radius_max_m));
            const f32 jitter = std::clamp(shot.pitch_jitter, 0.0f, 0.9f);
            const f32 pitch = 1.0f + st.rng.range_f32(-jitter, jitter);
            if (shot.clips.empty() ||
                (!shot.parameter.empty() &&
                 !in_range(parameter_value(shot.parameter), shot.range_min, shot.range_max))) {
                continue;
            }
            if (oneshot_voices.size() >= desc.max_ambient_oneshots) {
                ++stats.oneshots_skipped; // reserved budget exhausted: skip quietly
                continue;
            }
            const std::string& clip = shot.clips[pick % shot.clips.size()];
            VoiceDesc d{.position = listener.position + Vec3(std::cos(angle), 0.0f, std::sin(angle)) * radius,
                        .volume = (std::max)(shot.volume, 0.0f),
                        .pitch = pitch};
            Result<VoiceHandle> r = make_error(ErrorCode::NotFound, "Ambient one-shot clip failed to load.", clip);
            if (clip.starts_with("tone:")) {
                r = play_tone(std::strtof(clip.c_str() + 5, nullptr), 0.25f, d);
            } else {
                auto [pit, fresh] = prototypes.try_emplace(clip);
                if (fresh) { // decode once; later shots copy the decoded prototype
                    auto proto = std::make_unique<ma_sound>();
                    const std::filesystem::path path = resolve(clip);
#ifdef _WIN32
                    const ma_result pr = ma_sound_init_from_file_w(&engine, path.c_str(),
                        MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT, nullptr, nullptr, proto.get());
#else
                    const ma_result pr = ma_sound_init_from_file(&engine, path.c_str(),
                        MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT, nullptr, nullptr, proto.get());
#endif
                    if (pr == MA_SUCCESS) {
                        pit->second = std::move(proto);
                    } else if (!failure) {
                        failure = r.error(); // reported once; later shots of this clip skip quietly
                    }
                }
                if (pit->second) {
                    r = play_file({}, d, 0, pit->second.get());
                }
            }
            if (r) {
                oneshot_voices.push_back(*r);
                ++stats.oneshots_played;
            } else {
                ++stats.oneshots_skipped; // max_voices or bad clip: never an error mid-game
            }
        }
        // After a long frame drop the backlog instead of bursting it over the next updates.
        st.next_time = (std::max)(st.next_time, ambience_time);
    });
    if (failure) {
        return std::unexpected<Error>(*failure);
    }
    return {};
}

} // namespace yr::audio
