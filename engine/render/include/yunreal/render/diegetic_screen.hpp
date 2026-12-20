#pragma once

// Item 195 (Phase C2): diegetic render-to-texture screens. One compute pass ("diegetic_screens",
// before the shadow / G-Buffer passes) draws each dirty screen's monospace cell grid with MSDF
// glyphs (asset::MsdfAtlas) into its own RGBA8 texture, which world materials sample through the
// texture path "rtt://<name>" (emissive). Screens whose content did not change are not redrawn;
// no screen = no pass and no resource.

#include "yunreal/asset/msdf_font.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::render {

/// One screen's content this frame. cells: columns * rows codes, (glyph index + 1) | style << 16
/// (0 = empty; style 0 text, 1 accent, 2 alert, 3 inverse bar).
struct DiegeticScreenFrame {
    std::string name;
    u32 width = 512;
    u32 height = 320;
    u32 columns = 40;
    u32 rows = 14;
    std::vector<u32> cells;
    std::array<f32, 3> text_color{0.45f, 1.0f, 0.85f};
    std::array<f32, 3> accent_color{1.0f, 0.75f, 0.25f};
    std::array<f32, 3> alert_color{1.0f, 0.25f, 0.18f};
    std::array<f32, 3> background{0.01f, 0.03f, 0.035f};
    f32 brightness = 1.0f;
    f32 scanlines = 0.25f;
    f32 vignette = 0.3f;
    i32 cursor_cell = -1; ///< cell index of a lit block cursor (-1 = none this frame)
    f32 time_seconds = 0.0f;
};

struct DiegeticScreenStats {
    u32 screens = 0;
    u32 redrawn = 0; ///< screens dispatched last registration
    u32 atlas_width = 0;
    u32 atlas_height = 0;
    f64 atlas_build_ms = 0.0;
};

class DiegeticScreens {
public:
    DiegeticScreens();
    ~DiegeticScreens();
    DiegeticScreens(const DiegeticScreens&) = delete;
    DiegeticScreens& operator=(const DiegeticScreens&) = delete;
    DiegeticScreens(DiegeticScreens&&) noexcept;
    DiegeticScreens& operator=(DiegeticScreens&&) noexcept;

    /// Compiles the pipeline and uploads the glyph atlas (first screen of a scene; never per frame).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const asset::MsdfAtlas& atlas);
    [[nodiscard]] bool initialized() const noexcept;
    [[nodiscard]] const asset::MsdfAtlas& atlas() const noexcept;

    /// The screen texture (created / resized on demand; contents undefined until first drawn).
    [[nodiscard]] Result<rhi::TextureHandle> ensure_screen(rhi::IRhiDevice& device, const std::string& name, u32 width,
                                                           u32 height);
    [[nodiscard]] rhi::TextureHandle texture(const std::string& name) const noexcept;

    /// Registers one compute pass drawing `frames` (screens whose content changed). Nothing is
    /// registered for an empty span. Inserted before `insert_before` when the graph has it.
    [[nodiscard]] Result<u32> register_with_rdg(RenderGraph& graph, std::span<const DiegeticScreenFrame> frames,
                                                const std::string& insert_before = "shadow_cascades");
    /// Drops screens not named in `alive` (removed components).
    void retain(rhi::IRhiDevice& device, std::span<const std::string> alive);
    [[nodiscard]] DiegeticScreenStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
