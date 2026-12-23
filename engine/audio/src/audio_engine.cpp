#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "audio_internal.hpp"
#include "audio_nodes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <new>
#include <string>
#include <utility>

namespace yr::audio {

namespace {

constexpr f32 kMaxToneSeconds = 300.0f; // 비루핑 톤 최대 길이

bool valid_voice_desc(const VoiceDesc& d) {
    return finite_v(d.position) && std::isfinite(d.volume) && d.volume >= 0.0f && std::isfinite(d.pitch) &&
           d.pitch > 0.0f && std::isfinite(d.min_distance) && d.min_distance > 0.0f &&
           std::isfinite(d.max_distance) && d.max_distance >= 0.0f && std::isfinite(d.rolloff) &&
           d.rolloff >= 0.0f && std::isfinite(d.doppler_factor) && d.doppler_factor >= 0.0f &&
           std::isfinite(d.occlusion_lpf_min_hz) && d.occlusion_lpf_min_hz > 0.0f &&
           std::isfinite(d.occlusion_gain_db) && d.occlusion_gain_db <= 0.0f && std::isfinite(d.start_s) &&
           d.start_s >= 0.0f;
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

void HrtfDeleter::operator()(HrtfNode* n) const {
    if (n != nullptr) {
        hrtf_node_uninit(n);
        delete n;
    }
}

void AudioEngine::Impl::shutdown() {
    stop_async(); // joins the audio thread before anything it touches goes away
    if (!initialized) {
        return;
    }
    if (device) device->close(); // no render call from here on
    device.reset();
    live_mixer.store(nullptr);
    routing.store(nullptr);
    voices_routed = false;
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
    mix_nodes.reset();
    mixer.reset();
    live_steam.store(nullptr);
    steam_hrtf.store(nullptr);
    steam_reverb_on.store(false);
    steam.reset();
    steam_probe_file.clear();
    cue_files.clear();
    fifo_left = 0;
    bus.reset();
    ma_engine_uninit(&engine);
    initialized = false;
    zone_mix_valid = false;
    listener_has_last = false;
    source_configs.clear();
    layer_configs.clear();
    oneshot_configs.clear();
    virtual_sources.clear();
    virtual_since.clear();
    lazy_map.clear();
    geometry = AcousticGeometry{};
    tracer.reset();
    room_valid = false;
    game = GameSide{};
}

void AudioEngine::Impl::release(Voice& v) {
    if (v.alive) {
        ma_sound_uninit(&v.sound); // sound first: it feeds the filter / HRTF nodes
        if (v.has_lpf) {
            ma_lpf_node_uninit(&v.lpf, nullptr);
            v.has_lpf = false;
        }
        v.hrtf.reset();
        v.proc.reset();
        v.alive = false;
        v.dying = false;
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
            if (!v.dying) ++v.generation;
            release(v);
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
    voices.back()->steam_slot = Mixer::kMaxInstances + static_cast<u32>(voices.size() - 1);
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
    v.max_distance = d.max_distance;
    v.acoustic_sampled = false;
    v.acoustic_timer = 0.0f;
    v.path_gain = v.path_gain_target = 1.0f;
    v.path_log_hz = v.path_log_hz_target = 0.0f;
    v.apparent = v.apparent_target = d.position;
    v.path_occluded = v.path_diffracted = false;
    v.steps_seen = 0;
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
    v.mix_bus = d.bus;
    route_voice(v, d);
    route_to_bus(v);
}

void AudioEngine::Impl::set_volume(Voice& v, f32 volume) {
    // Occlusion / acoustics scale the base volume: keep their current factor.
    const f32 factor = v.base_volume > 0.0f ? ma_sound_get_volume(&v.sound) / v.base_volume : 1.0f;
    v.base_volume = volume;
    ma_sound_set_volume(&v.sound, volume * factor);
}

void AudioEngine::Impl::apply_engine_volume() {
    if (initialized) {
        ma_engine_set_volume(&engine, master_volume.load(std::memory_order_relaxed) * listener_volume);
    }
}

bool AudioEngine::Impl::use_binaural(const VoiceDesc& d) const {
    return d.spatial && bus != nullptr && desc.channels == 2 && frame_options.binaural;
}

bool AudioEngine::Impl::acoustics_on() const {
    return frame_options.acoustics;
}

namespace {

/// ma_sound_init_ex wrapper: binaural voices keep a mono spatializer output (gain + doppler only)
/// for the HRTF node; everything else uses the engine channel count.
ma_result init_sound(ma_engine* engine, ma_sound* sound, ma_data_source* ds, const std::filesystem::path* path,
                     ma_uint32 flags, bool mono_out) {
    ma_sound_config cfg = ma_sound_config_init_2(engine);
    cfg.pDataSource = ds;
#ifdef _WIN32
    cfg.pFilePathW = path != nullptr ? path->c_str() : nullptr;
#else
    cfg.pFilePath = path != nullptr ? path->c_str() : nullptr;
#endif
    // A mono output cannot attach to the stereo endpoint: route_voice() wires it to the HRTF node.
    cfg.flags = flags | (mono_out ? static_cast<ma_uint32>(MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT) : 0u);
    cfg.channelsOut = mono_out ? 1u : 0u;
    const ma_result r = ma_sound_init_ex(engine, &cfg, sound);
    // The mono spatializer still "pans" into its single channel (a side-dependent gain up to ~13 dB);
    // direction belongs to the HRTF node, so keep only distance attenuation and doppler here.
    if (r == MA_SUCCESS && mono_out) ma_sound_set_directional_attenuation_factor(sound, 0.0f);
    return r;
}

} // namespace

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
        init_sound(&engine, &v.sound, &v.wave, nullptr, 0, use_binaural(d)) != MA_SUCCESS) {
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
    if (prototype != nullptr && !use_binaural(d)) {
        r = ma_sound_init_copy(&engine, prototype, flags, nullptr, &v.sound);
    } else {
        // No ASYNC flag: the voice is ready for the next render. Binaural copies re-open the file
        // (the resource manager shares the decoded buffer) to get a mono spatializer output.
        r = init_sound(&engine, &v.sound, nullptr, &path, prototype != nullptr ? MA_SOUND_FLAG_DECODE : flags,
                       use_binaural(d));
    }
    if (r != MA_SUCCESS) {
        free_slots.push_back(*slot);
        return make_error(ErrorCode::IoError, "Failed to decode audio file.", ma_result_description(r));
    }
    v.alive = true;
    v.is_tone = false;
    v.end_frame = kNoEnd;
    configure(v, d);
    if (d.start_s > 0.0f) { // item 239
        f32 length = 0.0f;
        f32 at = d.start_s;
        if (ma_sound_get_length_in_seconds(&v.sound, &length) == MA_SUCCESS && length > 0.0f) {
            at = d.looping ? std::fmod(at, length) : (std::min)(at, length);
        }
        (void)ma_sound_seek_to_second(&v.sound, at);
    }
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

Result<VoiceHandle> AudioEngine::Impl::play_proc(std::string_view clip, const VoiceDesc& d) {
    if (!initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    if (!valid_voice_desc(d)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    // Format is decided here only: mono for spatial voices (panner / HRTF), the engine layout for beds.
    auto src = make_proc_source(clip, desc.sample_rate, d.spatial ? 1u : desc.channels);
    if (!src) {
        return std::unexpected(src.error());
    }
    const auto slot = acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *voices[*slot];
    v.proc.reset(src->release());
    if (init_sound(&engine, &v.sound, &v.proc->base, nullptr, 0, use_binaural(d)) != MA_SUCCESS) {
        v.proc.reset();
        free_slots.push_back(*slot);
        return make_error(ErrorCode::Unknown, "Failed to create procedural voice.");
    }
    v.alive = true;
    v.is_tone = false;
    v.end_frame = kNoEnd;
    configure(v, d);
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

ClipSynthesizer AudioEngine::Impl::find_synthesizer(std::string_view clip) {
    const usize colon = clip.find(':');
    if (colon == std::string_view::npos) return {};
    std::scoped_lock lock(synth_mutex);
    for (const auto& [scheme, fn] : synthesizers) {
        if (clip.substr(0, colon) == scheme) return fn;
    }
    return {};
}

Result<VoiceHandle> AudioEngine::Impl::play_synth(const ClipSynthesizer& synth, std::string_view clip, const VoiceDesc& d) {
    if (!initialized) {
        return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    }
    if (!valid_voice_desc(d)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid VoiceDesc (non-finite or out of range).");
    }
    auto voice = synth(clip, desc.sample_rate);
    if (!voice) return std::unexpected(voice.error());
    auto src = make_synth_source(std::move(*voice), desc.sample_rate, d.spatial ? 1u : desc.channels);
    if (!src) return std::unexpected(src.error());
    const auto slot = acquire_slot();
    if (!slot) {
        return make_error(ErrorCode::OutOfMemory, "max_voices reached.");
    }
    Voice& v = *voices[*slot];
    v.proc.reset(src->release());
    if (init_sound(&engine, &v.sound, &v.proc->base, nullptr, 0, use_binaural(d)) != MA_SUCCESS) {
        v.proc.reset();
        free_slots.push_back(*slot);
        return make_error(ErrorCode::Unknown, "Failed to create synthesized voice.");
    }
    v.alive = true;
    v.is_tone = false;
    v.end_frame = kNoEnd;
    configure(v, d);
    ma_sound_start(&v.sound);
    return VoiceHandle{*slot, v.generation};
}

Result<VoiceHandle> AudioEngine::Impl::play_any(std::string_view clip,
                                                const std::filesystem::path& path,
                                                const VoiceDesc& d,
                                                ma_uint32 flags) {
    if (clip.starts_with("tone:")) {
        const std::string hz(clip.substr(5));
        return play_tone(std::strtof(hz.c_str(), nullptr), 1.0f, d);
    }
    if (clip.starts_with("proc:")) {
        return play_proc(clip, d);
    }
    if (path.empty() && any_synthesizer.load(std::memory_order_acquire)) {
        if (ClipSynthesizer synth = find_synthesizer(clip)) return play_synth(synth, clip, d);
    }
    return play_file(path.empty() ? resolve(clip) : path, d, flags);
}

void AudioEngine::Impl::stop(VoiceHandle h) {
    Voice* v = find(h);
    if (v == nullptr) {
        return;
    }
    ++v->generation; // the handle is dead either way
    if (live_mixer.load(std::memory_order_relaxed) != nullptr) {
        const u32 fade = desc.sample_rate * 3 / 1000;
        ma_sound_set_fade_in_pcm_frames(&v->sound, -1.0f, 0.0f, fade);
        v->end_frame = (std::min)(v->end_frame, ma_engine_get_time_in_pcm_frames(&engine) + fade + kMixBlock);
        v->dying = true; // sync_bus_routing() frees the slot
        return;
    }
    release(*v);
    free_slots.push_back(h.index);
}

} // namespace yr::audio
