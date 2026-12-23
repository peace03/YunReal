// AudioEngine public API: thin wrappers over Impl. In async mode play / stop / position calls become
// commands for the audio thread (lazy handles); render_pcm / render_into flush first.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "audio_internal.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace yr::audio {

namespace {

constexpr u32 kMaxRenderSeconds = 60; // render_pcm 최대 길이(초)

} // namespace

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
    cfg.noDevice = MA_TRUE; // the output belongs to IAudioBackend
    const ma_result r = ma_engine_init(&cfg, &m.engine);
    if (r != MA_SUCCESS) {
        return make_error(ErrorCode::Unknown, "ma_engine_init failed.", ma_result_description(r));
    }
    m.desc = desc;
    m.direct_fifo.assign(static_cast<usize>(AudioEngine::Impl::kGraphBlock) * desc.channels, 0.0f);
    m.direct_left = 0;
    m.options = desc.options;
    m.frame_options = desc.options;
    m.initialized = true;
    m.stats = {};
    m.apply_engine_volume();
    m.init_env_bus(); // 실패 시 bus 없이 기존(endpoint 직결) 경로로 동작
    if (desc.options.mixer) {
        if (auto mixer = m.enable_mixer(desc.mixer); !mixer) {
            m.shutdown();
            return mixer;
        }
    }
    m.device = desc.backend_factory                    ? desc.backend_factory()
               : desc.backend == AudioBackend::Null ? create_null_backend()
                                                    : create_miniaudio_backend();
    Result<void> opened = make_error(ErrorCode::InvalidArgument, "backend_factory returned no backend.");
    if (m.device) {
        opened = m.device->open({.sample_rate = desc.sample_rate, .channels = desc.channels},
                                [](void* user, f32* out, u32 frames) { static_cast<Impl*>(user)->render(out, frames); }, &m);
    }
    if (!opened) {
        m.shutdown();
        return opened;
    }
    return {};
}

void AudioEngine::set_master_volume(f32 volume) {
    if (!std::isfinite(volume)) {
        return;
    }
    Impl& m = *impl_;
    m.master_volume.store(std::clamp(volume, 0.0f, 1.0f));
    if (!m.async_running()) {
        m.apply_engine_volume();
    } // async: the audio thread applies it with the next snapshot
}

f32 AudioEngine::master_volume() const noexcept {
    return impl_->master_volume.load();
}

void AudioEngine::shutdown() {
    if (impl_) {
        impl_->shutdown();
    }
}

void AudioEngine::set_listener(const ListenerState& l) {
    Impl& m = *impl_;
    if (m.initialized && finite_v(l.position) && finite_v(l.forward) && finite_v(l.up)) {
        m.game_listener = l;
        if (m.mixer) m.mixer->set_listener(l.position, l.forward, l.up, m.options.binaural);
    }
    if (!m.initialized || !finite_v(l.position) || !finite_v(l.forward) || !finite_v(l.up) ||
        !finite_v(l.velocity)) {
        return; // 비유한 값은 무시
    }
    if (FrameInput* f = m.command_frame()) {
        f->listener = l; // async: carried by the next snapshot (an ECS listener overrides it)
        f->listener_found = true;
        return;
    }
    m.listener = l;
    ma_engine_listener_set_position(&m.engine, 0, l.position.x, l.position.y, l.position.z);
    ma_engine_listener_set_direction(&m.engine, 0, l.forward.x, l.forward.y, l.forward.z);
    ma_engine_listener_set_world_up(&m.engine, 0, l.up.x, l.up.y, l.up.z);
    ma_engine_listener_set_velocity(&m.engine, 0, l.velocity.x, l.velocity.y, l.velocity.z);
}

namespace {

/// Async: the handle is reserved now, the voice is created by the audio thread (lazy handle).
VoiceHandle push_play(AudioEngine::Impl& m, FrameInput& f, Command::Kind kind, std::string_view text,
                      std::filesystem::path path, const VoiceDesc& d, f32 a = 0.0f, f32 b = 0.0f) {
    const VoiceHandle h = m.new_lazy_handle();
    Command c;
    c.kind = kind;
    c.lazy = h.index & ~kLazyBit;
    c.desc = d;
    c.text = std::string(text);
    c.path = std::move(path);
    c.a = a;
    c.b = b;
    f.commands.push_back(std::move(c));
    return h;
}

} // namespace

Result<VoiceHandle> AudioEngine::play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& desc) {
    if (FrameInput* f = impl_->command_frame()) {
        return push_play(*impl_, *f, Command::Kind::PlayTone, {}, {}, desc, frequency_hz, duration_sec);
    }
    return impl_->play_tone(frequency_hz, duration_sec, desc);
}

Result<VoiceHandle> AudioEngine::play_wav(const std::filesystem::path& wav_path, const VoiceDesc& desc) {
    if (FrameInput* f = impl_->command_frame()) {
        return push_play(*impl_, *f, Command::Kind::PlayWav, {}, wav_path, desc);
    }
    return impl_->play_file(wav_path, desc, MA_SOUND_FLAG_DECODE);
}

Result<void> AudioEngine::set_voice_position(VoiceHandle voice, const Vec3& p) {
    if (!finite_v(p)) {
        return make_error(ErrorCode::InvalidArgument, "Voice position must be finite.");
    }
    if (is_cue(voice) && impl_->mixer) {
        impl_->mixer->set_position(voice.index & kCueIdMask, p);
        return {};
    }
    if (FrameInput* f = impl_->command_frame()) {
        Command c;
        c.kind = Command::Kind::SetPosition;
        c.lazy = voice.index;
        c.b = static_cast<f32>(voice.generation);
        c.position = p;
        f->commands.push_back(std::move(c));
        return {};
    }
    Voice* v = impl_->find(impl_->resolve_handle(voice));
    if (v == nullptr) {
        return make_error(ErrorCode::NotFound, "Invalid voice handle.");
    }
    ma_sound_set_position(&v->sound, p.x, p.y, p.z);
    v->position = p;
    return {};
}

Result<void> AudioEngine::set_voice_volume(VoiceHandle voice, f32 volume) {
    if (!std::isfinite(volume) || volume < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "Voice volume must be finite and >= 0.");
    }
    if (is_cue(voice) && impl_->mixer) {
        impl_->mixer->set_volume(voice.index & kCueIdMask, volume);
        return {};
    }
    if (FrameInput* f = impl_->command_frame()) {
        Command c;
        c.kind = Command::Kind::SetVolume;
        c.lazy = voice.index;
        c.b = static_cast<f32>(voice.generation);
        c.a = volume;
        f->commands.push_back(std::move(c));
        return {};
    }
    Voice* v = impl_->find(impl_->resolve_handle(voice));
    if (v == nullptr) return make_error(ErrorCode::NotFound, "Invalid voice handle.");
    impl_->set_volume(*v, volume);
    return {};
}

std::optional<f32> AudioEngine::voice_time(VoiceHandle voice) const {
    if (impl_->command_frame() != nullptr) return std::nullopt;
    Voice* v = impl_->find(impl_->resolve_handle(voice));
    f32 seconds = 0.0f;
    if (v == nullptr || impl_->finished(*v) || ma_sound_get_cursor_in_seconds(&v->sound, &seconds) != MA_SUCCESS) {
        return std::nullopt;
    }
    return seconds;
}

void AudioEngine::stop(VoiceHandle voice) {
    if (is_cue(voice)) {
        if (impl_->mixer) impl_->mixer->stop(voice.index & kCueIdMask);
        return;
    }
    if (FrameInput* f = impl_->command_frame()) {
        Command c;
        c.kind = Command::Kind::Stop;
        c.lazy = voice.index;
        c.b = static_cast<f32>(voice.generation);
        f->commands.push_back(std::move(c));
        return;
    }
    impl_->stop(impl_->resolve_handle(voice));
}

Result<PcmSnapshot> AudioEngine::render_pcm(u32 frame_count) {
    Impl& m = *impl_;
    if (!m.initialized || m.desc.backend != AudioBackend::Null) {
        return make_error(ErrorCode::UnsupportedFeature, "render_pcm requires an initialized Null backend.");
    }
    if (frame_count == 0 || frame_count > static_cast<u64>(m.desc.sample_rate) * kMaxRenderSeconds) {
        return make_error(ErrorCode::InvalidArgument, "render_pcm frame_count must be in [1, sample_rate*60].");
    }
    flush(); // async: deterministic snapshots for tests
    PcmSnapshot out;
    out.sample_rate = m.desc.sample_rate;
    out.channels = m.desc.channels;
    try {
        out.samples.assign(static_cast<usize>(frame_count) * m.desc.channels, 0.0f);
    } catch (const std::bad_alloc&) {
        return make_error(ErrorCode::OutOfMemory, "render_pcm buffer allocation failed.");
    }
    if (auto r = render_into(out.samples.data(), frame_count); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

Result<void> AudioEngine::render_into(f32* out, u32 frame_count) {
    Impl& m = *impl_;
    if (!m.initialized || !m.device || out == nullptr) {
        return make_error(ErrorCode::UnsupportedFeature, "render_into requires an initialized Null backend.");
    }
    return m.device->pump(out, frame_count);
}

void AudioEngine::set_clip_resolver(ClipResolver resolver) {
    impl_->clip_resolver = std::move(resolver);
}

void AudioEngine::set_clip_synthesizer(std::string scheme, ClipSynthesizer synthesizer) {
    Impl& m = *impl_;
    std::scoped_lock lock(m.synth_mutex);
    std::erase_if(m.synthesizers, [&](const auto& e) { return e.first == scheme; });
    if (synthesizer) m.synthesizers.emplace_back(std::move(scheme), std::move(synthesizer));
    m.any_synthesizer.store(!m.synthesizers.empty(), std::memory_order_release);
}

Result<VoiceHandle> AudioEngine::play_clip(std::string_view clip, const VoiceDesc& desc) {
    Impl& m = *impl_;
    if (clip.starts_with("cue:")) return m.play_cue(clip, desc);
    if (FrameInput* f = m.command_frame()) {
        if (clip.starts_with("proc:")) {
            if (auto spec = parse_procedural_clip(clip); !spec) {
                return std::unexpected(spec.error()); // syntax errors stay synchronous
            }
        }
        const bool file = !clip.starts_with("tone:") && !clip.starts_with("proc:") &&
                          (!m.any_synthesizer.load(std::memory_order_acquire) || !m.find_synthesizer(clip)); // item 219: synthesized on the audio thread
        return push_play(m, *f, Command::Kind::PlayClip, clip, file ? m.resolve(clip) : std::filesystem::path{}, desc);
    }
    return m.play_any(clip, {}, desc);
}

void AudioEngine::set_options(const AudioOptions& options) {
    Impl& m = *impl_;
    m.options = options; // read by gather on this thread; the snapshot carries it
    if (!m.async_running()) {
        m.frame_options = options; // sync: direct play_* calls before the next update see it too
    }
}

AudioOptions AudioEngine::options() const {
    return impl_->options;
}

} // namespace yr::audio
