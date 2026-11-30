#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"

#include <nvrhi/nvrhi.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace yr::rhi {

class RhiDeviceVk;

class RhiCommandListVk final : public IRhiCommandList {
public:
    explicit RhiCommandListVk(RhiDeviceVk& device, nvrhi::CommandListHandle nvrhi_cmd);
    ~RhiCommandListVk() override = default;

    RhiCommandListVk(const RhiCommandListVk&) = delete;
    RhiCommandListVk& operator=(const RhiCommandListVk&) = delete;
    RhiCommandListVk(RhiCommandListVk&&) = delete;
    RhiCommandListVk& operator=(RhiCommandListVk&&) = delete;

    void begin() override;
    void begin_render_pass(const RenderPassDesc& desc) override;
    void set_pipeline(PipelineHandle pipeline) override;
    void set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes = 0) override;
    void set_index_buffer(BufferHandle buffer, u64 offset_bytes = 0,
                          bool index_32bit = true) override;
    void set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                            u64 offset_bytes = 0, u64 size_bytes = 0) override;
    void set_texture(u32 set, u32 binding, TextureHandle texture) override;
    void draw_indexed(const DrawIndexedDesc& desc) override;
    void end_render_pass() override;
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

    void resolve_timer_queries();

private:
    void set_error(ErrorCode code, std::string message);

    struct PendingTiming {
        std::string pass_name;
        u64 draw_calls = 0;
        u64 triangles = 0;
        nvrhi::TimerQueryHandle timer_query;
    };

    RhiDeviceVk& device_;
    nvrhi::CommandListHandle nvrhi_cmd_;

    struct BoundUniform {
        BufferHandle buffer{};
        u64 offset_bytes = 0;
        u64 size_bytes = 0;
    };

    PipelineHandle current_pipeline_{};
    nvrhi::GraphicsState current_graphics_state_{};
    std::vector<nvrhi::FramebufferHandle> active_framebuffers_;
    std::vector<nvrhi::BindingSetHandle> active_binding_sets_;
    std::vector<nvrhi::ResourceHandle> retained_resources_;
    std::map<std::pair<u32, u32>, BoundUniform> bound_uniforms_;
    std::map<std::pair<u32, u32>, TextureHandle> bound_textures_;
    std::array<nvrhi::VertexBufferBinding, 16> vertex_buffer_slots_{};
    std::array<bool, 16> vertex_buffer_active_{};
    nvrhi::IndexBufferBinding index_buffer_{};

    bool is_open_ = false;
    bool is_closed_ = false;
    bool in_render_pass_ = false;
    std::optional<Error> recorded_error_;
    std::string current_pass_name_;
    u64 current_pass_draw_calls_ = 0;
    u64 current_pass_triangles_ = 0;
    nvrhi::TimerQueryHandle current_timer_query_;

    std::vector<PendingTiming> pending_timings_;
    std::vector<GpuPassTiming> pass_timings_;
};

} // namespace yr::rhi
