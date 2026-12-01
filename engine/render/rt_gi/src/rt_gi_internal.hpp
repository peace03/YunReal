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
    rhi::ShaderHandle shaders[3]{};
    rhi::ComputePipelineHandle psos[3]{}; // shadows, reflections, diffuse gi
    RtUploadArena ubo_arena;
    RtUploadArena ssbo_arena;

    struct BlasEntry {
        rhi::AccelStructHandle blas{};
        u64 built_epoch = 0;   // build is complete once device.completed_submission_count() >= this
        u64 last_used_tick = 0;
    };
    std::map<RtBlasKey, BlasEntry> blas_cache;
    u64 blas_tick = 0;
    rhi::AccelStructHandle tlas{};
    u32 tlas_capacity = 0;
    RtBufferSlice instance_slice{};
    u32 frame_counter = 0;
};

} // namespace yr::render
