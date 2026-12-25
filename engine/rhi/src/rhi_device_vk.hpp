#pragma once

#include "yunreal/rhi/rhi_device.hpp"
#include "rhi_format_utils.hpp"
#include "rhi_compute_journal_vk.hpp"
#include "rhi_gpu_diag_vk.hpp"
#include "rhi_resource_pool.hpp"

#include <nvrhi/nvrhi.h>
#include <nvrhi/vulkan.h>
#include <VkBootstrap.h>

#include <atomic>
#include <chrono>
#include <filesystem>

// Vulkan Win32 headers pull in Windows GDI macros (e.g., DeviceCapabilities -> DeviceCapabilitiesA).
#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif
#ifdef MemoryBarrier
#undef MemoryBarrier
#endif
#ifdef CreateWindow
#undef CreateWindow
#endif
#ifdef ERROR
#undef ERROR
#endif
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif

#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace yr::rhi {

struct InternalTexture {
    nvrhi::TextureHandle texture;
    TextureDesc desc;
    nvrhi::ResourceStates initial_state = nvrhi::ResourceStates::Common;
    u64 memory_bytes = 0; ///< vkGetImageMemoryRequirements size
};

struct InternalBuffer {
    nvrhi::BufferHandle buffer;
    BufferDesc desc;
    /// Uniform buffers only: CPU copy of every upload_buffer write. Constant buffer bindings of
    /// volatile layouts copy their bound range from here into a volatile constant buffer when the
    /// command list is encoded (submit), which is when the GPU copy would also be current.
    std::shared_ptr<std::vector<u8>> cpu_shadow;
    u64 last_copy_submission = 0; ///< submission of the latest copy_buffer into it (read_buffer)
};

struct InternalShader {
    nvrhi::ShaderHandle shader;
    ShaderDesc desc;
    bool orthographic_resolved = false;    ///< desc.orthographic was asked
    nvrhi::ShaderHandle orthographic;      ///< null: no variant, the normal module is used
};

struct BindingSetLayoutInfo {
    u32 set = 0;
    nvrhi::BindingLayoutHandle layout;
    std::vector<ResourceBindingDesc> items;
    /// Constant buffers of this layout are volatile (dynamic offsets): the binding set holds a
    /// per-slot volatile buffer instead of (buffer, offset), so per-draw UBO ring offsets do not
    /// enter the binding set key.
    bool volatile_cbs = false;
};

inline constexpr usize kTwinWireframe = 1;
inline constexpr usize kTwinOrthographic = 2;

struct InternalPipeline {
    nvrhi::GraphicsPipelineHandle pipeline;
    std::vector<BindingSetLayoutInfo> binding_layouts;
    GraphicsPipelineDesc desc;
    /// Built on first use, dropped with the pipeline; index = kTwinWireframe | kTwinOrthographic.
    std::array<nvrhi::GraphicsPipelineHandle, 4> twins;
};

struct InternalSampler {
    nvrhi::SamplerHandle sampler;
    SamplerDesc desc;
};

struct InternalComputePipeline {
    nvrhi::ComputePipelineHandle pipeline;
    std::vector<BindingSetLayoutInfo> binding_layouts;
    ComputePipelineDesc desc;
    nvrhi::ComputePipelineHandle orthographic_twin; ///< built on first use, dropped with the pipeline
};

struct InternalMeshletPipeline {
    nvrhi::MeshletPipelineHandle pipeline;
    std::vector<BindingSetLayoutInfo> binding_layouts;
    MeshletPipelineDesc desc;
};

struct InternalAccelStruct {
    nvrhi::rt::AccelStructHandle as;
    bool is_top_level = false;
    BlasDesc blas_desc;
    TlasDesc tlas_desc;
};

/// Builds per-set NVRHI binding layouts from RHI binding descriptions.
/// allow_volatile_cbs: constant buffers become volatile (dynamic offsets, kept out of binding set
/// keys). Compute pipelines pass false: on NVIDIA 621.40 the GTAO compute shader produced 1-2 LSB
/// different results with dynamic UBOs although the bytes were identical (G09 B2 12-view check).
[[nodiscard]] Result<std::vector<BindingSetLayoutInfo>> build_binding_layouts(
    nvrhi::IDevice* nvrhi_device, const std::vector<ResourceBindingDesc>& bindings,
    bool allow_volatile_cbs);

class RhiCommandListVk;

class RhiDeviceVk final : public IRhiDevice {
public:
    explicit RhiDeviceVk(RhiDeviceDesc desc);
    ~RhiDeviceVk() override;

    /// NVRHI lists are only open inside encode_to_nvrhi, so an idle one is safe to reuse even
    /// while its last submission is still executing (chunks are versioned by submission).
    void recycle_command_list(nvrhi::CommandListHandle list);

    RhiDeviceVk(const RhiDeviceVk&) = delete;
    RhiDeviceVk& operator=(const RhiDeviceVk&) = delete;
    RhiDeviceVk(RhiDeviceVk&&) = delete;
    RhiDeviceVk& operator=(RhiDeviceVk&&) = delete;

    [[nodiscard]] Result<void> initialize();

    [[nodiscard]] const DeviceCapabilities& capabilities() const noexcept override {
        return caps_;
    }

    [[nodiscard]] Result<TextureHandle> create_texture(const TextureDesc& desc) override;
    [[nodiscard]] Result<BufferHandle> create_buffer(const BufferDesc& desc) override;
    [[nodiscard]] Result<ShaderHandle> create_shader(const ShaderDesc& desc) override;
    [[nodiscard]] Result<std::unique_ptr<IShaderSwap>> prepare_shader_swap(
        std::span<const ShaderReplacement> replacements) override;
    [[nodiscard]] Result<PipelineHandle> create_graphics_pipeline(
        const GraphicsPipelineDesc& desc) override;
    [[nodiscard]] Result<SamplerHandle> create_sampler(const SamplerDesc& desc) override;
    [[nodiscard]] Result<ComputePipelineHandle> create_compute_pipeline(
        const ComputePipelineDesc& desc) override;

    [[nodiscard]] Result<MeshletPipelineHandle> create_meshlet_pipeline(
        const MeshletPipelineDesc& desc) override;
    [[nodiscard]] Result<AccelStructHandle> create_bottom_level_as(const BlasDesc& desc) override;
    [[nodiscard]] Result<AccelStructHandle> create_top_level_as(const TlasDesc& desc) override;

    void destroy_texture(TextureHandle handle) override;
    void destroy_buffer(BufferHandle handle) override;
    void destroy_shader(ShaderHandle handle) override;
    void destroy_pipeline(PipelineHandle handle) override;
    void destroy_sampler(SamplerHandle handle) override;
    void destroy_compute_pipeline(ComputePipelineHandle handle) override;
    void destroy_meshlet_pipeline(MeshletPipelineHandle handle) override;
    void destroy_accel_struct(AccelStructHandle handle) override;

    [[nodiscard]] Result<void> upload_buffer(BufferHandle handle,
                                             std::span<const u8> data,
                                             u64 dst_offset_bytes = 0) override;
    [[nodiscard]] Result<void> upload_texture(TextureHandle handle,
                                              std::span<const u8> rgba_data,
                                              u32 mip_level = 0) override;
    [[nodiscard]] Result<void> upload_texture_slice(TextureHandle handle,
                                                    std::span<const u8> data,
                                                    u32 mip_level,
                                                    u32 array_slice) override;

    [[nodiscard]] Result<std::unique_ptr<IRhiCommandList>> create_command_list() override;
    [[nodiscard]] Result<void> submit(IRhiCommandList& cmd_list) override;
    [[nodiscard]] Result<void> submit_async(IRhiCommandList& cmd_list) override;

    [[nodiscard]] Result<TextureHandle> begin_swapchain_frame() override;
    [[nodiscard]] Result<void> present_swapchain() override;
    [[nodiscard]] Format swapchain_format() const noexcept override;
    void set_vsync(bool enabled) override {
        present_mode_dirty_ = present_mode_dirty_ || enabled != vsync_;
        vsync_ = enabled;
    }
    [[nodiscard]] u64 texture_memory_bytes(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t != nullptr ? t->memory_bytes : 0u;
    }
    [[nodiscard]] UVec2 texture_extent(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t ? UVec2(t->desc.width, t->desc.height) : UVec2(0u);
    }
    [[nodiscard]] Format texture_format(TextureHandle handle) const noexcept override {
        const auto* t = textures_.get(handle);
        return t ? t->desc.format : Format::Unknown;
    }

    [[nodiscard]] Result<std::vector<u8>> readback_texture(TextureHandle handle) override;
    [[nodiscard]] Result<bool> read_buffer(BufferHandle handle, std::span<u8> out) override;
    [[nodiscard]] u32 max_texture_array_layers() const noexcept override {
        return max_texture_array_layers_;
    }

    [[nodiscard]] std::vector<GpuPassTiming> last_pass_timings() const override;
    [[nodiscard]] u64 last_submission_id() const noexcept override {
        return last_graphics_submission_id_;
    }
    void wait_for_submission(u64 submission_id) override;
    [[nodiscard]] u64 timeline_completed_value() const noexcept override;
    [[nodiscard]] Result<ComputePrewarmReport> prewarm_compute_pipelines(const std::atomic<bool>* cancel) override;
    [[nodiscard]] std::vector<GpuPassTiming> take_pass_timings(u64 up_to_submission_id) override;

    [[nodiscard]] bool validation_layer_active() const noexcept override {
        return validation_layer_active_;
    }
    [[nodiscard]] u32 validation_error_count() const noexcept override {
        return validation_error_count_.load(std::memory_order_relaxed);
    }

    /// Epoch of completed user submissions. Sampled only at submit()/submit_async()/wait_idle(),
    /// never in between: renderers sub-allocate per-epoch upload rings while recording one
    /// command list, and an epoch advancing mid-recording (e.g. when an internal upload or an
    /// older async frame finishes) would let them overwrite data the unsubmitted list reads.
    [[nodiscard]] u64 completed_submission_count() const noexcept override {
        return completed_epoch_;
    }

    void wait_idle() override;

    [[nodiscard]] bool multi_draw_indirect_supported() const noexcept {
        return multi_draw_indirect_supported_;
    }

    [[nodiscard]] PFN_vkCmdDecompressMemoryNV vk_cmd_decompress_memory_nv() const noexcept {
        return vk_cmd_decompress_memory_nv_;
    }

    [[nodiscard]] VkDevice vk_device_handle() const noexcept {
        return vkb_device_.device;
    }

    void increment_validation_errors() noexcept {
        validation_error_count_.fetch_add(1, std::memory_order_relaxed);
    }


    [[nodiscard]] nvrhi::IDevice* nvrhi_device() const noexcept {
        return nvrhi_device_.Get();
    }

    [[nodiscard]] u64 min_ubo_offset_alignment() const noexcept {
        return min_ubo_offset_alignment_;
    }

    [[nodiscard]] const InternalTexture* get_texture(TextureHandle handle) const noexcept {
        return textures_.get(handle);
    }

    [[nodiscard]] const InternalBuffer* get_buffer(BufferHandle handle) const noexcept {
        return buffers_.get(handle);
    }

    [[nodiscard]] const InternalShader* get_shader(ShaderHandle handle) const noexcept {
        return shaders_.get(handle);
    }

    [[nodiscard]] const InternalPipeline* get_pipeline(PipelineHandle handle) const noexcept {
        return pipelines_.get(handle);
    }

    /// The pipeline as a line-fill and / or orthographic twin (IRhiCommandList::set_wireframe_override,
    /// set_orthographic), built on first use; the pipeline itself when nothing differs. Frame thread.
    [[nodiscard]] Result<nvrhi::IGraphicsPipeline*> graphics_twin(PipelineHandle handle, bool wireframe, bool orthographic);
    [[nodiscard]] Result<nvrhi::IComputePipeline*> orthographic_twin(ComputePipelineHandle handle);

    [[nodiscard]] const InternalSampler* get_sampler(SamplerHandle handle) const noexcept {
        return samplers_.get(handle);
    }

    [[nodiscard]] const InternalComputePipeline* get_compute_pipeline(
        ComputePipelineHandle handle) const noexcept {
        return compute_pipelines_.get(handle);
    }

    [[nodiscard]] const InternalMeshletPipeline* get_meshlet_pipeline(
        MeshletPipelineHandle handle) const noexcept {
        return meshlet_pipelines_.get(handle);
    }

    [[nodiscard]] const InternalAccelStruct* get_accel_struct(AccelStructHandle handle) const noexcept {
        return accel_structs_.get(handle);
    }

    /// Converts RHI BLAS geometries to NVRHI descs (buffers must outlive the returned descs).
    [[nodiscard]] Result<std::vector<nvrhi::rt::GeometryDesc>> make_blas_geometries(
        const BlasDesc& desc) const;

    [[nodiscard]] NativeVulkanDevice native_vulkan() const noexcept override;
    [[nodiscard]] u64 buffer_device_address(BufferHandle handle) const noexcept override {
        const auto* b = buffers_.get(handle);
        return b != nullptr ? b->buffer->getGpuVirtualAddress() : 0u;
    }

    /// Phase G4-b: null unless GPU diagnostics are on.
    [[nodiscard]] GpuDiag* gpu_diag() const noexcept { return gpu_diag_.get(); }

    [[nodiscard]] nvrhi::TimerQueryHandle create_timer_query() {
        if (!desc_.enable_gpu_timestamps || !nvrhi_device_) {
            return nullptr;
        }
        return nvrhi_device_->createTimerQuery();
    }

    [[nodiscard]] bool poll_timer_query(nvrhi::ITimerQuery* query) {
        if (!query || !nvrhi_device_) {
            return false;
        }
        return nvrhi_device_->pollTimerQuery(query);
    }

    [[nodiscard]] f64 get_timer_query_time_ms(nvrhi::ITimerQuery* query) {
        if (!query || !nvrhi_device_) {
            return 0.0;
        }
        return static_cast<f64>(nvrhi_device_->getTimerQueryTime(query)) * 1000.0;
    }

private:
    class NvrhiMessageCallback final : public nvrhi::IMessageCallback {
    public:
        explicit NvrhiMessageCallback(RhiDeviceVk& device) noexcept
            : device_(device) {
        }

        void message(nvrhi::MessageSeverity severity, const char* message_text) override;

    private:
        RhiDeviceVk& device_;
    };

    [[nodiscard]] Result<void> submit_command_list(RhiCommandListVk& cmd_list,
                                                     bool internal_upload);
    [[nodiscard]] Result<void> submit_impl(RhiCommandListVk& cmd_list);

public:
    /// ECR-R01 (rhi_device_fault_vk.cpp): acceleration structure address book for fault reports.
    void note_accel_struct(const nvrhi::rt::IAccelStruct& as, bool top_level, std::string_view name);
    void note_accel_struct_destroyed(u64 address);
    /// Logs (once) that the device was lost at `where`, with the VK_EXT_device_fault report.
    void report_device_lost(std::string_view where) noexcept;

private:
    [[nodiscard]] std::string describe_device_fault();
    struct AccelRange {
        u64 address = 0;
        std::string name;
        bool top_level = false;
        u64 destroyed_after_submission = 0; ///< 0 = live
    };
    std::mutex accel_range_mutex_;
    std::vector<AccelRange> accel_ranges_;
    usize destroyed_accel_ranges_ = 0;
    bool device_fault_supported_ = false;
    bool device_lost_reported_ = false;
    std::unique_ptr<GpuDiag> gpu_diag_;
    std::vector<FaultAddress> fault_addresses_; ///< filled by describe_device_fault
    std::string fault_vendor_binary_;
    [[nodiscard]] bool wait_idle_checked();
    [[nodiscard]] Result<void> create_swapchain_resources();
    void destroy_swapchain_resources();

    RhiDeviceDesc desc_;
    DeviceCapabilities caps_{};
    u64 min_ubo_offset_alignment_ = 256;
    u32 max_texture_array_layers_ = 256;
    u64 max_constant_buffer_range_ = 65536;
    bool multi_draw_indirect_supported_ = false;
    PFN_vkCmdDecompressMemoryNV vk_cmd_decompress_memory_nv_ = nullptr;
    std::atomic<u32> validation_error_count_{0};
    bool validation_layer_active_ = false;

    vkb::Instance vkb_instance_{};
    VkPhysicalDevice vk_physical_device_ = VK_NULL_HANDLE;
    vkb::Device vkb_device_{};
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    u32 graphics_queue_index_ = 0;
    VkQueue present_queue_ = VK_NULL_HANDLE;
    u32 present_queue_index_ = 0;
    VkSurfaceKHR vk_surface_ = VK_NULL_HANDLE;
    vkb::Swapchain vkb_swapchain_{};
    std::vector<TextureHandle> swapchain_textures_;

    struct SwapchainAcquireSync {
        VkSemaphore semaphore = VK_NULL_HANDLE;
        u64 submission_id = 0;
    };
    std::vector<SwapchainAcquireSync> acquire_semaphores_;
    std::vector<VkSemaphore> render_finished_semaphores_;
    std::vector<VkImage> swapchain_vk_images_;
    std::vector<bool> swapchain_image_initialized_;
    nvrhi::CommandListHandle swapchain_present_cmd_;
    u64 last_graphics_submission_id_ = 0;
    u32 current_swapchain_index_ = 0;
    u32 acquire_sync_cursor_ = 0;
    u32 last_acquire_sync_index_ = 0;
    bool swapchain_frame_active_ = false;
    bool swapchain_suboptimal_ = false;
    bool vsync_ = true;
    bool present_mode_dirty_ = false; ///< set_vsync changed the mode: recreate on next acquire

    std::unique_ptr<NvrhiMessageCallback> message_callback_;
    nvrhi::vulkan::DeviceHandle vk_nvrhi_device_;
    nvrhi::DeviceHandle nvrhi_device_;

    ResourcePool<TextureTag, InternalTexture> textures_;
    ResourcePool<BufferTag, InternalBuffer> buffers_;
    ResourcePool<ShaderTag, InternalShader> shaders_;
    ResourcePool<PipelineTag, InternalPipeline> pipelines_;
    ResourcePool<SamplerTag, InternalSampler> samplers_;
    ResourcePool<ComputePipelineTag, InternalComputePipeline> compute_pipelines_;
    ResourcePool<MeshletPipelineTag, InternalMeshletPipeline> meshlet_pipelines_;
    ResourcePool<AccelStructTag, InternalAccelStruct> accel_structs_;

    /// Timer queries of a submitted command list, resolved once that submission completes.
    struct SubmissionTimers {
        u64 submission_id = 0;
        std::vector<GpuPassTiming> timings; // gpu_time_ms filled on resolve
        std::vector<nvrhi::TimerQueryHandle> queries;
    };
    void resolve_timers_up_to(u64 submission_id) const;

    /// upload_buffer/upload_texture record into this list; it is submitted ahead of the next
    /// submit/submit_async/readback/wait_idle (or once it holds too much data).
    [[nodiscard]] Result<RhiCommandListVk*> pending_upload_list();
    [[nodiscard]] Result<void> flush_uploads_if_large();
    /// Idle NVRHI command lists. A list owns its upload / scratch chunks, so a fresh list per
    /// frame meant a vkAllocateMemory per frame (tens of ms under load).
    std::vector<nvrhi::CommandListHandle> free_command_lists_;
    std::mutex free_command_lists_mutex_;
    std::unique_ptr<IRhiCommandList> pending_uploads_;
    usize pending_upload_bytes_ = 0;

    /// Binding sets cached by (desc, layout): identical bindings (same textures, same UBO ring
    /// offsets frame after frame) reuse one descriptor set instead of allocating and writing a
    /// new one per draw. Entries unused for a while are evicted on submit.
    struct CachedBindingSet {
        nvrhi::BindingSetDesc desc;
        nvrhi::BindingLayoutHandle layout;
        nvrhi::BindingSetHandle set;
        u64 last_used_tick = 0;
    };
    std::unordered_multimap<usize, CachedBindingSet> binding_set_cache_;
    u64 binding_cache_tick_ = 0;
    void evict_stale_binding_sets();

    /// Volatile constant buffers by (set, binding, size class, instance).
    std::map<std::tuple<u32, u32, u64, u32>, nvrhi::BufferHandle> volatile_cbs_;

public:
    [[nodiscard]] Result<void> flush_uploads();
    [[nodiscard]] nvrhi::BindingSetHandle get_or_create_binding_set(const nvrhi::BindingSetDesc& desc,
                                                                    nvrhi::IBindingLayout* layout);
    /// Volatile constant buffer of `size_class` bytes (power of two) for one binding slot. Slots
    /// never share one, so two constant buffers of a draw never overwrite each other's version.
    /// A version stays in use until its submission completes; a command list writes at most
    /// volatile_versions_per_list() versions into one instance before moving to the next, so up
    /// to kVolatileListsInFlight lists in flight never exhaust an instance.
    [[nodiscard]] nvrhi::IBuffer* volatile_constant_buffer(u32 set, u32 binding, u64 size_class, u32 instance);
    static constexpr u32 kVolatileListsInFlight = 8;
    /// Volatile size classes stop at 64 KiB (the NVIDIA maxUniformBufferRange); devices reporting
    /// more still bind at most 64 KiB, fewer bind their own limit.
    static constexpr u64 kMaxConstantBufferRange = 65536;
    [[nodiscard]] u64 max_constant_buffer_range() const noexcept { return max_constant_buffer_range_; }
    /// 256 KiB of versions per list and instance (2 MiB host-visible per instance): 1024 versions
    /// of 256 B (per-draw constants), down to 8 of 32 KiB and up.
    [[nodiscard]] static constexpr u32 volatile_versions_per_list(u64 size_class) noexcept {
        return static_cast<u32>(std::clamp<u64>((256ull * 1024ull) / size_class, 8ull, 1024ull));
    }

    /// ECR-R01: user command lists open between begin() and end(). While any records, the
    /// completed epoch stays put (wait_idle or a nested submit only defer the sample), so arena
    /// pages handed out earlier in that recording are never recycled under it.
    void note_user_list_recording(bool recording) noexcept {
        if (recording) {
            ++recording_user_lists_;
        } else if (recording_user_lists_ > 0) {
            --recording_user_lists_;
        }
    }
    [[nodiscard]] u64 deferred_epoch_samples() const noexcept { return deferred_epoch_samples_; }
    [[nodiscard]] RhiResourceStats resource_stats() const override;
    [[nodiscard]] Result<u64> save_pipeline_cache() override;
    [[nodiscard]] PipelineCreateCounters pipeline_create_counters() const noexcept override {
        return {.created = pipelines_created_.load(std::memory_order_relaxed),
                .total_ms = static_cast<f64>(pipeline_create_ns_.load(std::memory_order_relaxed)) * 1e-6};
    }

    /// Phase B2: wall time of one pipeline creation (driver compile or pipeline cache hit).
    class PipelineCreateTimer {
    public:
        explicit PipelineCreateTimer(RhiDeviceVk& device) noexcept
            : device_(device), begin_(std::chrono::steady_clock::now()) {}
        ~PipelineCreateTimer() {
            const auto ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                 std::chrono::steady_clock::now() - begin_)
                                                 .count());
            device_.pipelines_created_.fetch_add(1, std::memory_order_relaxed);
            device_.pipeline_create_ns_.fetch_add(ns, std::memory_order_relaxed);
            u64 prev = device_.pipeline_create_max_ns_.load(std::memory_order_relaxed);
            while (ns > prev && !device_.pipeline_create_max_ns_.compare_exchange_weak(prev, ns)) {
            }
        }
        PipelineCreateTimer(const PipelineCreateTimer&) = delete;
        PipelineCreateTimer& operator=(const PipelineCreateTimer&) = delete;

    private:
        RhiDeviceVk& device_;
        std::chrono::steady_clock::time_point begin_;
    };

private:
    friend class ShaderSwapVk; // rhi_hot_swap_vk.cpp
    // Pipeline construction without touching the pools (any thread).
    [[nodiscard]] Result<nvrhi::ShaderHandle> build_shader(const ShaderDesc& desc);
    /// Orthographic module of a shader, null when it has none.
    [[nodiscard]] Result<nvrhi::ShaderHandle> orthographic_module(ShaderHandle handle);
    [[nodiscard]] Result<InternalPipeline> build_graphics(const GraphicsPipelineDesc& desc, nvrhi::IShader* vs,
                                                          nvrhi::IShader* fs,
                                                          const std::vector<BindingSetLayoutInfo>* layouts = nullptr);
    [[nodiscard]] Result<InternalComputePipeline> build_compute(const ComputePipelineDesc& desc, nvrhi::IShader* cs,
                                                                const std::vector<BindingSetLayoutInfo>* layouts = nullptr);
    [[nodiscard]] Result<InternalMeshletPipeline> build_meshlet(const MeshletPipelineDesc& desc, nvrhi::IShader* ts,
                                                                nvrhi::IShader* ms, nvrhi::IShader* ps);
    /// Held while the shader / pipeline pools change and while a shader swap reads them.
    std::mutex shader_pools_mutex_;

    [[nodiscard]] bool pipeline_cache_dirty() const noexcept {
        return vk_pipeline_cache_ != VK_NULL_HANDLE && !pipeline_cache_file_.empty() &&
               pipelines_created_.load(std::memory_order_relaxed) != pipelines_at_last_save_;
    }
    // Item 236 (rhi_compute_journal_vk.cpp).
    void journal_compute_pipeline(const ShaderDesc& shader, const ComputePipelineDesc& desc);
    [[nodiscard]] std::filesystem::path compute_journal_file() const;
    void save_compute_journal();
    detail::ComputeJournal compute_journal_;
    std::atomic<u64> pipelines_created_{0};
    std::atomic<u64> pipeline_create_ns_{0};
    std::atomic<u64> pipeline_create_max_ns_{0};
    VkPipelineCache vk_pipeline_cache_ = VK_NULL_HANDLE; ///< NVRHI's cache (owned by NVRHI)
    std::filesystem::path pipeline_cache_file_;
    u64 pipeline_cache_initial_bytes_ = 0;
    u64 pipeline_cache_saved_bytes_ = 0;
    u64 pipelines_at_last_save_ = 0;

    void sample_completed_epoch();
    u32 recording_user_lists_ = 0;
    u64 deferred_epoch_samples_ = 0;
    bool memory_budget_supported_ = false;

    std::vector<u64> user_submission_ids_; // submitted user work not yet seen completed
    u64 completed_epoch_ = 0;

    mutable std::vector<SubmissionTimers> pending_timers_;  // submitted, not yet resolved
    mutable std::vector<SubmissionTimers> resolved_timers_; // resolved, not yet taken
    mutable std::vector<GpuPassTiming> last_pass_timings_;  // most recent resolved submission
};

} // namespace yr::rhi
