#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <imgui.h>

#include <array>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <vector>

namespace yr::editor_overlay::detail {

struct OverlayImGuiStats {
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 draw_calls = 0;
};

/// Minimal self-contained yr::rhi Dear ImGui 1.93.1 renderer for EditorOverlay (preserves scene
/// target underneath; zero dependency on apps/yunreal_editor).
class OverlayImGuiRhi {
public:
    static constexpr u32 kFrameSlots = 3u;
    static constexpr u64 kUboSliceAlignment = 256u;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root = {});
    void destroy(rhi::IRhiDevice& device);
    [[nodiscard]] bool is_initialized() const noexcept { return initialized_; }

    [[nodiscard]] Result<OverlayImGuiStats> render(rhi::IRhiDevice& device,
                                                   rhi::TextureHandle target,
                                                   rhi::Format target_format,
                                                   u32 width,
                                                   u32 height,
                                                   const ImDrawData* draw_data);

private:
    struct FrameSlot {
        rhi::BufferHandle vb{};
        u64 vb_cap = 0;
        rhi::BufferHandle ib{};
        u64 ib_cap = 0;
        rhi::BufferHandle ubo{};
        u64 ubo_cap = 0;
        u64 last_epoch = 0;
    };

    struct RetiredBuffer {
        rhi::BufferHandle handle{};
        u64 retire_after = 0;
    };

    [[nodiscard]] Result<rhi::PipelineHandle> get_pipeline(rhi::IRhiDevice& device,
                                                           rhi::Format format);
    [[nodiscard]] Result<void> ensure_buffer(rhi::IRhiDevice& device,
                                             rhi::BufferHandle& handle,
                                             u64& cap,
                                             u64 needed,
                                             u64 last_epoch,
                                             bool vb,
                                             bool ib,
                                             bool ubo,
                                             const char* name);
    void collect_retired(rhi::IRhiDevice& device);
    /// Creates, refills or destroys the font textures ImGui asks for (glyphs are baked on first use).
    [[nodiscard]] Result<void> update_texture(rhi::IRhiDevice& device, ImTextureData& tex);

    bool initialized_ = false;
    rhi::ShaderHandle vs_{};
    rhi::ShaderHandle fs_{};
    rhi::SamplerHandle sampler_{};
    std::unordered_map<u32, rhi::PipelineHandle> pipelines_;
    std::array<FrameSlot, kFrameSlots> slots_{};
    u32 slot_cursor_ = 0;
    std::vector<RetiredBuffer> retired_;
    std::unique_ptr<rhi::IRhiCommandList> cmd_;
};

} // namespace yr::editor_overlay::detail
