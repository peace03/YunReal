#pragma once

// Phase G3-b: Steam Audio 4.8.1 (Apache-2.0, YR_ENABLE_STEAM_AUDIO) behind the bus mixer's renderer
// interfaces: measured-HRTF binaural rendering per sound, and one listener-centred room reverb for all
// spatial buses, either simulated at run time (a worker thread traces the acoustic geometry) or read
// from probes baked offline. The BVH occlusion / diffraction of acoustics.hpp keeps feeding both.
// Without the build option create() and bake() return UnsupportedFeature.

#include "yunreal/audio/acoustics.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <memory>
#include <span>
#include <vector>

namespace yr::audio {

struct SteamAudioDesc {
    u32 sample_rate = 48000;
    u32 slots = Mixer::kMaxInstances; ///< binaural voices
    bool bilinear = true;       ///< HRTF interpolation; the engine uses nearest (2.5 times cheaper, still cross-faded)
    bool reverb = false;        ///< allocates the room reverb and its worker
    f32 reverb_seconds = 1.0f;  ///< impulse response length (0.2 - 2)
    u32 order = 1;              ///< Ambisonics order of the reverb (0 - 2)
    u32 rays = 4096;            ///< per simulation step
    u32 bounces = 16;
    u32 threads = 2;            ///< simulation threads
    f32 interval_s = 0.1f;      ///< time between simulation steps
};

struct SteamBakeDesc {
    f32 probe_spacing = 3.0f;   ///< m, uniform floor grid
    f32 probe_height = 1.6f;
    u32 rays = 16384;
    u32 bounces = 32;
    f32 reverb_seconds = 1.0f;
    u32 order = 1;
    u32 threads = 4;
};

struct SteamBake {
    std::vector<u8> data; ///< serialized probe batch
    u32 probes = 0;
    f32 seconds = 0.0f;   ///< bake time
};

struct SteamAudioStats {
    u64 simulations = 0;
    f32 simulation_ms = 0.0f; ///< last step (worker thread)
    u32 triangles = 0;
    u32 probes = 0;
};

class SteamAudio final : public IBinauralRenderer, public IReverbRenderer {
public:
    [[nodiscard]] static Result<std::unique_ptr<SteamAudio>> create(const SteamAudioDesc& desc);
    [[nodiscard]] static bool available() noexcept;
    ~SteamAudio() override;
    SteamAudio(const SteamAudio&) = delete;
    SteamAudio& operator=(const SteamAudio&) = delete;

    // Render thread.
    void process(u32 slot, bool restart, const Vec3& direction, const f32* mono, f32* stereo) override;
    void process_reverb(const f32* mono, f32* stereo) override;

    // Any one control thread.
    void set_geometry(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes);
    void set_listener(const Vec3& position, const Vec3& forward, const Vec3& up);
    /// Uses baked probes instead of tracing (empty = back to tracing).
    [[nodiscard]] Result<void> load_probes(std::span<const u8> data);
    [[nodiscard]] SteamAudioStats stats() const;
    /// Blocks until the worker has simulated the current geometry and listener (tests, offline renders).
    void wait_simulated();

    /// Offline: places probes over the floors of the geometry and bakes the reverb at each of them.
    [[nodiscard]] static Result<SteamBake> bake(const std::vector<AcousticBox>& boxes,
                                                const std::vector<AcousticMesh>& meshes, const SteamBakeDesc& desc);

private:
    SteamAudio();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::audio
