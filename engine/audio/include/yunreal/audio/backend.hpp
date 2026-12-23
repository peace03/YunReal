#pragma once

// Phase G3-b: the device side of the audio engine behind one interface. AudioEngine only knows
// IAudioBackend: it hands over a render function and never touches a sound card API itself. The
// miniaudio device lives in backend_miniaudio.cpp; the null backend has no thread and is pumped by
// render_pcm() / render_into().

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <memory>
#include <vector>

namespace yr::audio {

struct BackendDesc {
    u32 sample_rate = 48000;
    u32 channels = 2;
};

/// Fills `frames` interleaved f32 frames. Runs on the device thread: no allocation, lock or I/O.
using RenderFn = void (*)(void* user, f32* out, u32 frames);

struct BackendStats {
    u64 callbacks = 0;
    u64 frames = 0;
    u64 dropouts = 0;       ///< callbacks whose render time exceeded the audio they produced
    f32 max_load = 0.0f;    ///< worst render time / buffer time
    f32 period_ms = 0.0f;   ///< device period (0 for the null backend)
};

class IAudioBackend {
public:
    virtual ~IAudioBackend() = default;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
    /// Opens the output and starts calling `render`.
    [[nodiscard]] virtual Result<void> open(const BackendDesc& desc, RenderFn render, void* user) = 0;
    /// Stops the device thread: `render` is not running and will not be called after this returns.
    virtual void close() = 0;
    /// Pulls frames on the calling thread. Only backends without a device support it.
    [[nodiscard]] virtual Result<void> pump(f32* out, u32 frames) = 0;
    [[nodiscard]] virtual BackendStats stats() const noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IAudioBackend> create_miniaudio_backend();
[[nodiscard]] std::unique_ptr<IAudioBackend> create_null_backend();
/// "0.11.26": version of the miniaudio build behind the device backend and the decoder.
[[nodiscard]] const char* miniaudio_version() noexcept;

struct PcmSnapshot;
/// Decodes a WAV / FLAC / MP3 file to interleaved f32 at `sample_rate` (0 = the file's own rate),
/// keeping at most two channels. Never call it from a render function.
[[nodiscard]] Result<PcmSnapshot> decode_audio_file(const std::filesystem::path& path, u32 sample_rate = 0);

} // namespace yr::audio
