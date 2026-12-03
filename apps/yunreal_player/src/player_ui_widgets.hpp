#pragma once

#include "player_ui_layout.hpp"

#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <imgui.h>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

namespace yr::player {

/// Where a worldPrompt goes this frame (framebuffer pixels).
struct PromptPlacement {
    f32 x = 0.0f;
    f32 y = 0.0f;
    bool visible = false;
    bool clamped = false;    ///< off screen or behind: pinned to the edge, draw an arrow
    f32 arrow_rad = 0.0f;    ///< screen direction towards the target (atan2(dy, dx), +y down)
    f32 alpha = 0.0f;        ///< distance fade
    f32 distance = 0.0f;     ///< metres from the camera
};

/// Projects `world` with the camera. In front and inside the screen (minus `margin`): placed at
/// the projection. Otherwise, with clamp_to_edge, pinned to the screen edge along the direction
/// from the centre (behind the camera, including w ~ 0, the mirrored direction is used, so a
/// target behind on the right sticks to the right edge); without it, hidden.
[[nodiscard]] PromptPlacement place_world_prompt(const runtime::CameraView& camera,
                                                 const std::array<f32, 3>& world,
                                                 f32 width,
                                                 f32 height,
                                                 f32 margin,
                                                 f32 fade_start,
                                                 f32 fade_end,
                                                 bool clamp_to_edge);

/// Compass bearing (0 = -Z north, 90 = +X east) from `from` to `to`, 0..360.
[[nodiscard]] f32 bearing_deg(const std::array<f32, 3>& from, const std::array<f32, 3>& to) noexcept;

/// Horizontal position of `bearing` on a compass strip centred on `heading` showing `fov_deg`:
/// -0.5 (left edge) .. 0.5 (right edge); nullopt outside the visible range.
[[nodiscard]] std::optional<f32> compass_offset(f32 heading_deg, f32 bearing, f32 fov_deg) noexcept;

/// World XZ -> minimap UV (u right = +X, v down = +Z, so north -Z is up); not clamped.
[[nodiscard]] std::array<f32, 2> minimap_uv(const std::array<f32, 3>& world,
                                           const std::array<f32, 2>& world_min,
                                           const std::array<f32, 2>& world_max) noexcept;

/// Scene-relative .png path inside `scene_dir`; nullopt for empty, absolute, rooted or ".."
/// paths and other extensions.
[[nodiscard]] std::optional<std::filesystem::path> resolve_ui_image(const std::filesystem::path& scene_dir,
                                                                   std::string_view relative);

/// PNGs used by image / minimap nodes, uploaded once per path (failures cached too).
class UiImageCache {
public:
    [[nodiscard]] rhi::TextureHandle get(rhi::IRhiDevice& device,
                                         const std::filesystem::path& scene_dir,
                                         std::string_view relative);
    void destroy(rhi::IRhiDevice& device);

private:
    std::unordered_map<std::string, rhi::TextureHandle> textures_;
};

/// Everything a widget needs besides its laid-out node.
struct WidgetFrame {
    ImDrawList* list = nullptr;
    ImFont* font = nullptr;
    f32 scale = 1.0f; ///< pixels per virtual pixel
    f32 width = 0.0f;
    f32 height = 0.0f;
    runtime::CameraView camera{};
    bool subtitles = true;
    rhi::IRhiDevice* device = nullptr;
    UiImageCache* images = nullptr;
    std::filesystem::path scene_dir;
};

/// Draws image, compass, minimap, viewfinder, subtitle and worldPrompt nodes (others: no-op).
void draw_widget(const WidgetFrame& frame, const UiLayoutItem& item);

/// Shared text helpers (player_hud.cpp uses them too).
[[nodiscard]] ImU32 ui_color(const std::array<f32, 4>& c, f32 alpha_scale = 1.0f);
[[nodiscard]] ImVec2 ui_text_size(ImFont* font, f32 px, std::string_view text, f32 wrap);
/// Text with a soft drop shadow (readable on any background).
void ui_draw_text(ImDrawList* list, ImFont* font, f32 px, ImVec2 pos, const std::array<f32, 4>& color,
                  std::string_view text, f32 wrap = 0.0f);

} // namespace yr::player
