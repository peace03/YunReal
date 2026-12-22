#pragma once

// Item 235 (Phase G1-b): Pure yr::rhi implementation of Rml::RenderInterface.
// Supports solid geometry, RGBA textures, and MSDF glyph atlases via shaders/ui/rmlui_msdf.slang.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/rhi/rhi_types.hpp"
#include "yunreal/ui/msdf_font_engine.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <RmlUi/Core/RenderInterface.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::ui::detail {

using MsdfAtlasProvider = std::function<MsdfAtlasSnapshot(std::string_view uri)>;

struct RmlRenderStats {
    u32 draw_calls = 0;
    u32 vertices = 0;
    u32 indices = 0;
};

class RmlUiRhiRenderer final : public Rml::RenderInterface {
public:
    static constexpr u32 kFrameSlots = 3;
    static constexpr u64 kUboSliceAlignment = 256;

    explicit RmlUiRhiRenderer(std::filesystem::path shader_root = {});
    ~RmlUiRhiRenderer() override = default;

    void set_msdf_provider(MsdfAtlasProvider provider) { msdf_provider_ = std::move(provider); }
    void set_shader_root(std::filesystem::path root) { shader_root_ = std::move(root); }

    /// Prepares a frame on `device` (lazily compiles shaders/pipelines).
    [[nodiscard]] Result<void> begin_frame(rhi::IRhiDevice& device,
                                           rhi::TextureHandle target,
                                           rhi::Format target_format,
                                           u32 width,
                                           u32 height);
    /// Flushes recorded RmlUi draw commands into `target` (preserving existing contents).
    [[nodiscard]] Result<RmlRenderStats> end_frame(rhi::IRhiDevice& device);

    /// Releases all GPU resources cleanly.
    void destroy_gpu(rhi::IRhiDevice& device);

    // ---- Rml::RenderInterface ----
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry,
                        Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

    Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions,
                                   const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i source_dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;

    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void SetTransform(const Rml::Matrix4f* transform) override;

private:
    struct CpuGeometry {
        std::vector<Rml::Vertex> vertices;
        std::vector<u32> indices;
    };

    enum class TexKind : u8 {
        Rgba = 1,
        Msdf = 2,
    };

    struct CpuTexture {
        TexKind kind = TexKind::Rgba;
        u32 width = 0;
        u32 height = 0;
        f32 px_range = 4.0f;
        std::vector<u8> rgba;
        rhi::TextureHandle gpu{};
        bool dirty = true;
    };

    struct FrameDraw {
        Rml::CompiledGeometryHandle geom = 0;
        Rml::TextureHandle tex = 0;
        std::array<f32, 2> translation{0.0f, 0.0f};
        std::array<f32, 4> clip_rect{0.0f, 0.0f, 0.0f, 0.0f};
        Mat4 transform{1.0f};
    };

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
        u64 retire_after_epoch = 0;
    };

    [[nodiscard]] Result<void> ensure_gpu_init(rhi::IRhiDevice& device);
    [[nodiscard]] Result<rhi::PipelineHandle> get_or_create_pipeline(rhi::IRhiDevice& device,
                                                                     rhi::Format fmt);
    [[nodiscard]] Result<void> ensure_slot_buffer(rhi::IRhiDevice& device,
                                                  rhi::BufferHandle& handle,
                                                  u64& capacity,
                                                  u64 required_bytes,
                                                  u64 last_epoch,
                                                  bool is_vb,
                                                  bool is_ib,
                                                  bool is_ubo,
                                                  const char* name);
    void collect_retired(rhi::IRhiDevice& device);

    std::filesystem::path shader_root_;
    MsdfAtlasProvider msdf_provider_;

    // CPU-side registries (work even before/without GPU attachment).
    u64 next_geom_id_ = 1;
    u64 next_tex_id_ = 1;
    std::unordered_map<u64, CpuGeometry> geometries_;
    std::unordered_map<u64, CpuTexture> textures_;
    std::vector<rhi::TextureHandle> pending_destroy_textures_;

    // Active frame recording state.
    rhi::TextureHandle active_target_{};
    rhi::Format active_format_ = rhi::Format::RGBA8_UNORM;
    u32 active_width_ = 1;
    u32 active_height_ = 1;
    bool scissor_enabled_ = false;
    std::array<f32, 4> scissor_rect_{0.0f, 0.0f, 0.0f, 0.0f};
    Mat4 current_transform_{1.0f};
    std::vector<FrameDraw> frame_draws_;

    // GPU state.
    bool gpu_initialized_ = false;
    rhi::ShaderHandle vs_shader_{};
    rhi::ShaderHandle fs_shader_{};
    rhi::SamplerHandle sampler_{};
    rhi::TextureHandle white_texture_{};
    std::unordered_map<u32, rhi::PipelineHandle> pipelines_;
    std::array<FrameSlot, kFrameSlots> slots_{};
    u32 slot_cursor_ = 0;
    std::vector<RetiredBuffer> retired_buffers_;
    std::unique_ptr<rhi::IRhiCommandList> cmd_list_;
};

} // namespace yr::ui::detail
