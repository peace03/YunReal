#include "yunreal/audio/audio_engine.hpp"

#include <miniaudio.h>

namespace yr::audio {

// Wave 2 (p3-physics-audio) replaces these stubs with the real miniaudio implementation.
struct AudioEngine::Impl {
    AudioEngineDesc desc;
    ListenerState listener;
    bool initialized = false;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "AudioEngine is a Phase 3 Stage 1 stub.");
}
} // namespace

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() = default;
AudioEngine::AudioEngine(AudioEngine&&) noexcept = default;
AudioEngine& AudioEngine::operator=(AudioEngine&&) noexcept = default;

Result<void> AudioEngine::initialize(const AudioEngineDesc& desc) {
    if (desc.sample_rate == 0 || desc.channels == 0 || desc.max_voices == 0) {
        return make_error(ErrorCode::InvalidArgument, "Invalid AudioEngineDesc.");
    }
    impl_->desc = desc;
    impl_->initialized = true;
    return {};
}

void AudioEngine::shutdown() { impl_->initialized = false; }
void AudioEngine::set_listener(const ListenerState& listener) { impl_->listener = listener; }
Result<VoiceHandle> AudioEngine::play_tone(f32, f32, const VoiceDesc&) { return stub_error(); }
Result<VoiceHandle> AudioEngine::play_wav(const std::filesystem::path&, const VoiceDesc&) { return stub_error(); }
Result<void> AudioEngine::set_voice_position(VoiceHandle, const Vec3&) { return stub_error(); }
void AudioEngine::stop(VoiceHandle) {}
Result<void> AudioEngine::sync_from_ecs(ecs::World&) { return stub_error(); }
Result<PcmSnapshot> AudioEngine::render_pcm(u32) { return stub_error(); }

} // namespace yr::audio
