#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "audio_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <new>
#include <string>
#include <utility>

namespace yr::audio {

namespace {

constexpr f32 kMaxToneSeconds = 300.0f; // 비루핑 톤 최대 길이
constexpr u32 kMaxRenderSeconds = 60;   // render_pcm 최대 길이(초)

bool valid_voice_desc(const VoiceDesc& d) {
    return finite_v(d.position) && std::isfinite(d.volume) && d.volume >= 0.0f && std::isfinite(d.pitch) &&
           d.pitch > 0.0f && std::isfinite(d.min_distance) && d.min_distance > 0.0f &&
           std::isfinite(d.max_distance) && d.max_distance >= 0.0f && std::isfinite(d.rolloff) &&
           d.rolloff >= 0.0f && std::isfinite(d.doppler_factor) && d.doppler_factor >= 0.0f &&
           std::isfinite(d.occlusion_lpf_min_hz) && d.occlusion_lpf_min_hz > 0.0f &&
           std::isfinite(d.occlusion_gain_db) && d.occlusion_gain_db <= 0.0f;
}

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

Attenuation parse_attenuation(std::string_view name) noexcept {
    if (name == "none") return Attenuation::None;
    if (name == "linear") return Attenuation::Linear;
    if (name == "exponential") return Attenuation::Exponential;
    return Attenuation::Inverse;
}

void AudioEngine::Impl::shutdown() {
    if (!initialized) {
        return;
    }
    // 해제 순서: sound(→voice LPF) → 프로토타입 → 버스 노드 → engine.
    for (auto& v : voices) {
        release(*v);
    }
    voices.clear();
    free_slots.clear();
    ecs_voices.clear();
    pending_starts.clear();
    reset_ambience();
    for (auto& [path, proto] : prototypes) {
        if (proto) {
            ma_sound_uninit(proto.get());
        }
    }
    prototypes.clear();
    bus.reset();
    ma_engine_uninit(&engine);
    initialized = false;
    zone_mix_valid = false;
    listener_has_last = false;
}

void AudioEngine::Impl::release(Voice& v) {
    if (v.alive) {
        ma_sound_uninit(&v.sound);
        if (v.has_lpf) {
            ma_lpf_node_uninit(&v.lpf, nullptr);
            v.has_lpf = false;
        }
        v.alive = false;
    }
}

Voice* AudioEngine::Impl::find(VoiceHandle h) {
    if (h.index >= voices.size()) {
        return nullptr;
    }
    Voice& v = *voices[h.index];
    return (v.alive && v.generation == h.generation) ? &v : nullptr;
}

bool AudioEngine::Impl::finished(Voice& v) {
    const u64 now = ma_engine_get_time_in_pcm_frames(&engine);
    return (v.end_frame != kNoEnd && now >= v.end_frame) || ma_sound_at_end(&v.sound);
}

/// Frees finished voices, then returns a free slot (or nullopt when max_voices is reached).
std::optional<u32> AudioEngine::Impl::acquire_slot() {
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

void AudioEngine::Impl::configure(Voice& v, const VoiceDesc& d) {
    ma_sound_set_spatialization_enabled(&v.sound, d.spatial ? MA_TRUE : MA_FALSE);
    ma_sound_set_attenuation_model(&v.sound, to_ma(d.attenuation));
    ma_sound_set_min_distance(&v.sound, d.min_distance);
    ma_sound_set_max_distance(&v.sound, d.max_distance);
    ma_sound_set_rolloff(&v.sound, d.rolloff);
    ma_sound_set_doppler_factor(&v.sound, d.doppler_factor);
    ma_sound_set_volume(&v.sound, d.volume);
    ma_sound_set_pitch(&v.sound, d.pitch);
    ma_sound_set_looping(&v.sound, d.looping ? MA_TRUE : MA_FALSE);
    ma_sound_set_position(&v.sound, d.position.x, d.position.y, d.position.z);
    v.entity_id = 0;
    v.spatial = d.spatial;
    v.base_volume = d.volume;
    v.doppler_factor = d.doppler_factor;
    v.position = d.position;
    v.has_last_position = false;
    v.occlusion_min_hz = d.occlusion_lpf_min_hz;
    v.occlusion_gain_db = d.occlusion_gain_db;
    v.occlusion = 0.0f;
    v.occlusion_target = 0.0f;
    v.occlusion_timer = 0.0f;
    v.occlusion_sampled = false;
    route_voice(v, d);
}

void AudioEngine::Impl::apply_engine_volume() {
    if (initialized) {
        ma_engine_set_volume(&engine, master_volume * listener_volume);
    }
}

std::filesystem::path AudioEngine::Impl::resolve(std::string_view clip) const {
    std::filesystem::path path;
    if (clip_resolver) {
        path = clip_resolver(clip);
    }
    if (path.empty()) { // unresolved: keep the legacy cwd-relative behaviour
        path = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(clip.data()), clip.size()));
    }
    return path;
}

Result<VoiceHandle> AudioEngine::Impl::play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& d) {
    if (!initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    if (!std::isfinite(frequency_hz) || frequency_hz <= 0.0f ||
        frequency_hz > 0.5f * static_cast<f32>(desc.sample_rate) || !std::isfinite(duration_sec) ||
        duration_sec <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "Tone needs finite 0 < frequency <= Nyquist and finite duration > 0.");
    }
    if (!d.looping && duration_sec > kMaxToneSeconds) {
        return make_error(ErrorCode::InvalidArgument, "Non-looping tone duration exceeds 300 seconds.");
    }
    if (!valid_voice_desc(d)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    const auto slot = acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *voices[*slot];
    const ma_waveform_config wcfg = ma_waveform_config_init(ma_format_f32, 1, desc.sample_rate,
                                                            ma_waveform_type_sine, 0.5, frequency_hz);
    if (ma_waveform_init(&wcfg, &v.wave) != MA_SUCCESS ||
        ma_sound_init_from_data_source(&engine, &v.wave, 0, nullptr, &v.sound) != MA_SUCCESS) {
        free_slots.push_back(*slot);
        return make_error(ErrorCode::Unknown, "Failed to create tone voice.");
    }
    v.alive = true;
    v.is_tone = true;
    configure(v, d);
    const u64 now = ma_engine_get_time_in_pcm_frames(&engine);
    if (d.looping) {
        // 루핑 톤: 사인파 데이터 소스는 끝이 없으므로 stop time 없이 stop()될 때까지 재생한다.
        v.end_frame = kNoEnd;
    } else {
        v.end_frame = now + static_cast<u64>(static_cast<f64>(duration_sec) * desc.sample_rate);
        ma_sound_set_stop_time_in_pcm_frames(&v.sound, v.end_frame);
    }
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

Result<VoiceHandle> AudioEngine::Impl::play_file(const std::filesystem::path& path,
                                                 const VoiceDesc& d,
                                                 ma_uint32 flags,
                                                 const ma_sound* prototype) {
    if (!initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    std::error_code ec;
    if (prototype == nullptr && !std::filesystem::is_regular_file(path, ec)) {
        return make_error(ErrorCode::NotFound, "Audio file not found.", path.string());
    }
    if (!valid_voice_desc(d)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    const auto slot = acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *voices[*slot];
    ma_result r = MA_SUCCESS;
    if (prototype != nullptr) {
        r = ma_sound_init_copy(&engine, prototype, flags, nullptr, &v.sound);
    } else {
        // No ASYNC flag: the voice is ready for the next render.
#ifdef _WIN32
        r = ma_sound_init_from_file_w(&engine, path.c_str(), flags, nullptr, nullptr, &v.sound);
#else
        r = ma_sound_init_from_file(&engine, path.c_str(), flags, nullptr, nullptr, &v.sound);
#endif
    }
    if (r != MA_SUCCESS) {
        free_slots.push_back(*slot);
        return make_error(ErrorCode::IoError, "Failed to decode audio file.", ma_result_description(r));
    }
    v.alive = true;
    v.is_tone = false;
    v.end_frame = kNoEnd;
    configure(v, d);
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

void AudioEngine::Impl::stop(VoiceHandle h) {
    Voice* v = find(h);
    if (v == nullptr) {
        return;
    }
    release(*v);
    ++v->generation;
    free_slots.push_back(h.index);
}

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
    m.stats = {};
    m.apply_engine_volume();
    m.init_env_bus(); // 실패 시 bus 없이 기존(endpoint 직결) 경로로 동작
    return {};
}

void AudioEngine::set_master_volume(f32 volume) {
    if (!std::isfinite(volume)) {
        return;
    }
    Impl& m = *impl_;
    m.master_volume = std::clamp(volume, 0.0f, 1.0f);
    m.apply_engine_volume();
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
    m.listener = l;
    ma_engine_listener_set_position(&m.engine, 0, l.position.x, l.position.y, l.position.z);
    ma_engine_listener_set_direction(&m.engine, 0, l.forward.x, l.forward.y, l.forward.z);
    ma_engine_listener_set_world_up(&m.engine, 0, l.up.x, l.up.y, l.up.z);
    ma_engine_listener_set_velocity(&m.engine, 0, l.velocity.x, l.velocity.y, l.velocity.z);
}

Result<VoiceHandle> AudioEngine::play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& desc) {
    return impl_->play_tone(frequency_hz, duration_sec, desc);
}

Result<VoiceHandle> AudioEngine::play_wav(const std::filesystem::path& wav_path, const VoiceDesc& desc) {
    return impl_->play_file(wav_path, desc, MA_SOUND_FLAG_DECODE);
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
    v->position = p;
    return {};
}

void AudioEngine::stop(VoiceHandle voice) {
    impl_->stop(voice);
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

void AudioEngine::set_clip_resolver(ClipResolver resolver) {
    impl_->clip_resolver = std::move(resolver);
}

Result<VoiceHandle> AudioEngine::play_clip(std::string_view clip, const VoiceDesc& desc) {
    if (clip.starts_with("tone:")) {
        const std::string hz(clip.substr(5));
        return impl_->play_tone(std::strtof(hz.c_str(), nullptr), 1.0f, desc);
    }
    return impl_->play_file(impl_->resolve(clip), desc, MA_SOUND_FLAG_DECODE);
}

} // namespace yr::audio
