#pragma once

#include "swapchain_blit.hpp"

#include "yunreal/camera/post_offset.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <optional>
#include <string>
#include <vector>

namespace yr::player {

/// User settings the player applies itself. Values come from settings.json through
/// script::is_valid_setting, so a hand-edited out-of-range value falls back to the default.
struct PlayerSettings {
    platform::WindowMode window_mode = platform::WindowMode::Windowed;
    u32 width = 0; ///< video.width / video.height in window units; 0 = not set
    u32 height = 0;
    bool vsync = true;
    u32 max_fps = 0; ///< 0 = unlimited
    f32 ui_scale = 1.0f;
    ColorFilter color_filter = ColorFilter::Off;
    ColorFilterMode color_filter_mode = ColorFilterMode::Simulate;
    f32 color_filter_strength = 1.0f;
    bool motion_blur = true; ///< false forces motion blur off whatever the scene volume says
    bool subtitles = true;
    f32 subtitle_size = 32.0f; ///< virtual pixels (1080p reference)
    f32 subtitle_background_opacity = 0.5f;
    f32 master_volume = 1.0f;
    camera::Comfort comfort; ///< camera.shake_strength, .head_bob_strength, .horizon_lock, .reticle, ...
    std::vector<std::string> toggle_actions; ///< input.toggle_actions; empty when unset or invalid
};

/// Defaults when `store` is null.
[[nodiscard]] PlayerSettings read_player_settings(const platform::UserStore* store);

/// Raw JSON of every key read_player_settings looks at; changes iff one of them changed.
[[nodiscard]] std::string settings_signature(const platform::UserStore* store);

/// nullopt when the filter is off (or strength 0): the present pass is skipped entirely.
[[nodiscard]] std::optional<ColorMatrix> color_filter_of(const PlayerSettings& s);

/// Window mode, size, VSync and color filter. `before` = previously applied settings; null on
/// the first call, which leaves the size alone (the window was created with the resolved size,
/// where --width/--height beat the settings).
void apply_display_settings(const PlayerSettings& now,
                            const PlayerSettings* before,
                            platform::IWindow& window,
                            rhi::IRhiDevice& device,
                            SwapchainBlitter& blitter);

} // namespace yr::player
