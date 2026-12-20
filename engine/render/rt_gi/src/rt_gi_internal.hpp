#pragma once

#include "yunreal/render/rt_gi_pipeline.hpp"

#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace yr::render {

struct RtBufferSlice {
    rhi::BufferHandle buffer{};
    u64 offset_bytes = 0;
    u64 size_bytes = 0;
};

/// Epoch-paged upload ring: pages are reused only after the device completed a newer submission,
/// so one command list never overwrites data it still references.
class RtUploadArena {
public:
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, u64 page_bytes, bool uniform,
                                          bool storage, std::string debug_name);
    [[nodiscard]] Result<RtBufferSlice> upload(rhi::IRhiDevice& device, std::span<const u8> data);
    void destroy(rhi::IRhiDevice& device);

private:
    struct Page {
        rhi::BufferHandle buffer{};
        u64 capacity = 0;
        u64 cursor = 0;
        u64 epoch = 0;
    };
    std::vector<Page> pages_;
    u64 page_bytes_ = 0;
    bool uniform_ = false;
    bool storage_ = false;
    std::string name_;
};

struct RtBlasKey {
    u32 vb_index = 0;
    u32 vb_gen = 0;
    u32 ib_index = 0;
    u32 ib_gen = 0;
    [[nodiscard]] bool operator<(const RtBlasKey& o) const noexcept {
        return std::tie(vb_index, vb_gen, ib_index, ib_gen) <
               std::tie(o.vb_index, o.vb_gen, o.ib_index, o.ib_gen);
    }
};

struct RtGiPipeline::Impl {
    RtGiPipelineDesc desc;
    RtGiStats stats;
    bool initialized = false;

    rhi::SamplerHandle sampler{};
    rhi::SamplerHandle linear_sampler{};
    rhi::TextureHandle fallback_cube{}; // bound when no IBL is set; never sampled then
    IblResources environment{};
    // shadows, reflections, diffuse gi, denoise temporal, a-trous rgba16f, a-trous r16f, composite
    static constexpr u32 kPsoCount = 7;
    rhi::ShaderHandle shaders[kPsoCount]{};
    rhi::ComputePipelineHandle psos[kPsoCount]{};
    RtUploadArena ubo_arena;
    RtUploadArena ssbo_arena;

    struct BlasEntry {
        rhi::AccelStructHandle blas{};
        u64 built_epoch = 0;   // build is complete once device.completed_submission_count() >= this
        u64 last_used_tick = 0;
        bool allow_update = false; // item 202: created for RtGeometryUpdate::Refit
        bool deform = false;           // item 207: created for deforming geometry (Refit / Rebuild)
        u64 build_recorded_before = 0; // item 207: device.last_submission_id() when the build was recorded
    };
    std::map<RtBlasKey, BlasEntry> blas_cache;
    u64 blas_tick = 0;
    /// ECR-R01: acceleration structures dropped while recording (evicted BLAS, outgrown TLAS).
    /// Frames still in flight may trace them (a TLAS holds raw BLAS addresses), so they are
    /// destroyed once the completed epoch reaches ready_epoch, never with a wait_idle mid-frame.
    struct RetiredAccel {
        rhi::AccelStructHandle as{};
        u64 ready_epoch = 0;
    };
    std::vector<RetiredAccel> retired_accels;
    void retire_accel(rhi::IRhiDevice& device, rhi::AccelStructHandle as);
    void release_retired_accels(rhi::IRhiDevice& device, bool all);
    rhi::AccelStructHandle tlas{};
    u32 tlas_capacity = 0;
    RtBufferSlice instance_slice{};
    u32 frame_counter = 0;

    // Denoiser state: per signal (shadows, reflections, gi) a ping-pong history, plus one
    // a-trous scratch target shared by all signals. All RGBA16_FLOAT, rgb = signal, a = distance.
    struct History {
        rhi::TextureHandle tex[2]{};
        u32 cur = 0;
        bool valid = false;
    };
    History history[3];
    rhi::TextureHandle scratch{};
    u32 denoise_width = 0;
    u32 denoise_height = 0;
};

struct RtDenoiseInputs {
    rhi::TextureHandle depth{};
    rhi::TextureHandle normal{};
    rhi::TextureHandle roughness_metallic{};
    rhi::TextureHandle velocity{};
};

struct RtCompositeInputs {
    rhi::TextureHandle depth{};
    rhi::TextureHandle normal{};
    rhi::TextureHandle roughness_metallic{};
    rhi::TextureHandle albedo{};
    rhi::TextureHandle reflections{}; // invalid = skipped
    rhi::TextureHandle gi{};          // invalid = skipped
    rhi::TextureHandle hdr_lit{};
};

/// Temporal accumulation + two edge-aware a-trous iterations; `signal` (0 shadows,
/// 1 reflections, 2 gi) is both the noisy input and the denoised output.
[[nodiscard]] Result<void> rt_denoise_signal(RtGiPipeline::Impl& s, rhi::IRhiDevice& device,
                                             rhi::IRhiCommandList& cmd,
                                             const PbrCameraData& camera, u32 signal,
                                             const RtDenoiseInputs& in, rhi::TextureHandle target);

[[nodiscard]] Result<void> rt_composite(RtGiPipeline::Impl& s, rhi::IRhiDevice& device,
                                        rhi::IRhiCommandList& cmd, const PbrCameraData& camera,
                                        const RtCompositeInputs& in);

void rt_destroy_denoise_targets(RtGiPipeline::Impl& s, rhi::IRhiDevice& device);

/// True when both IBL cubemaps are set; binds them (or the fallback) to slots 8/9 and the
/// linear sampler to slot 10.
bool rt_bind_environment(const RtGiPipeline::Impl& s, rhi::IRhiCommandList& cmd);

} // namespace yr::render
