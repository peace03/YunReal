#pragma once

#include "player_ui_font.hpp"
#include "player_ui_layout.hpp"
#include "player_ui_widgets.hpp"

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/script_engine.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct ImGuiContext;

namespace yr::player {

/// User settings the HUD applies (ui.scale, subtitle.*).
/// Bounds on what scripts can pile up: extra toasts drop the oldest, extra tree ids are rejected.
inline constexpr usize kMaxToasts = 32u;
inline constexpr usize kMaxUiTrees = 64u;

struct HudOptions {
    f32 ui_scale = 1.0f;
    bool subtitles = true;
    f32 subtitle_size = 32.0f; ///< virtual pixels
    f32 subtitle_background_opacity = 0.5f;
};

/// Per-frame inputs of the HUD: elapsed real time (toasts) and the scene folder (images).
struct HudFrameContext {
    f32 dt = 0.0f;
    std::filesystem::path scene_dir;
};

/// Script UI over the windowed player's swapchain backbuffer with an own Dear ImGui context
/// (no SDL backend, no input): ctx.hudText items (framebuffer pixels) and ctx.ui trees (virtual
/// 1920x1080 layout), plus toasts. Command state works without a device; rendering is a no-op
/// until initialize() succeeded.
class PlayerHudOverlay {
public:
    struct Item {
        std::string id;
        std::string text;
        f32 x = 0.0f; // framebuffer pixels
        f32 y = 0.0f;
        f32 size = 16.0f;
        std::array<f32, 4> color = {1.0f, 1.0f, 1.0f, 1.0f};
    };
    struct UiTree {
        std::string id;
        UiNode root;
    };
    struct Toast {
        std::string text;
        f32 seconds = 3.0f;
        f32 age = 0.0f;
    };

    PlayerHudOverlay() = default;
    ~PlayerHudOverlay();
    PlayerHudOverlay(const PlayerHudOverlay&) = delete;
    PlayerHudOverlay& operator=(const PlayerHudOverlay&) = delete;

    /// Creates the ImGui context, bakes the initial glyph atlas and the RHI renderer.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const std::filesystem::path& shader_root = {});
    void destroy(rhi::IRhiDevice& device);

    /// clear_all -> drop everything, remove -> drop id, otherwise upsert by id.
    void apply_commands(std::span<const script::ScriptHudCommand> commands);
    /// ctx.ui: draw (parse + upsert; an invalid tree is logged and the old one kept), remove,
    /// clear, toast. Returns the number of rejected trees.
    u32 apply_ui_commands(std::span<const script::ScriptUiCommand> commands);

    /// Item 239: a cutscene hides everything scripts draw; only the tree kSequenceTree and toasts stay.
    static constexpr std::string_view kSequenceTree = "yr.sequence";
    void set_script_hidden(bool hidden) noexcept { script_hidden_ = hidden; }

    void set_options(const HudOptions& options) { options_ = options; }
    [[nodiscard]] const HudOptions& options() const noexcept { return options_; }
    /// Advances toasts (expired ones are dropped) and stores the frame inputs.
    void update(const HudFrameContext& frame);
    /// Camera the world-space widgets (worldPrompt, compass, minimap, viewfinder) project with;
    /// set it after the frame it belongs to was rendered.
    void set_camera(const runtime::CameraView& camera) { camera_ = camera; }
    /// Item 195 interaction reticle at the screen centre: none (no Interactor in the scene),
    /// dot (aim), open hand (something grabbable under the reticle), closed hand (grabbing).
    enum class HandIcon { None, Dot, Open, Grab };
    void set_hand_icon(HandIcon icon) noexcept { hand_icon_ = icon; }
    [[nodiscard]] HandIcon hand_icon() const noexcept { return hand_icon_; }

    /// Phase K comfort setting: a fixed dot at the centre whenever no interaction reticle is there.
    void set_center_dot(bool on) noexcept { center_dot_ = on; }

    /// Draws everything over `target` (existing contents preserved). No-op when there is nothing
    /// to draw or the overlay is not initialized. `scale` maps hudText framebuffer pixels to the
    /// target (screenshots at another resolution keep that layout); ctx.ui trees are laid out
    /// for width x height directly.
    [[nodiscard]] Result<void> render(rhi::IRhiDevice& device,
                                      rhi::TextureHandle target,
                                      rhi::Format format,
                                      u32 width,
                                      u32 height,
                                      f32 scale = 1.0f);

    [[nodiscard]] usize item_count() const noexcept { return items_.size(); }
    [[nodiscard]] const Item* find(std::string_view id) const noexcept;
    [[nodiscard]] usize ui_tree_count() const noexcept { return trees_.size(); }
    [[nodiscard]] const UiTree* find_ui_tree(std::string_view id) const noexcept;
    [[nodiscard]] std::span<const Toast> toasts() const noexcept { return toasts_; }
    /// Glyph atlas state (tests): baked pixel size and whether `codepoint` has a real glyph.
    [[nodiscard]] f32 font_baked_px() const noexcept { return fonts_.baked_px(); }
    [[nodiscard]] bool font_has_glyph(char32_t codepoint) const;

private:
    [[nodiscard]] bool has_content() const noexcept {
        return !items_.empty() || !trees_.empty() || !toasts_.empty() || hand_icon_ != HandIcon::None || center_dot_;
    }
    void request_glyphs(u32 width, u32 height, f32 scale);

    ImGuiContext* context_ = nullptr;
    editor::ImGuiRhiRenderer renderer_;
    UiFontCache fonts_;
    HudOptions options_;
    HandIcon hand_icon_ = HandIcon::None;
    bool script_hidden_ = false;
    bool center_dot_ = false;
    HudFrameContext frame_;
    runtime::CameraView camera_;
    UiImageCache images_;
    std::vector<Item> items_;   // insertion order = draw order
    std::vector<UiTree> trees_; // first draw order = draw order
    std::vector<Toast> toasts_;
};

/// Serves a pending ctx.captureScreenshot: renders it and writes
/// `<screenshot dir>/<project>_YYYYMMDD_HHMMSS_mmm.png`. `hud` (may be null) is composited when
/// the script asked for hideUI=false; `live_height` is the framebuffer height the HUD is laid
/// out for. Returns the written path, nullopt when nothing was requested.
[[nodiscard]] std::optional<Result<std::filesystem::path>> process_screenshot_request(
    runtime::EngineRuntime& runtime,
    std::string_view project_name,
    PlayerHudOverlay* hud,
    u32 live_height);

} // namespace yr::player
