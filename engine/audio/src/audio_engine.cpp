#include "yunreal/audio/audio_engine.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace yr::audio {

namespace {

constexpr u64 kNoEnd = (std::numeric_limits<u64>::max)();
constexpr f32 kMaxToneSeconds = 300.0f; // 비루핑 톤 최대 길이
constexpr u32 kMaxRenderSeconds = 60;   // render_pcm 최대 길이(초)

bool finite_v(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool valid_voice_desc(const VoiceDesc& d) {
    return finite_v(d.position) && std::isfinite(d.volume) && d.volume >= 0.0f && std::isfinite(d.pitch) &&
           d.pitch > 0.0f && std::isfinite(d.min_distance) && d.min_distance > 0.0f &&
           std::isfinite(d.max_distance) && d.max_distance >= 0.0f;
}

struct Voice {
    ma_sound sound{};
    ma_waveform wave{};
    bool is_tone = false;
    bool alive = false;
    u32 generation = 1;
    u64 end_frame = kNoEnd; // engine time at which a finite tone is finished
};

ma_attenuation_model to_ma(Attenuation a) {
    switch (a) {
    case Attenuation::None: return ma_attenuation_model_none;
    case Attenuation::Linear: return ma_attenuation_model_linear;
    case Attenuation::Exponential: return ma_attenuation_model_exponential;
    case Attenuation::Inverse: break;
    }
    return ma_attenuation_model_inverse;
}

} // namespace

struct AudioEngine::Impl {
    AudioEngineDesc desc;
    ma_engine engine{};
    bool initialized = false;
    f32 master_volume = 1.0f;
    std::vector<std::unique_ptr<Voice>> voices; // stable addresses for ma_sound
    std::vector<u32> free_slots;
    std::unordered_map<u64, VoiceHandle> ecs_voices; // entity id -> voice
    ClipResolver clip_resolver;
    std::unordered_set<u64> pending_starts; // set_ecs_voice_playing(true) waiting for next sync

    ~Impl() { shutdown(); }

    void shutdown() {
        if (!initialized) {
            return;
        }
        for (auto& v : voices) {
            release(*v);
        }
        voices.clear();
        free_slots.clear();
        ecs_voices.clear();
        pending_starts.clear();
        ma_engine_uninit(&engine);
        initialized = false;
    }

    static void release(Voice& v) {
        if (v.alive) {
            ma_sound_uninit(&v.sound);
            v.alive = false;
        }
    }

    Voice* find(VoiceHandle h) {
        if (h.index >= voices.size()) {
            return nullptr;
        }
        Voice& v = *voices[h.index];
        return (v.alive && v.generation == h.generation) ? &v : nullptr;
    }

    bool finished(Voice& v) {
        const u64 now = ma_engine_get_time_in_pcm_frames(&engine);
        return (v.end_frame != kNoEnd && now >= v.end_frame) || ma_sound_at_end(&v.sound);
    }

    /// Frees finished voices, then returns a free slot (or nullopt when max_voices is reached).
    std::optional<u32> acquire_slot() {
        for (u32 i = 0; i < voices.size(); ++i) {
            Voice& v = *voices[i];
            if (v.alive && finished(v)) {
                release(v);
                ++v.generation;
                free_slots.push_back(i);
            }
        }
        if (!free_slots.empty()) {
            const u32 i = free_slots.back();
            free_slots.pop_back();
            return i;
        }
        if (voices.size() >= desc.max_voices) {
            return std::nullopt;
        }
        voices.push_back(std::make_unique<Voice>());
        return static_cast<u32>(voices.size() - 1);
    }

    void configure(Voice& v, const VoiceDesc& d) {
        ma_sound_set_spatialization_enabled(&v.sound, d.spatial ? MA_TRUE : MA_FALSE);
        ma_sound_set_attenuation_model(&v.sound, to_ma(d.attenuation));
        ma_sound_set_min_distance(&v.sound, d.min_distance);
        ma_sound_set_max_distance(&v.sound, d.max_distance);
        ma_sound_set_volume(&v.sound, d.volume);
        ma_sound_set_pitch(&v.sound, d.pitch);
        ma_sound_set_looping(&v.sound, d.looping ? MA_TRUE : MA_FALSE);
        ma_sound_set_position(&v.sound, d.position.x, d.position.y, d.position.z);
    }
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() = default;
AudioEngine::AudioEngine(AudioEngine&&) noexcept = default;
AudioEngine& AudioEngine::operator=(AudioEngine&&) noexcept = default;

Result<void> AudioEngine::initialize(const AudioEngineDesc& desc) {
    if (desc.sample_rate == 0 || desc.channels == 0 || desc.max_voices == 0) {
        return make_error(ErrorCode::InvalidArgument, "Invalid AudioEngineDesc.");
    }
    Impl& m = *impl_;
    m.shutdown();
    ma_engine_config cfg = ma_engine_config_init();
    cfg.channels = desc.channels;
    cfg.sampleRate = desc.sample_rate;
    cfg.noDevice = desc.backend == AudioBackend::Null ? MA_TRUE : MA_FALSE;
    const ma_result r = ma_engine_init(&cfg, &m.engine);
    if (r != MA_SUCCESS) {
        return make_error(desc.backend == AudioBackend::Null ? ErrorCode::Unknown
                                                             : ErrorCode::UnsupportedFeature,
                          "ma_engine_init failed.", ma_result_description(r));
    }
    m.desc = desc;
    m.initialized = true;
    ma_engine_set_volume(&m.engine, m.master_volume);
    return {};
}

void AudioEngine::set_master_volume(f32 volume) {
    if (!std::isfinite(volume)) {
        return;
    }
    Impl& m = *impl_;
    m.master_volume = std::clamp(volume, 0.0f, 1.0f);
    if (m.initialized) {
        ma_engine_set_volume(&m.engine, m.master_volume);
    }
}

f32 AudioEngine::master_volume() const noexcept {
    return impl_->master_volume;
}

void AudioEngine::shutdown() {
    if (impl_) {
        impl_->shutdown();
    }
}

void AudioEngine::set_listener(const ListenerState& l) {
    Impl& m = *impl_;
    if (!m.initialized || !finite_v(l.position) || !finite_v(l.forward) || !finite_v(l.up) ||
        !finite_v(l.velocity)) {
        return; // 비유한 값은 무시
    }
    ma_engine_listener_set_position(&m.engine, 0, l.position.x, l.position.y, l.position.z);
    ma_engine_listener_set_direction(&m.engine, 0, l.forward.x, l.forward.y, l.forward.z);
    ma_engine_listener_set_world_up(&m.engine, 0, l.up.x, l.up.y, l.up.z);
    ma_engine_listener_set_velocity(&m.engine, 0, l.velocity.x, l.velocity.y, l.velocity.z);
}

Result<VoiceHandle> AudioEngine::play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& desc) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    if (!std::isfinite(frequency_hz) || frequency_hz <= 0.0f ||
        frequency_hz > 0.5f * static_cast<f32>(m.desc.sample_rate) || !std::isfinite(duration_sec) ||
        duration_sec <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "Tone needs finite 0 < frequency <= Nyquist and finite duration > 0.");
    }
    if (!desc.looping && duration_sec > kMaxToneSeconds) {
        return make_error(ErrorCode::InvalidArgument, "Non-looping tone duration exceeds 300 seconds.");
    }
    if (!valid_voice_desc(desc)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    const auto slot = m.acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *m.voices[*slot];
    const ma_waveform_config wcfg = ma_waveform_config_init(ma_format_f32, 1, m.desc.sample_rate,
                                                            ma_waveform_type_sine, 0.5, frequency_hz);
    if (ma_waveform_init(&wcfg, &v.wave) != MA_SUCCESS ||
        ma_sound_init_from_data_source(&m.engine, &v.wave, 0, nullptr, &v.sound) != MA_SUCCESS) {
        m.free_slots.push_back(*slot);
        return make_error(ErrorCode::Unknown, "Failed to create tone voice.");
    }
    v.alive = true;
    v.is_tone = true;
    m.configure(v, desc);
    const u64 now = ma_engine_get_time_in_pcm_frames(&m.engine);
    if (desc.looping) {
        // 루핑 톤: 사인파 데이터 소스는 끝이 없으므로 stop time 없이 stop()될 때까지 재생한다.
        v.end_frame = kNoEnd;
    } else {
        v.end_frame = now + static_cast<u64>(static_cast<f64>(duration_sec) * m.desc.sample_rate);
        ma_sound_set_stop_time_in_pcm_frames(&v.sound, v.end_frame);
    }
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

Result<VoiceHandle> AudioEngine::play_wav(const std::filesystem::path& wav_path, const VoiceDesc& desc) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(wav_path, ec)) {
        return make_error(ErrorCode::NotFound, "Audio file not found.", wav_path.string());
    }
    if (!valid_voice_desc(desc)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    const auto slot = m.acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *m.voices[*slot];
    // Decode synchronously (no ASYNC flag) so the voice is ready for the next render.
#ifdef _WIN32
    const ma_result r = ma_sound_init_from_file_w(&m.engine, wav_path.c_str(), MA_SOUND_FLAG_DECODE,
                                                  nullptr, nullptr, &v.sound);
#else
    const ma_result r = ma_sound_init_from_file(&m.engine, wav_path.c_str(), MA_SOUND_FLAG_DECODE,
                                                nullptr, nullptr, &v.sound);
#endif
    if (r != MA_SUCCESS) {
        m.free_slots.push_back(*slot);
        return make_error(ErrorCode::IoError, "Failed to decode audio file.", ma_result_description(r));
    }
    v.alive = true;
    v.is_tone = false;
    v.end_frame = kNoEnd;
    m.configure(v, desc);
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

Result<void> AudioEngine::set_voice_position(VoiceHandle voice, const Vec3& p) {
    Voice* v = impl_->find(voice);
    if (v == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid voice handle.");
    }
    if (!finite_v(p)) {
        return make_error(ErrorCode::InvalidArgument, "Voice position must be finite.");
    }
    ma_sound_set_position(&v->sound, p.x, p.y, p.z);
    return {};
}

void AudioEngine::stop(VoiceHandle voice) {
    Impl& m = *impl_;
    Voice* v = m.find(voice);
    if (v == nullptr) {
        return;
    }
    Impl::release(*v);
    ++v->generation;
    m.free_slots.push_back(voice.index);
}

Result<PcmSnapshot> AudioEngine::render_pcm(u32 frame_count) {
    Impl& m = *impl_;
    if (!m.initialized || m.desc.backend != AudioBackend::Null) {
        return make_error(ErrorCode::UnsupportedFeature, "render_pcm requires an initialized Null backend.");
    }
    if (frame_count == 0 || frame_count > static_cast<u64>(m.desc.sample_rate) * kMaxRenderSeconds) {
        return make_error(ErrorCode::InvalidArgument, "render_pcm frame_count must be in [1, sample_rate*60].");
    }
    PcmSnapshot out;
    out.sample_rate = m.desc.sample_rate;
    out.channels = m.desc.channels;
    try {
        out.samples.assign(static_cast<usize>(frame_count) * m.desc.channels, 0.0f);
    } catch (const std::bad_alloc&) {
        return make_error(ErrorCode::OutOfMemory, "render_pcm buffer allocation failed.");
    }
    ma_uint64 read = 0;
    const ma_result r = ma_engine_read_pcm_frames(&m.engine, out.samples.data(), frame_count, &read);
    if (r != MA_SUCCESS && r != MA_AT_END) {
        return make_error(ErrorCode::Unknown, "ma_engine_read_pcm_frames failed.", ma_result_description(r));
    }
    return out;
}

Result<void> AudioEngine::sync_from_ecs(ecs::World& world) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    flecs::world& w = world.raw();
    w.each([&](const ecs::AudioListener& l, const ecs::Transform& t) {
        if (!l.active) {
            return;
        }
        const Quat q(glm::radians(Vec3(t.rotation_euler_deg[0], t.rotation_euler_deg[1], t.rotation_euler_deg[2])));
        ListenerState s;
        s.position = Vec3(t.position[0], t.position[1], t.position[2]);
        s.forward = q * Vec3(0, 0, -1);
        s.up = q * Vec3(0, 1, 0);
        set_listener(s);
        ma_engine_set_volume(&m.engine, l.master_volume);
    });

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
        d.min_distance = src.min_distance;
        d.max_distance = src.max_distance;
        Result<VoiceHandle> voice = play_clip(src.clip, d);
        if (!voice) {
            if (!failure) failure = voice.error();
            if (voice.error().code != ErrorCode::OutOfMemory) {
                m.ecs_voices[e.id()] = VoiceHandle{}; // 영구 오류만 재시도 방지 (OutOfMemory는 다음 sync에서 재시도)
            }
            return;
        }
        m.ecs_voices[e.id()] = *voice;
    });
    if (failure) {
        return std::unexpected<Error>(*failure);
    }
    return {};
}

void AudioEngine::set_clip_resolver(ClipResolver resolver) {
    impl_->clip_resolver = std::move(resolver);
}

Result<VoiceHandle> AudioEngine::play_clip(std::string_view clip, const VoiceDesc& desc) {
    if (clip.starts_with("tone:")) {
        const std::string hz(clip.substr(5));
        return play_tone(std::strtof(hz.c_str(), nullptr), 1.0f, desc);
    }
    std::filesystem::path path;
    if (impl_->clip_resolver) {
        path = impl_->clip_resolver(clip);
    }
    if (path.empty()) { // unresolved: keep the legacy cwd-relative behaviour
        path = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(clip.data()), clip.size()));
    }
    return play_wav(path, desc);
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

} // namespace yr::audio
