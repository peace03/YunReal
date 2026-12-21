#pragma once

// Item 214 (Phase E4): Effekseer (MIT) runtime spike. Effects (.efkefc / .efk) authored for this
// engine are simulated by Effekseer's manager and drawn by its Vulkan renderer into `hdr_lit`
// (depth-tested against the reversed-Z scene depth, no depth writes) right before TAA, through
// IRhiCommandList::execute_native. Compiled only with YR_ENABLE_EFFEKSEER=ON; otherwise every call
// reports UnsupportedFeature and nothing is registered. No instance = no pass, no resource.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace yr::render {

struct EffekseerEffectsDesc {
    std::string output_resource = "hdr_lit"; ///< RGBA16_FLOAT
    std::string depth_resource = "depth";     ///< D32 reversed-Z
    std::string insert_before = "taa";
    u32 max_instances = 16000; ///< Effekseer manager instance pool
    u32 max_squares = 20000;   ///< sprite renderer vertex budget (quads per frame)
    u32 swap_buffers = 4;      ///< per-frame ring of descriptor pools / constant memory (>= frames in flight)
    u32 worker_threads = 0;    ///< Effekseer worker threads (0 = update on the calling thread)
};

struct EffekseerInstance {
    std::string path; ///< absolute .efkefc / .efk path
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    u64 id = 0;       ///< stable identity (entity id): a new id plays, a missing id stops
    i32 seed = 1;     ///< random seed of this playback (deterministic replays)
};

struct EffekseerStats {
    u32 playing = 0;           ///< live effect handles
    u32 instances = 0;         ///< Effekseer instances (particles, ribbon / track nodes) after the last update
    u32 loaded_effects = 0;
    u32 pipelines = 0;         ///< pipelines Effekseer's LLGI backend has created so far (lazy, first draw)
    u32 prewarm_pipelines = 0; ///< pipelines that existed right after prewarm()
    u32 draw_calls = 0;        ///< last recorded frame
    u32 draw_vertices = 0;
    f64 update_ms = 0.0;       ///< CPU, last frame (Manager::Update)
    f64 record_ms = 0.0;       ///< CPU, last frame (render pass + Manager::Draw recording)
    f64 load_ms = 0.0;         ///< CPU, total effect loading
    f64 draw_wait_ms = 0.0;    ///< inside record_ms: waiting for Effekseer worker-thread update (Manager draw breakdown)
    f64 draw_sets_ms = 0.0;    ///< inside record_ms: Effekseer vertex generation + command recording
    u64 heap_bytes = 0;        ///< Effekseer allocations alive now (CPU heap, via its allocator hooks)
    u64 heap_peak_bytes = 0;
    u64 frames = 0;            ///< frames drawn
};

class EffekseerEffects {
public:
    EffekseerEffects();
    ~EffekseerEffects();
    EffekseerEffects(const EffekseerEffects&) = delete;
    EffekseerEffects& operator=(const EffekseerEffects&) = delete;

    /// True when the engine was built with YR_ENABLE_EFFEKSEER.
    [[nodiscard]] static bool available() noexcept;

    /// Creates the manager, the Vulkan renderer (on the RHI's own VkDevice and graphics queue) and
    /// its render pass. Fails with UnsupportedFeature without Effekseer or a Vulkan device.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const EffekseerEffectsDesc& desc = {});
    /// Loads (and caches) an effect file with its textures. register_with_rdg loads on demand too.
    [[nodiscard]] Result<void> preload(const std::string& path);
    /// Plays / stops / moves instances to match `instances`, advances the simulation by `dt`
    /// seconds and adds pass "effekseer_draw" (GPU timed) writing hdr_lit. Returns false when
    /// nothing was registered (empty list, every effect failed to load).
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 std::span<const EffekseerInstance> instances, f32 dt);
    /// Draws every loaded effect once into a 16x16 offscreen target (submitted and waited), so
    /// Effekseer's lazily created pipelines exist before the first frame. Returns pipelines created.
    [[nodiscard]] Result<u32> prewarm(rhi::IRhiDevice& device);
    /// Stops every playing effect (the next instance set restarts them).
    void release_effects();
    [[nodiscard]] EffekseerStats stats() const noexcept;
    [[nodiscard]] bool initialized() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// True when `path` names an Effekseer effect (.efkefc / .efk, case-insensitive).
[[nodiscard]] bool is_effekseer_effect_path(std::string_view path) noexcept;

} // namespace yr::render
