#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <span>
#include <vector>

namespace yr::vfs {

enum class GpuDecompressBackend : u8 {
    Auto = 0,            ///< Use VK_NV_memory_decompression when supported, else vendor-neutral compute
    HardwareNv = 1,      ///< Require VK_NV_memory_decompression (fails with UnsupportedFeature if unavailable)
    ComputeFallback = 2, ///< Force vendor-neutral Vulkan compute shader (single batched dispatch)
};

struct GDeflateBatchItem {
    std::span<const u8> compressed_blob;
    u64 uncompressed_size = 0;
};

struct GDeflateGpuBufferBatch {
    rhi::BufferHandle output_buffer{};
    std::vector<u64> item_offsets;
    std::vector<u64> item_sizes;
    GpuDecompressBackend backend_used = GpuDecompressBackend::ComputeFallback;
    u32 item_count = 0;
    u32 tile_count = 0;
    u32 dispatch_count = 0;
    bool sorted_descending = false;
    f64 upload_ms = 0.0;
    f64 gpu_decompress_ms = 0.0;
    f64 total_ms = 0.0;
};

struct GDeflateCpuBatchResult {
    std::vector<std::vector<u8>> outputs;
    GpuDecompressBackend backend_used = GpuDecompressBackend::ComputeFallback;
    u32 item_count = 0;
    u32 tile_count = 0;
    u32 dispatch_count = 0;
    bool sorted_descending = false;
    f64 upload_ms = 0.0;
    f64 gpu_decompress_ms = 0.0;
    f64 readback_ms = 0.0;
    f64 total_ms = 0.0;
};

/// Dual-path GPU GDeflate decompressor:
/// 1) Hardware path: VK_NV_memory_decompression (vkCmdDecompressMemoryNV, GDeflate 1.0)
/// 2) Vendor-neutral Vulkan compute shader fallback (single batched dispatch, sorted by compressed size desc)
class GpuGDeflateDecompressor {
public:
    GpuGDeflateDecompressor() = default;
    ~GpuGDeflateDecompressor();

    GpuGDeflateDecompressor(const GpuGDeflateDecompressor&) = delete;
    GpuGDeflateDecompressor& operator=(const GpuGDeflateDecompressor&) = delete;
    GpuGDeflateDecompressor(GpuGDeflateDecompressor&&) noexcept;
    GpuGDeflateDecompressor& operator=(GpuGDeflateDecompressor&&) noexcept;

    /// Initializes the decompressor on `device`. `compute_spirv` is the compiled SPIR-V of
    /// `shaders/vfs/gdeflate_decompress.slang` (may be empty only if HardwareNv is always used).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, std::span<const u8> compute_spirv);
    void shutdown();

    [[nodiscard]] bool is_initialized() const noexcept { return device_ != nullptr; }
    [[nodiscard]] bool hardware_nv_supported() const noexcept;
    [[nodiscard]] bool compute_fallback_ready() const noexcept { return compute_pipeline_.is_valid(); }

    /// Decompresses a batch of GDeflate TileStreams directly into a single GPU output buffer.
    /// Small and large assets are combined into one batched submission and sorted by compressed size descending.
    /// Caller owns `result.output_buffer` and must destroy it via `device.destroy_buffer(...)`.
    [[nodiscard]] Result<GDeflateGpuBufferBatch> decompress_batch_to_gpu(
        std::span<const GDeflateBatchItem> items,
        GpuDecompressBackend backend = GpuDecompressBackend::Auto);

    /// Same as decompress_batch_to_gpu, plus staging readback to CPU vectors (for verification & asset loading).
    [[nodiscard]] Result<GDeflateCpuBatchResult> decompress_batch_to_cpu(
        std::span<const GDeflateBatchItem> items,
        GpuDecompressBackend backend = GpuDecompressBackend::Auto);

private:
    rhi::IRhiDevice* device_ = nullptr;
    rhi::ShaderHandle compute_shader_{};
    rhi::ComputePipelineHandle compute_pipeline_{};
};

} // namespace yr::vfs
