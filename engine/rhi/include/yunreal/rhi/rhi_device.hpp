#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace yr::rhi {

/// False for a minimized window (0 in any axis): Vulkan forbids a 0x0 swapchain, so the RHI skips
/// (re)creation and frames until the size is back.
[[nodiscard]] constexpr bool swapchain_extent_drawable(UVec2 fb) noexcept {
    return fb.x > 0u && fb.y > 0u;
}

/// Swapchain (re)creation needs a drawable window and a successfully queried, non-empty surface
/// extent. Anything else (minimizing, failed capability query) skips creation; the next
/// begin_swapchain_frame retries.
[[nodiscard]] constexpr bool swapchain_create_allowed(UVec2 window_fb, bool surface_caps_ok,
                                                      UVec2 surface_extent) noexcept {
    return swapchain_extent_drawable(window_fb) && surface_caps_ok && swapchain_extent_drawable(surface_extent);
}

/// Phase G4-b: what to collect for a device loss. Off changes nothing in rendering.
enum class GpuDiagnostics : u8 {
    Off,
    Markers,    ///< shipping: command markers, device fault, address binding report, bundle
    CrashLayer, ///< dev/QA: Markers + VK_LAYER_LUNARG_crash_diagnostic
};

struct RhiDeviceDesc {
    BackendKind backend = BackendKind::Vulkan;
    bool headless = false;
    bool enable_validation = true;
    bool enable_gpu_timestamps = true;
    bool prefer_mesh_shaders = true;
    bool prefer_ray_query = true; ///< false = as a GPU without the RT extensions (--force-no-rt)
    bool allow_emulated_ray_query = false; ///< keep ray query on adapters that emulate it (is_emulated_ray_tracing)
    bool prefer_bc_compression = true; ///< false leaves textureCompressionBC off (tests the fallback)
    bool prefer_memory_decompression = true; ///< Phase G4-a: enable VK_NV_memory_decompression when supported
    platform::IWindow* window = nullptr;
    /// Phase B2: folder of the persistent Vulkan pipeline cache (one file per adapter). Empty =
    /// no disk cache (the driver's own shader cache still applies).
    std::filesystem::path pipeline_cache_dir;
    /// Item 236: also record every compute pipeline (SPIR-V + bindings) next to the pipeline cache, so
    /// prewarm_compute_pipelines() can rebuild them on a worker. No effect without pipeline_cache_dir.
    bool compute_pipeline_journal = false;
    /// Phase G4-b. The environment variable YR_GPU_DIAG (1|markers|cdl) turns it on for any app.
    GpuDiagnostics gpu_diagnostics = GpuDiagnostics::Off;
    /// Where bundles go; empty = YR_CRASH_DIR, else %LOCALAPPDATA%\YunReal\crash. A non-empty
    /// folder (or YR_CRASH_DIR) also turns on CPU minidumps with diagnostics off.
    std::filesystem::path crash_dir;
};

/// Result of IRhiDevice::prewarm_compute_pipelines.
struct ComputePrewarmReport {
    bool enabled = false; ///< RhiDeviceDesc::compute_pipeline_journal with a cache folder
    u32 recipes = 0;      ///< read from the journal
    u32 created = 0;      ///< compiled into the pipeline cache now
    u32 ray_tracing = 0;  ///< of `created`: pipelines that trace rays (acceleration structure binding)
    u32 skipped = 0;      ///< already created this session, or ray query is unsupported
    u32 failed = 0;
    f64 ms = 0.0;
};

/// One shader module to swap (Phase G2-b hot reload).
struct ShaderReplacement {
    std::vector<u8> old_spirv;
    std::vector<u8> new_spirv;
};

/// Rebuilt shader modules and pipelines waiting to go live (IRhiDevice::prepare_shader_swap).
class IShaderSwap {
public:
    virtual ~IShaderSwap() = default;
    /// Frame thread, between frames: waits for the GPU, then puts everything into the existing
    /// handles. Returns the number of pipelines replaced.
    [[nodiscard]] virtual Result<u32> commit() = 0;
};

/// Thin RHI device interface (implemented over NVIDIA NVRHI + vk-bootstrap in Phase 1).
class IRhiDevice {
public:
    virtual ~IRhiDevice() = default;

    [[nodiscard]] virtual const DeviceCapabilities& capabilities() const noexcept = 0;
    [[nodiscard]] virtual Result<TextureHandle> create_texture(const TextureDesc& desc) = 0;
    [[nodiscard]] virtual Result<BufferHandle> create_buffer(const BufferDesc& desc) = 0;
    [[nodiscard]] virtual Result<ShaderHandle> create_shader(const ShaderDesc& desc) = 0;
    [[nodiscard]] virtual Result<PipelineHandle> create_graphics_pipeline(
        const GraphicsPipelineDesc& desc) = 0;
    /// Phase G2-b: builds, next to the running ones, new modules for every shader whose SPIR-V equals
    /// an `old_spirv` and every pipeline that uses one. Callable from a worker thread while the frame
    /// thread renders. All or nothing: on any error (pipeline creation or a new validation error)
    /// nothing changes. The device must outlive the result.
    [[nodiscard]] virtual Result<std::unique_ptr<IShaderSwap>> prepare_shader_swap(
        std::span<const ShaderReplacement> /*replacements*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Shader replacement is not supported.");
    }
    [[nodiscard]] virtual Result<SamplerHandle> create_sampler(const SamplerDesc& desc) = 0;
    [[nodiscard]] virtual Result<ComputePipelineHandle> create_compute_pipeline(
        const ComputePipelineDesc& desc) = 0;
    /// Fails with ErrorCode::UnsupportedFeature when mesh_shaders_supported is false (default impl).
    [[nodiscard]] virtual Result<MeshletPipelineHandle> create_meshlet_pipeline(
        const MeshletPipelineDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Mesh shaders are not supported.");
    }
    /// Fail with ErrorCode::UnsupportedFeature when ray_query_supported is false.
    [[nodiscard]] virtual Result<AccelStructHandle> create_bottom_level_as(const BlasDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }
    [[nodiscard]] virtual Result<AccelStructHandle> create_top_level_as(const TlasDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }

    /// Phase G4-b: shader-visible address of a buffer (0 if unknown).
    [[nodiscard]] virtual u64 buffer_device_address(BufferHandle) const noexcept { return 0; }

    virtual void destroy_texture(TextureHandle handle) = 0;
    virtual void destroy_buffer(BufferHandle handle) = 0;
    virtual void destroy_shader(ShaderHandle handle) = 0;
    virtual void destroy_pipeline(PipelineHandle handle) = 0;
    virtual void destroy_sampler(SamplerHandle handle) = 0;
    virtual void destroy_compute_pipeline(ComputePipelineHandle handle) = 0;
    virtual void destroy_meshlet_pipeline(MeshletPipelineHandle /*handle*/) {}
    virtual void destroy_accel_struct(AccelStructHandle /*handle*/) {}

    [[nodiscard]] virtual Result<void> upload_buffer(BufferHandle handle,
                                                     std::span<const u8> data,
                                                     u64 dst_offset_bytes = 0) = 0;
    /// Uploads one mip level (tightly packed rows of max(1, width >> mip_level) texels).
    [[nodiscard]] virtual Result<void> upload_texture(TextureHandle handle,
                                                      std::span<const u8> rgba_data,
                                                      u32 mip_level = 0) = 0;
    /// Uploads one mip level of one array slice (Texture2DArray layer, cube face); same packing as
    /// upload_texture. Backends without slice uploads report ErrorCode::UnsupportedFeature.
    [[nodiscard]] virtual Result<void> upload_texture_slice(TextureHandle /*handle*/,
                                                            std::span<const u8> /*data*/,
                                                            u32 /*mip_level*/,
                                                            u32 /*array_slice*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Texture slice upload is not supported.");
    }

    [[nodiscard]] virtual Result<std::unique_ptr<IRhiCommandList>> create_command_list() = 0;
    /// Submits and waits until this submission's GPU work has completed.
    [[nodiscard]] virtual Result<void> submit(IRhiCommandList& cmd_list) = 0;
    /// Submits and returns immediately (frames in flight). Later submissions are ordered after
    /// it on the GPU; pace with wait_for_submission(last_submission_id()).
    [[nodiscard]] virtual Result<void> submit_async(IRhiCommandList& cmd_list) {
        return submit(cmd_list);
    }

    /// Windowed swapchain hooks (returns active backbuffer TextureHandle). A minimized window
    /// (framebuffer or surface extent 0 in any axis, see swapchain_extent_drawable) makes begin_swapchain_frame
    /// fail softly without touching Vulkan; the swapchain is recreated once it is restored.
    [[nodiscard]] virtual Result<TextureHandle> begin_swapchain_frame() = 0;
    [[nodiscard]] virtual Result<void> present_swapchain() = 0;
    /// Actual back-buffer format (BGRA8 preferred, RGBA8 fallback); Unknown without a swapchain.
    [[nodiscard]] virtual Format swapchain_format() const noexcept {
        return Format::Unknown;
    }
    /// VSync on = FIFO; off = IMMEDIATE, else MAILBOX, else FIFO. Takes effect at the next
    /// begin_swapchain_frame (the swapchain is recreated). Default: no-op (headless, mocks).
    virtual void set_vsync(bool enabled) { (void)enabled; }

    /// Width/height of mip 0 ({0, 0} for an invalid handle).
    [[nodiscard]] virtual UVec2 texture_extent(TextureHandle /*handle*/) const noexcept {
        return UVec2(0u);
    }

    /// Format the texture was created with (Unknown for an invalid handle).
    [[nodiscard]] virtual Format texture_format(TextureHandle /*handle*/) const noexcept {
        return Format::Unknown;
    }

    /// GPU memory the driver requires for the texture, all mips (0 for an invalid handle).
    [[nodiscard]] virtual u64 texture_memory_bytes(TextureHandle /*handle*/) const noexcept {
        return 0;
    }

    /// Reads back an RGBA8/RGBA16F texture to CPU memory for headless AOV capture.
    [[nodiscard]] virtual Result<std::vector<u8>> readback_texture(TextureHandle handle) = 0;

    /// Non-blocking read of a cpu_readable buffer written by copy_buffer: copies min(out.size(),
    /// buffer size) bytes and returns true once the submission holding its latest copy_buffer has
    /// completed; returns false without waiting while that copy is in flight (or none was recorded).
    /// Callers ring several staging buffers so a slot from frames ago is ready (no wait_idle).
    [[nodiscard]] virtual Result<bool> read_buffer(BufferHandle /*handle*/, std::span<u8> /*out*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Buffer readback is not supported.");
    }
    /// Texture2DArray slice limit (Vulkan maxImageArrayLayers, guaranteed >= 256).
    [[nodiscard]] virtual u32 max_texture_array_layers() const noexcept {
        return 256;
    }

    /// Pass timings of the most recent submission (waits for it if it was submit_async()).
    [[nodiscard]] virtual std::vector<GpuPassTiming> last_pass_timings() const = 0;
    [[nodiscard]] virtual u32 validation_error_count() const noexcept = 0;
    /// True only when VK_LAYER_KHRONOS_validation was found and enabled. Validation requested
    /// without the layer installed / on the loader path runs without it (a warning is logged), so
    /// validation_error_count() == 0 then proves nothing.
    [[nodiscard]] virtual bool validation_layer_active() const noexcept {
        return false;
    }
    /// Live RHI objects + device-local VRAM usage/budget (see RhiResourceStats).
    [[nodiscard]] virtual RhiResourceStats resource_stats() const {
        return {};
    }
    /// Phase B2: cumulative pipeline creations (atomic reads, cheap enough for every frame).
    [[nodiscard]] virtual PipelineCreateCounters pipeline_create_counters() const noexcept {
        return {};
    }
    /// Phase B2: writes the pipeline cache to RhiDeviceDesc::pipeline_cache_dir (atomic replace).
    /// Returns the bytes written, 0 when the disk cache is off. Also done at device destruction.
    [[nodiscard]] virtual Result<u64> save_pipeline_cache() {
        return u64{0};
    }
    /// Item 236: compiles the journaled compute / ray query pipelines of earlier runs into the pipeline
    /// cache. Callable from a worker thread while the render thread records and submits; `cancel`
    /// (optional) stops it between two pipelines. The device must outlive the call.
    [[nodiscard]] virtual Result<ComputePrewarmReport> prewarm_compute_pipelines(
        const std::atomic<bool>* /*cancel*/ = nullptr) {
        return ComputePrewarmReport{};
    }
    /// Monotonic count of GPU-completed submissions (lags submit() while work is in flight).
    [[nodiscard]] virtual u64 completed_submission_count() const noexcept {
        return 0;
    }
    virtual void wait_idle() = 0;

    // ---- Frames in flight: submit() returns immediately; pace with these. ----
    /// Id of the most recent submit() (0 before the first); ids are monotonic.
    [[nodiscard]] virtual u64 last_submission_id() const noexcept {
        return 0;
    }
    /// Item 236: current counter of the graphics queue's timeline semaphore. Every submission id <= it
    /// has completed. Never blocks and, unlike completed_submission_count(), is always live: use it
    /// for destruction, not for recycling memory a list being recorded may read.
    [[nodiscard]] virtual u64 timeline_completed_value() const noexcept {
        return last_submission_id();
    }
    /// Blocks the CPU until GPU work up to `submission_id` has completed.
    virtual void wait_for_submission(u64 /*submission_id*/) {}
    /// Waits for `up_to_submission_id`, then returns (and forgets) the pass timings of every
    /// submission <= that id not yet taken, in submission order.
    [[nodiscard]] virtual std::vector<GpuPassTiming> take_pass_timings(u64 /*up_to_submission_id*/) {
        return {};
    }
    /// Item 214: native Vulkan handles for third-party renderers (all zero when unavailable).
    [[nodiscard]] virtual NativeVulkanDevice native_vulkan() const noexcept {
        return {};
    }
};

/// Creates a graphics device (headless or windowed) via the configured RHI backend.
[[nodiscard]] Result<std::unique_ptr<IRhiDevice>> create_rhi_device(const RhiDeviceDesc& desc);

} // namespace yr::rhi
