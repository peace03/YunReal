#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"

#include <nvrhi/nvrhi.h>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace yr::rhi {

class RhiDeviceVk;
struct BindingSetLayoutInfo;

class RhiCommandListVk final : public IRhiCommandList {
public:
    explicit RhiCommandListVk(RhiDeviceVk& device, nvrhi::CommandListHandle nvrhi_cmd);
    ~RhiCommandListVk() override; ///< hands the NVRHI list back to the device for reuse
    /// Drops the NVRHI list (and its upload chunks) instead of recycling it.
    void discard_on_destroy() noexcept { recycle_ = false; }
    /// Device-internal list (batched uploads): not counted as user recording (ECR-R01).
    void mark_internal() noexcept { internal_ = true; }

    RhiCommandListVk(const RhiCommandListVk&) = delete;
    RhiCommandListVk& operator=(const RhiCommandListVk&) = delete;
    RhiCommandListVk(RhiCommandListVk&&) = delete;
    RhiCommandListVk& operator=(RhiCommandListVk&&) = delete;

    void begin() override;
    void begin_render_pass(const RenderPassDesc& desc) override;
    void set_pipeline(PipelineHandle pipeline) override;
    void set_wireframe_override(bool enabled) override { wireframe_override_ = enabled; }
    void set_orthographic(bool enabled) override { orthographic_ = enabled; }
    void set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes = 0) override;
    void set_index_buffer(BufferHandle buffer, u64 offset_bytes = 0,
                          bool index_32bit = true) override;
    void set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                            u64 offset_bytes = 0, u64 size_bytes = 0) override;
    void set_texture(u32 set, u32 binding, TextureHandle texture) override;
    void set_sampler(u32 set, u32 binding, SamplerHandle sampler) override;
    void set_texture_subresource(u32 set, u32 binding, TextureHandle texture,
                                 TextureSubresource subresource) override;
    void set_storage_texture(u32 set, u32 binding, TextureHandle texture,
                             u32 mip_level = 0, u32 array_slice = 0) override;
    void set_storage_buffer(u32 set, u32 binding, BufferHandle buffer,
                            u64 offset_bytes = 0, u64 size_bytes = 0) override;
    void draw_indexed(const DrawIndexedDesc& desc) override;
    void draw(const DrawDesc& desc) override;
    void end_render_pass() override;
    void set_viewport_rect(u32 x, u32 y, u32 width, u32 height) override;

    void set_compute_pipeline(ComputePipelineHandle pipeline) override;
    void dispatch(u32 groups_x, u32 groups_y, u32 groups_z,
                  std::string_view debug_name = {}) override;
    void copy_texture(TextureHandle dst, TextureHandle src) override;
    void copy_buffer(BufferHandle src, BufferHandle dst, u64 size_bytes, u64 src_offset_bytes = 0,
                     u64 dst_offset_bytes = 0) override;

    void dispatch_indirect(BufferHandle indirect_buffer, u64 offset_bytes = 0,
                           std::string_view debug_name = {}) override;
    void draw_indirect(BufferHandle indirect_buffer, u64 offset_bytes = 0) override;
    void draw_indexed_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                               u32 draw_count) override;
    void set_meshlet_pipeline(MeshletPipelineHandle pipeline) override;
    void dispatch_mesh(u32 groups_x, u32 groups_y, u32 groups_z) override;
    void dispatch_mesh_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                                u32 max_draw_count) override;
    void build_bottom_level_as(AccelStructHandle blas) override;
    void update_bottom_level_as(AccelStructHandle blas) override;
    void build_top_level_as(AccelStructHandle tlas,
                            std::span<const TlasInstanceDesc> instances) override;
    void set_accel_struct(u32 set, u32 binding, AccelStructHandle handle) override;
    void execute_native(std::string_view debug_name, std::span<const NativeTextureAccess> textures,
                        NativeCommandCallback callback) override;
    void decompress_memory_gdeflate(std::span<const MemoryDecompressRegion> regions,
                                    std::string_view debug_name = {}) override;

    void end() override;

    [[nodiscard]] nvrhi::ICommandList* nvrhi_command_list() const noexcept {
        return nvrhi_cmd_.Get();
    }

    [[nodiscard]] bool is_closed() const noexcept {
        return is_closed_;
    }

    [[nodiscard]] const std::optional<Error>& recorded_error() const noexcept {
        return recorded_error_;
    }

    [[nodiscard]] const std::vector<GpuPassTiming>& pass_timings() const noexcept {
        return pass_timings_;
    }

    void clear_pass_timings() noexcept {
        pass_timings_.clear();
    }

    void record_write_buffer(nvrhi::IBuffer* buffer, std::vector<u8> data, u64 offset_bytes);
    void record_write_texture(nvrhi::ITexture* texture,
                              std::vector<u8> data,
                              size_t row_pitch,
                              u32 mip_level = 0,
                              u32 array_slice = 0,
                              size_t depth_pitch = 0);
    void encode_to_nvrhi();

    void resolve_timer_queries();

    struct PendingTiming {
        std::string pass_name;
        u64 draw_calls = 0;
        u64 triangles = 0;
        nvrhi::TimerQueryHandle timer_query;
    };
    /// Moves this recording's timer queries out so the device can resolve them once the
    /// submission completes (the command list may be reused or destroyed before that).
    [[nodiscard]] std::vector<PendingTiming> take_pending_timings() noexcept {
        return std::move(pending_timings_);
    }
    /// copy_buffer destinations of this recording (the device stamps their submission id).
    [[nodiscard]] std::vector<BufferHandle> take_copied_buffers() noexcept {
        return std::move(copied_buffers_);
    }

private:
    /// Phase G4-b: with diagnostics on, wraps the ops a command records in markers. Costs one null
    /// check otherwise.
    class DiagScope {
    public:
        DiagScope(RhiCommandListVk& list, const char* kind, u64 a = 0, u64 b = 0, u64 c = 0) noexcept;
        ~DiagScope();
        DiagScope(const DiagScope&) = delete;
        DiagScope& operator=(const DiagScope&) = delete;

    private:
        RhiCommandListVk& list_;
        const char* kind_;

    public:
        std::string_view name; ///< dispatch / native pass name (outlives the scope)

    private:
        u64 args_[3];
        usize first_op_ = 0;
    };

    void record_blas_build(AccelStructHandle blas, bool update);
    void set_error(ErrorCode code, std::string message);
    [[nodiscard]] nvrhi::BufferHandle resolve_indirect_buffer(BufferHandle handle,
                                                              std::string_view op_name);
    [[nodiscard]] bool check_feature(bool supported, std::string_view feature);
    /// NVRHI binds dynamic constant buffer offsets per bind point (graphics, compute, meshlet).
    enum class BindPoint : u8 { Graphics, Compute, Meshlet };
    [[nodiscard]] bool build_binding_sets(const std::vector<BindingSetLayoutInfo>& layouts,
                                          nvrhi::BindingSetVector& out_sets,
                                          std::string_view op_name,
                                          BindPoint bind_point);


    /// One constant buffer copy into a volatile buffer (a new version), done at encode time right
    /// before the state that binds it (see BindingSetLayoutInfo::volatile_cbs).
    struct VolatileWrite {
        nvrhi::IBuffer* dst = nullptr;
        std::shared_ptr<const std::vector<u8>> src;
        u64 offset_bytes = 0;
        u64 size_bytes = 0;
    };
    /// What an op does before its state bind: volatile writes, then the binding sets whose
    /// resource states NVRHI must re-require. NVRHI only does that (transitions, UAV barriers)
    /// for sets whose handle changed since the previous state; with the ring offset out of the
    /// key, a set can stay the same where the (buffer, offset) set used to change, so those
    /// sets are re-required explicitly, keeping the barriers the old keys produced.
    /// Ranges into volatile_writes_ / volatile_restates_ (flat per command list, so recording an
    /// op allocates nothing per draw; item 180).
    struct VolatileOps {
        u32 write_begin = 0;
        u32 write_count = 0;
        u32 restate_begin = 0;
        u32 restate_count = 0;
    };
    void apply_volatile_ops(nvrhi::ICommandList& cmd, const VolatileOps& ops);
    /// Per binding set of the previous op on the current bind point: its handle and the
    /// (buffer, offset, size) of each volatile constant buffer (what the old key contained).
    struct VolatilePrevSet {
        nvrhi::IBindingSet* set = nullptr;
        std::vector<std::tuple<const void*, u64, u64>> cbs;
    };

    struct BoundBufferRange {
        BufferHandle buffer{};
        u64 offset_bytes = 0;
        u64 size_bytes = 0;
    };

    struct BoundTextureSrv {
        TextureHandle texture{};
        TextureSubresource subresource{};
    };

    struct BoundTextureUav {
        TextureHandle texture{};
        u32 mip_level = 0;
        u32 array_slice = 0;
    };

    RhiDeviceVk& device_;
    nvrhi::CommandListHandle nvrhi_cmd_;

    PipelineHandle current_pipeline_{};
    bool wireframe_override_ = false;
    bool orthographic_ = false;
    nvrhi::IComputePipeline* bound_compute_ = nullptr; ///< current_compute_pipeline_ or its variant (retained)
    ComputePipelineHandle current_compute_pipeline_{};
    MeshletPipelineHandle current_meshlet_pipeline_{};
    std::map<std::pair<u32, u32>, AccelStructHandle> bound_accel_structs_;
    nvrhi::GraphicsState current_graphics_state_{};
    std::vector<nvrhi::FramebufferHandle> active_framebuffers_;
    std::vector<nvrhi::BindingSetHandle> active_binding_sets_;
    std::vector<nvrhi::ResourceHandle> retained_resources_;
    std::map<std::pair<u32, u32>, BoundBufferRange> bound_uniforms_;
    std::map<std::pair<u32, u32>, BoundBufferRange> bound_storage_buffers_;
    std::map<std::pair<u32, u32>, BoundTextureSrv> bound_textures_;
    std::map<std::pair<u32, u32>, BoundTextureUav> bound_storage_textures_;
    std::map<std::pair<u32, u32>, SamplerHandle> bound_samplers_;
    std::array<nvrhi::VertexBufferBinding, 16> vertex_buffer_slots_{};
    std::array<bool, 16> vertex_buffer_active_{};
    nvrhi::IndexBufferBinding index_buffer_{};

    void set_recording(bool recording) noexcept;

    bool is_open_ = false;
    bool is_closed_ = false;
    bool internal_ = false;
    bool counted_recording_ = false;
    bool in_render_pass_ = false;
    std::optional<Error> recorded_error_;
    std::string current_pass_name_;
    u64 current_pass_draw_calls_ = 0;
    u64 current_pass_triangles_ = 0;
    nvrhi::TimerQueryHandle current_timer_query_;

    std::vector<PendingTiming> pending_timings_;
    std::vector<BufferHandle> copied_buffers_;
    std::vector<GpuPassTiming> pass_timings_;
    std::vector<std::function<void(nvrhi::ICommandList&)>> recorded_ops_;
    /// Filled by build_binding_sets; the recorded op that follows takes it.
    VolatileOps volatile_ops_;
    std::vector<VolatileWrite> volatile_writes_;
    std::vector<nvrhi::IBindingSet*> volatile_restates_;
    std::vector<VolatilePrevSet> volatile_prev_sets_;
    /// build_binding_sets scratch, swapped with volatile_prev_sets_ (capacity kept across calls).
    std::vector<VolatilePrevSet> scratch_sets_;
    std::vector<u8> scratch_set_flags_;
    std::vector<nvrhi::BindingSetDesc> scratch_set_descs_;
    /// Graphics states of recorded draws: a draw op captures its index, which keeps the
    /// std::function in its small buffer (a captured GraphicsState is a heap block per draw).
    std::vector<nvrhi::GraphicsState> recorded_graphics_states_;
    [[nodiscard]] u32 stash_graphics_state(const nvrhi::GraphicsState& state);
    struct RecordedDispatch {
        nvrhi::ComputeState state;
        nvrhi::TimerQueryHandle timer;
    };
    std::vector<RecordedDispatch> recorded_dispatches_;
    /// Record-time mirror of what encoding will do (ops encode in record order): the source of
    /// each volatile buffer's latest version, and the bind point of the last op. A write is
    /// skipped only when the latest version already holds the same source and the op uses the
    /// same bind point as the previous op (whose state bind left the latest versions bound).
    std::map<nvrhi::IBuffer*, std::tuple<const void*, u64, u64>> volatile_sources_;
    std::optional<BindPoint> volatile_bind_point_;
    /// Versions written per volatile slot (set, binding, size class) in this command list; every
    /// kVolatileVersionsPerList writes move the slot to its next buffer instance (see
    /// RhiDeviceVk::volatile_constant_buffer) so one list never exhausts an instance's versions.
    std::map<std::tuple<u32, u32, u64>, u32> volatile_slot_writes_;
    bool recycle_ = true;
};

} // namespace yr::rhi
