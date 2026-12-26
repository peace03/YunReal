#include "player_settings.hpp"

#include "yunreal/script/script_engine.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <string_view>

namespace yr::player {

namespace {

constexpr std::array<std::string_view, 22> kWatchedKeys = {
    "video.window_mode", "video.width", "video.height", "video.vsync", "video.max_fps", "ui.scale",
    "accessibility.color_filter", "accessibility.color_filter_mode", "accessibility.color_filter_strength",
    "accessibility.motion_blur", "subtitle.enabled", "subtitle.size", "subtitle.background_opacity",
    "audio.master_volume", "input.toggle_actions",
    "camera.shake_strength", "camera.head_bob_strength", "camera.horizon_lock", "camera.reticle", "camera.speed_vignette",
    "camera.fov", "camera.fov_kick_cap",
};

/// The stored value when present and valid for `key`.
template <class T>
[[nodiscard]] std::optional<T> setting(const platform::UserStore* store, std::string_view key) {
    if (store == nullptr) {
        return std::nullopt;
    }
    const auto raw = store->get_setting(key);
    if (!raw || !script::is_valid_setting(key, *raw)) {
        return std::nullopt;
    }
    T value{};
    if (glz::read_json(value, *raw)) {
        return std::nullopt;
    }
    return value;
}

template <class T>
void read(const platform::UserStore* store, std::string_view key, T& out) {
    if (auto v = setting<T>(store, key)) {
        out = std::move(*v);
    }
}

} // namespace

PlayerSettings read_player_settings(const platform::UserStore* store) {
    PlayerSettings s;
    if (const auto mode = setting<std::string>(store, "video.window_mode")) {
        s.window_mode = *mode == "borderless"   ? platform::WindowMode::Borderless
                        : *mode == "fullscreen" ? platform::WindowMode::Fullscreen
                                                : platform::WindowMode::Windowed;
    }
    if (const auto w = setting<f64>(store, "video.width")) s.width = static_cast<u32>(*w);
    if (const auto h = setting<f64>(store, "video.height")) s.height = static_cast<u32>(*h);
    read(store, "video.vsync", s.vsync);
    if (const auto fps = setting<f64>(store, "video.max_fps")) s.max_fps = static_cast<u32>(*fps);
    read(store, "ui.scale", s.ui_scale);
    if (const auto f = setting<std::string>(store, "accessibility.color_filter")) {
        s.color_filter = *f == "protanopia"     ? ColorFilter::Protanopia
                         : *f == "deuteranopia" ? ColorFilter::Deuteranopia
                         : *f == "tritanopia"   ? ColorFilter::Tritanopia
                                                : ColorFilter::Off;
    }
    if (const auto m = setting<std::string>(store, "accessibility.color_filter_mode")) {
        s.color_filter_mode = *m == "correct" ? ColorFilterMode::Correct : ColorFilterMode::Simulate;
    }
    read(store, "accessibility.color_filter_strength", s.color_filter_strength);
    read(store, "accessibility.motion_blur", s.motion_blur);
    read(store, "subtitle.enabled", s.subtitles);
    read(store, "subtitle.size", s.subtitle_size);
    read(store, "subtitle.background_opacity", s.subtitle_background_opacity);
    read(store, "audio.master_volume", s.master_volume);
    read(store, "input.toggle_actions", s.toggle_actions);
    read(store, "camera.shake_strength", s.comfort.shake);
    read(store, "camera.head_bob_strength", s.comfort.head_bob);
    read(store, "camera.horizon_lock", s.comfort.horizon_lock);
    read(store, "camera.reticle", s.comfort.reticle);
    read(store, "camera.speed_vignette", s.comfort.speed_vignette);
    read(store, "camera.fov", s.comfort.fov_deg);
    read(store, "camera.fov_kick_cap", s.comfort.fov_kick_cap_deg);
    return s;
}

std::string settings_signature(const platform::UserStore* store) {
    std::string sig = "v1"; // never equal to the empty "nothing applied yet" state
    for (const std::string_view key : kWatchedKeys) {
        sig += '\x1f';
        if (store != nullptr) {
            sig += store->get_setting(key).value_or("");
        }
    }
    return sig;
}

std::optional<ColorMatrix> color_filter_of(const PlayerSettings& s) {
    if (s.color_filter == ColorFilter::Off || s.color_filter_strength <= 0.0f) {
        return std::nullopt;
    }
    return color_filter_matrix(s.color_filter, s.color_filter_mode, s.color_filter_strength);
}

void apply_display_settings(const PlayerSettings& now,
                            const PlayerSettings* before,
                            platform::IWindow& window,
                            rhi::IRhiDevice& device,
                            SwapchainBlitter& blitter) {
    if (before != nullptr && now.width > 0u && now.height > 0u &&
        (now.width != before->width || now.height != before->height)) {
        window.set_size(now.width, now.height);
    }
    window.set_window_mode(now.window_mode);
    device.set_vsync(now.vsync);
    blitter.set_color_filter(color_filter_of(now));
}

} // namespace yr::player
