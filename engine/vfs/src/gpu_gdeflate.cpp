#include "yunreal/vfs/gpu_gdeflate.hpp"
#include "yunreal/vfs/compression.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace yr::vfs {

namespace {

constexpr u64 kGpuTileAlign = 16ull;
constexpr u64 kGpuOutputAlign = 64ull;

struct TileJobGpu {
    u32 in_pos = 0;
    u32 in_size = 0;
    u32 out_pos = 0;
    u32 out_size = 0;
};
static_assert(sizeof(TileJobGpu) == 16u);

[[nodiscard]] u64 align_up(u64 v, u64 a) noexcept {
    return (v + a - 1ull) & ~(a - 1ull);
}

struct ScopedBuffer {
    rhi::IRhiDevice* device = nullptr;
    rhi::BufferHandle handle{};
    ~ScopedBuffer() {
        if (device && handle.is_valid()) {
            device->destroy_buffer(handle);
        }
    }
    rhi::BufferHandle release() noexcept {
        auto h = handle;
        handle = {};
        return h;
    }
};

} // namespace

GpuGDeflateDecompressor::~GpuGDeflateDecompressor() {
    shutdown();
}

GpuGDeflateDecompressor::GpuGDeflateDecompressor(GpuGDeflateDecompressor&& other) noexcept
    : device_(other.device_),
      compute_shader_(other.compute_shader_),
      compute_pipeline_(other.compute_pipeline_) {
    other.device_ = nullptr;
    other.compute_shader_ = {};
    other.compute_pipeline_ = {};
}

GpuGDeflateDecompressor& GpuGDeflateDecompressor::operator=(GpuGDeflateDecompressor&& other) noexcept {
    if (this != &other) {
        shutdown();
        device_ = other.device_;
        compute_shader_ = other.compute_shader_;
        compute_pipeline_ = other.compute_pipeline_;
        other.device_ = nullptr;
        other.compute_shader_ = {};
        other.compute_pipeline_ = {};
    }
    return *this;
}

Result<void> GpuGDeflateDecompressor::initialize(rhi::IRhiDevice& device, std::span<const u8> compute_spirv) {
    shutdown();
    device_ = &device;

    if (!compute_spirv.empty()) {
        auto sh = device.create_shader(rhi::ShaderDesc{
            .stage = rhi::ShaderStage::Compute,
            .spirv = std::vector<u8>(compute_spirv.begin(), compute_spirv.end()),
            .entry_point = "main",
            .debug_name = "vfs_gdeflate_decompress_cs",
        });
        if (!sh) {
            device_ = nullptr;
            return std::unexpected(sh.error());
        }
        compute_shader_ = *sh;

        auto pipe = device.create_compute_pipeline(rhi::ComputePipelineDesc{
            .compute_shader = compute_shader_,
            .bindings = {
                rhi::ResourceBindingDesc{.set = 0, .binding = 0, .kind = rhi::BindingKind::StorageBufferSrv},
                rhi::ResourceBindingDesc{.set = 0, .binding = 1, .kind = rhi::BindingKind::StorageBufferSrv},
                rhi::ResourceBindingDesc{.set = 0, .binding = 2, .kind = rhi::BindingKind::StorageBufferUav},
            },
            .debug_name = "vfs_gdeflate_decompress_pipe",
        });
        if (!pipe) {
            device.destroy_shader(compute_shader_);
            compute_shader_ = {};
            device_ = nullptr;
            return std::unexpected(pipe.error());
        }
        compute_pipeline_ = *pipe;
    }
    return {};
}

void GpuGDeflateDecompressor::shutdown() {
    if (!device_) return;
    if (compute_pipeline_.is_valid()) {
        device_->destroy_compute_pipeline(compute_pipeline_);
        compute_pipeline_ = {};
    }
    if (compute_shader_.is_valid()) {
        device_->destroy_shader(compute_shader_);
        compute_shader_ = {};
    }
    device_ = nullptr;
}

bool GpuGDeflateDecompressor::hardware_nv_supported() const noexcept {
    return device_ != nullptr && device_->capabilities().memory_decompression_gdeflate_supported;
}

Result<GDeflateGpuBufferBatch> GpuGDeflateDecompressor::decompress_batch_to_gpu(
    std::span<const GDeflateBatchItem> items,
    GpuDecompressBackend backend) {
    const auto t_start = std::chrono::steady_clock::now();

    if (!device_) {
        return make_error(ErrorCode::InvalidArgument, "GpuGDeflateDecompressor is not initialized.");
    }
    if (items.empty()) {
        return make_error(ErrorCode::InvalidArgument, "GDeflate batch must contain at least one item.");
    }

    GpuDecompressBackend chosen = backend;
    if (chosen == GpuDecompressBackend::Auto) {
        chosen = hardware_nv_supported() ? GpuDecompressBackend::HardwareNv
                                         : GpuDecompressBackend::ComputeFallback;
    }
    if (chosen == GpuDecompressBackend::HardwareNv && !hardware_nv_supported()) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "VK_NV_memory_decompression (GDeflate 1.0) is not supported on this GPU.");
    }
    if (chosen == GpuDecompressBackend::ComputeFallback && !compute_pipeline_.is_valid()) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "GDeflate compute fallback pipeline was not initialized with SPIR-V.");
    }

    struct PendingTile {
        const u8* src_ptr = nullptr;
        u32 compressed_size = 0;
        u64 dst_offset = 0;
        u32 uncompressed_size = 0;
    };

    std::vector<u64> item_offsets;
    std::vector<u64> item_sizes;
    item_offsets.reserve(items.size());
    item_sizes.reserve(items.size());

    std::vector<PendingTile> tiles;
    u64 dst_cursor = 0;

    for (usize i = 0; i < items.size(); ++i) {
        auto parsed = gdeflate_parse_tiles(items[i].compressed_blob);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        if (items[i].uncompressed_size != 0 && parsed->uncompressed_size != items[i].uncompressed_size) {
            return make_error(ErrorCode::ParseError,
                              "GDeflate batch item uncompressed size mismatch at index " + std::to_string(i));
        }

        const u64 item_out_off = align_up(dst_cursor, kGpuOutputAlign);
        item_offsets.push_back(item_out_off);
        item_sizes.push_back(parsed->uncompressed_size);
        dst_cursor = item_out_off + align_up(parsed->uncompressed_size, 4ull);

        for (const auto& t : parsed->tiles) {
            tiles.push_back(PendingTile{
                .src_ptr = items[i].compressed_blob.data() + t.compressed_offset,
                .compressed_size = t.compressed_size,
                .dst_offset = item_out_off + t.uncompressed_offset,
                .uncompressed_size = t.uncompressed_size,
            });
        }
    }

    if (tiles.empty()) {
        return make_error(ErrorCode::InvalidArgument, "GDeflate batch has zero tiles.");
    }

    // Sort all tiles across the batched assets by compressed size descending (LPT scheduling)
    // so large tiles start first and small assets fill tail occupancy in a single dispatch.
    std::stable_sort(tiles.begin(), tiles.end(), [](const PendingTile& a, const PendingTile& b) {
        return a.compressed_size > b.compressed_size;
    });

    // Pack all compressed tiles into one aligned upload buffer (+16 bytes tail guard for 32-bit loads).
    u64 src_total = 0;
    std::vector<u64> tile_src_offsets(tiles.size(), 0ull);
    for (usize i = 0; i < tiles.size(); ++i) {
        src_total = align_up(src_total, kGpuTileAlign);
        tile_src_offsets[i] = src_total;
        src_total += tiles[i].compressed_size;
    }
    const u64 src_buffer_bytes = align_up(src_total + 16ull, 16ull);
    const u64 dst_buffer_bytes = std::max<u64>(align_up(dst_cursor, 16ull), 16ull);

    if (chosen == GpuDecompressBackend::ComputeFallback &&
        (src_buffer_bytes > 0xFFFFFFFFull || dst_buffer_bytes > 0xFFFFFFFFull)) {
        return make_error(ErrorCode::InvalidArgument,
                          "GDeflate compute batch exceeds 32-bit ByteAddressBuffer offset range (4 GiB).");
    }

    std::vector<u8> packed_src(static_cast<usize>(src_buffer_bytes), 0u);
    for (usize i = 0; i < tiles.size(); ++i) {
        std::memcpy(packed_src.data() + tile_src_offsets[i], tiles[i].src_ptr, tiles[i].compressed_size);
    }

    const auto t_upload0 = std::chrono::steady_clock::now();
    auto src_buf_res = device_->create_buffer(rhi::BufferDesc{
        .size_bytes = src_buffer_bytes,
        .storage_buffer = true,
        .debug_name = "vfs_gdeflate_src",
    });
    if (!src_buf_res) return std::unexpected(src_buf_res.error());
    ScopedBuffer src_buf{device_, *src_buf_res};

    auto dst_buf_res = device_->create_buffer(rhi::BufferDesc{
        .size_bytes = dst_buffer_bytes,
        .storage_buffer = true,
        .debug_name = "vfs_gdeflate_dst",
    });
    if (!dst_buf_res) return std::unexpected(dst_buf_res.error());
    ScopedBuffer dst_buf{device_, *dst_buf_res};

    if (auto up = device_->upload_buffer(src_buf.handle, packed_src, 0); !up) {
        return std::unexpected(up.error());
    }

    ScopedBuffer job_buf{device_, {}};
    if (chosen == GpuDecompressBackend::ComputeFallback) {
        std::vector<TileJobGpu> jobs;
        jobs.reserve(tiles.size());
        for (usize i = 0; i < tiles.size(); ++i) {
            jobs.push_back(TileJobGpu{
                .in_pos = static_cast<u32>(tile_src_offsets[i]),
                .in_size = tiles[i].compressed_size,
                .out_pos = static_cast<u32>(tiles[i].dst_offset),
                .out_size = tiles[i].uncompressed_size,
            });
        }
        const u64 job_bytes = static_cast<u64>(jobs.size()) * sizeof(TileJobGpu);
        auto jb = device_->create_buffer(rhi::BufferDesc{
            .size_bytes = job_bytes,
            .storage_buffer = true,
            .debug_name = "vfs_gdeflate_jobs",
        });
        if (!jb) return std::unexpected(jb.error());
        job_buf.handle = *jb;
        const std::span<const u8> job_span(reinterpret_cast<const u8*>(jobs.data()), static_cast<usize>(job_bytes));
        if (auto up = device_->upload_buffer(job_buf.handle, job_span, 0); !up) {
            return std::unexpected(up.error());
        }
    }
    const f64 upload_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_upload0).count();

    auto cmd_res = device_->create_command_list();
    if (!cmd_res) return std::unexpected(cmd_res.error());
    auto& cmd = **cmd_res;

    const std::string_view pass_name =
        (chosen == GpuDecompressBackend::HardwareNv) ? "gdeflate_hw_nv" : "gdeflate_compute";

    cmd.begin();
    if (chosen == GpuDecompressBackend::HardwareNv) {
        std::vector<rhi::MemoryDecompressRegion> regions;
        regions.reserve(tiles.size());
        for (usize i = 0; i < tiles.size(); ++i) {
            regions.push_back(rhi::MemoryDecompressRegion{
                .src_buffer = src_buf.handle,
                .src_offset_bytes = tile_src_offsets[i],
                .compressed_size_bytes = tiles[i].compressed_size,
                .dst_buffer = dst_buf.handle,
                .dst_offset_bytes = tiles[i].dst_offset,
                .decompressed_size_bytes = tiles[i].uncompressed_size,
            });
        }
        cmd.decompress_memory_gdeflate(regions, pass_name);
    } else {
        cmd.set_compute_pipeline(compute_pipeline_);
        cmd.set_storage_buffer(0, 0, src_buf.handle, 0, src_buffer_bytes);
        cmd.set_storage_buffer(0, 1, job_buf.handle, 0, static_cast<u64>(tiles.size()) * sizeof(TileJobGpu));
        cmd.set_storage_buffer(0, 2, dst_buf.handle, 0, dst_buffer_bytes);
        cmd.dispatch(static_cast<u32>(tiles.size()), 1u, 1u, pass_name);
    }
    cmd.end();

    if (auto sub = device_->submit(cmd); !sub) {
        return std::unexpected(sub.error());
    }

    f64 gpu_ms = 0.0;
    for (const auto& timing : device_->last_pass_timings()) {
        if (timing.pass_name == pass_name) {
            gpu_ms += timing.gpu_time_ms;
        }
    }

    const f64 total_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_start).count();

    return GDeflateGpuBufferBatch{
        .output_buffer = dst_buf.release(),
        .item_offsets = std::move(item_offsets),
        .item_sizes = std::move(item_sizes),
        .backend_used = chosen,
        .item_count = static_cast<u32>(items.size()),
        .tile_count = static_cast<u32>(tiles.size()),
        .dispatch_count = 1u,
        .sorted_descending = true,
        .upload_ms = upload_ms,
        .gpu_decompress_ms = gpu_ms,
        .total_ms = total_ms,
    };
}

Result<GDeflateCpuBatchResult> GpuGDeflateDecompressor::decompress_batch_to_cpu(
    std::span<const GDeflateBatchItem> items,
    GpuDecompressBackend backend) {
    const auto t_start = std::chrono::steady_clock::now();

    auto gpu_res = decompress_batch_to_gpu(items, backend);
    if (!gpu_res) {
        return std::unexpected(gpu_res.error());
    }
    ScopedBuffer dst_buf{device_, gpu_res->output_buffer};

    u64 total_out_bytes = 0;
    if (!gpu_res->item_offsets.empty()) {
        total_out_bytes = align_up(gpu_res->item_offsets.back() + gpu_res->item_sizes.back(), 16ull);
    }
    total_out_bytes = std::max<u64>(total_out_bytes, 16ull);

    const auto t_rb0 = std::chrono::steady_clock::now();
    auto stage_res = device_->create_buffer(rhi::BufferDesc{
        .size_bytes = total_out_bytes,
        .cpu_readable = true,
        .debug_name = "vfs_gdeflate_readback",
    });
    if (!stage_res) return std::unexpected(stage_res.error());
    ScopedBuffer stage_buf{device_, *stage_res};

    auto cmd_res = device_->create_command_list();
    if (!cmd_res) return std::unexpected(cmd_res.error());
    auto& cmd = **cmd_res;
    cmd.begin();
    cmd.copy_buffer(dst_buf.handle, stage_buf.handle, total_out_bytes, 0, 0);
    cmd.end();
    if (auto sub = device_->submit(cmd); !sub) {
        return std::unexpected(sub.error());
    }

    std::vector<u8> flat_out(static_cast<usize>(total_out_bytes), 0u);
    auto rb = device_->read_buffer(stage_buf.handle, flat_out);
    if (!rb) return std::unexpected(rb.error());
    if (!*rb) {
        return make_error(ErrorCode::RhiError, "GDeflate readback buffer not ready after synchronous submit.");
    }
    const f64 readback_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_rb0).count();

    std::vector<std::vector<u8>> outputs;
    outputs.reserve(items.size());
    for (usize i = 0; i < items.size(); ++i) {
        const usize off = static_cast<usize>(gpu_res->item_offsets[i]);
        const usize sz = static_cast<usize>(gpu_res->item_sizes[i]);
        outputs.emplace_back(flat_out.begin() + static_cast<std::ptrdiff_t>(off),
                             flat_out.begin() + static_cast<std::ptrdiff_t>(off + sz));
    }

    const f64 total_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t_start).count();

    return GDeflateCpuBatchResult{
        .outputs = std::move(outputs),
        .backend_used = gpu_res->backend_used,
        .item_count = gpu_res->item_count,
        .tile_count = gpu_res->tile_count,
        .dispatch_count = gpu_res->dispatch_count,
        .sorted_descending = gpu_res->sorted_descending,
        .upload_ms = gpu_res->upload_ms,
        .gpu_decompress_ms = gpu_res->gpu_decompress_ms,
        .readback_ms = readback_ms,
        .total_ms = total_ms,
    };
}

} // namespace yr::vfs
