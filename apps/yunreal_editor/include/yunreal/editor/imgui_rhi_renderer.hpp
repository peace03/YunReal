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

namespace yr::editor {

enum class ImGuiTextureMode : u32 {
    Rgba = 0,
    DepthGrayscale = 1,
    SignedNormal = 2,
};

struct ImGuiRenderStats {
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 draw_calls = 0;
    u32 frame_slot = 0;
};

/// Pure yr::rhi Dear ImGui renderer (no raw Vulkan handles exposed).
/// Works identically for windowed swapchain backbuffers and headless offscreen textures.
class ImGuiRhiRenderer {
public:
    static constexpr u32 kFrameSlots = 3;
    /// render_frame() calls a replaced font atlas survives before it is destroyed.
    static constexpr u32 kFontRetireFrames = 3;
    static constexpr u64 kUboSliceAlignment = 256;

    ImGuiRhiRenderer() = default;
    ~ImGuiRhiRenderer() = default;

    ImGuiRhiRenderer(const ImGuiRhiRenderer&) = delete;
    ImGuiRhiRenderer& operator=(const ImGuiRhiRenderer&) = delete;
    ImGuiRhiRenderer(ImGuiRhiRenderer&&) noexcept = default;
    ImGuiRhiRenderer& operator=(ImGuiRhiRenderer&&) noexcept = default;

    /// Compiles shaders/editor/imgui.slang, creates sampler/pipeline, and uploads font atlas.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root = {});

    /// Releases all GPU resources cleanly after waiting for device idle.
    void destroy(rhi::IRhiDevice& device);

    [[nodiscard]] bool is_initialized() const noexcept {
        return initialized_;
    }

    [[nodiscard]] rhi::TextureHandle font_texture() const noexcept {
        return font_texture_;
    }

    /// Re-uploads the current ImGui context's font atlas after the fonts were rebuilt (e.g. new
    /// glyphs or a new pixel size) and points the atlas TexID at the new texture. The old texture
    /// is released after a device idle wait. Call outside NewFrame/Render.
    [[nodiscard]] Result<void> rebuild_font_atlas(rhi::IRhiDevice& device);

    /// Losslessly packs a generational rhi::TextureHandle into an ImTextureID (never 0 if valid).
    [[nodiscard]] static constexpr ImTextureID encode_texture_id(
        rhi::TextureHandle handle) noexcept {
        if (!handle.is_valid()) {
            return static_cast<ImTextureID>(0);
        }
        const u64 packed = (static_cast<u64>(handle.generation) << 32u) |
                           static_cast<u64>(handle.index + 1u);
        return static_cast<ImTextureID>(packed);
    }

    /// Unpacks an ImTextureID back into a generational rhi::TextureHandle.
    [[nodiscard]] static constexpr rhi::TextureHandle decode_texture_id(
        ImTextureID tex_id) noexcept {
        const u64 packed = static_cast<u64>(tex_id);
        if (packed == 0u) {
            return rhi::TextureHandle{};
        }
        const u32 encoded_index = static_cast<u32>(packed & 0xFFFFFFFFull);
        if (encoded_index == 0u) {
            return rhi::TextureHandle{};
        }
        return rhi::TextureHandle{
            .index = encoded_index - 1u,
            .generation = static_cast<u32>(packed >> 32u),
        };
    }

    /// Registers an optional shader display mode for a texture handle (e.g. Depth or Normal AOV).
    void set_texture_mode(rhi::TextureHandle handle, ImGuiTextureMode mode);
    void clear_texture_modes();

    /// Uploads dynamic buffers for the current epoch slot and submits a render pass for ImDrawData.
    [[nodiscard]] Result<ImGuiRenderStats> render_frame(
        rhi::IRhiDevice& device,
        rhi::TextureHandle target,
        rhi::Format target_format,
        u32 target_width,
        u32 target_height,
        const ImDrawData* draw_data,
        const rhi::ClearColor& clear_color = {.rgba = {0.09f, 0.10f, 0.12f, 1.0f},
                                              .should_clear = true});

private:
    struct FrameSlot {
        rhi::BufferHandle vertex_buffer{};
        u64 vertex_capacity_bytes = 0;
        rhi::BufferHandle index_buffer{};
        u64 index_capacity_bytes = 0;
        rhi::BufferHandle uniform_buffer{};
        u64 uniform_capacity_bytes = 0;
        u64 last_submit_epoch = 0;
    };

    struct RetiredBuffer {
        rhi::BufferHandle handle{};
        u64 retire_after_epoch = 0;
    };

    /// Replaced font atlas: destroyed after kFontRetireFrames more render_frame() calls instead
    /// of stalling the GPU with wait_idle() at the swap.
    struct RetiredTexture {
        rhi::TextureHandle handle{};
        u32 frames_left = 0;
    };

    struct DrawCommandRecord {
        rhi::TextureHandle texture{};
        u64 ubo_offset_bytes = 0;
        u32 index_count = 0;
        u32 first_index = 0;
        i32 vertex_offset = 0;
        /// Non-null: a user callback invoked in draw order while recording (no draw emitted).
        const ImDrawList* callback_list = nullptr;
        const ImDrawCmd* callback_cmd = nullptr;
    };

    [[nodiscard]] Result<rhi::PipelineHandle> get_or_create_pipeline(
        rhi::IRhiDevice& device,
        rhi::Format target_format);
    [[nodiscard]] Result<void> ensure_slot_buffer(rhi::IRhiDevice& device,
                                                  rhi::BufferHandle& handle,
                                                  u64& capacity,
                                                  u64 required_bytes,
                                                  u64 last_epoch,
                                                  bool is_vertex,
                                                  bool is_index,
                                                  bool is_uniform,
                                                  const char* debug_name);
    void collect_retired_buffers(rhi::IRhiDevice& device);
    void collect_retired_textures(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> upload_font_atlas(rhi::IRhiDevice& device);
    [[nodiscard]] ImGuiTextureMode resolve_texture_mode(rhi::TextureHandle handle) const noexcept;

    bool initialized_ = false;
    rhi::ShaderHandle vs_shader_{};
    rhi::ShaderHandle fs_shader_{};
    rhi::SamplerHandle sampler_{};
    rhi::TextureHandle font_texture_{};
    std::unordered_map<u32, rhi::PipelineHandle> pipelines_by_format_;
    std::unordered_map<u64, ImGuiTextureMode> texture_modes_;
    std::array<FrameSlot, kFrameSlots> slots_{};
    u32 slot_cursor_ = 0;
    std::vector<RetiredBuffer> retired_buffers_;
    std::vector<RetiredTexture> retired_font_textures_;
    std::unique_ptr<rhi::IRhiCommandList> cmd_list_;
};

} // namespace yr::editor
