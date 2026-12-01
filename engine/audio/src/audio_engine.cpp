#include "yunreal/audio/audio_engine.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <cstdlib>
#include <limits>
#include <optional>
#include <unordered_map>

namespace yr::audio {

namespace {

constexpr u64 kNoEnd = (std::numeric_limits<u64>::max)();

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
    std::vector<std::unique_ptr<Voice>> voices; // stable addresses for ma_sound
    std::vector<u32> free_slots;
    std::unordered_map<u64, VoiceHandle> ecs_voices; // entity id -> voice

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

    /// Frees finished voices, then returns a free slot (or nullopt when max_voices is reached).
    std::optional<u32> acquire_slot() {
        const u64 now = ma_engine_get_time_in_pcm_frames(&engine);
        for (u32 i = 0; i < voices.size(); ++i) {
            Voice& v = *voices[i];
            if (v.alive && ((v.end_frame != kNoEnd && now >= v.end_frame) || ma_sound_at_end(&v.sound))) {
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
    return {};
}

void AudioEngine::shutdown() {
    if (impl_) {
        impl_->shutdown();
    }
}

void AudioEngine::set_listener(const ListenerState& l) {
    Impl& m = *impl_;
    if (!m.initialized) {
        return;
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
    if (!(frequency_hz > 0.0f) || !(duration_sec > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Tone needs frequency > 0 and duration > 0.");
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
    v.end_frame = now + static_cast<u64>(static_cast<f64>(duration_sec) * m.desc.sample_rate);
    ma_sound_set_stop_time_in_pcm_frames(&v.sound, v.end_frame);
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
    PcmSnapshot out;
    out.sample_rate = m.desc.sample_rate;
    out.channels = m.desc.channels;
    out.samples.assign(static_cast<usize>(frame_count) * m.desc.channels, 0.0f);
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
        if (flecs::entity(w, kv.first).is_alive()) {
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
        if (!src.play_on_start || src.clip.empty()) {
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
        // "tone:<hz>" plays a generated sine; anything else is a WAV path.
        Result<VoiceHandle> voice = src.clip.starts_with("tone:")
            ? play_tone(std::strtof(src.clip.c_str() + 5, nullptr), src.looping ? 3600.0f : 1.0f, d)
            : play_wav(src.clip, d);
        if (!voice) {
            if (!failure) failure = voice.error();
            m.ecs_voices[e.id()] = VoiceHandle{}; // do not retry every sync
            return;
        }
        m.ecs_voices[e.id()] = *voice;
    });
    if (failure) {
        return std::unexpected<Error>(*failure);
    }
    return {};
}

} // namespace yr::audio
