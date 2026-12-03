#pragma once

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

/// Lightweight text overlay for the windowed player: draws script HUD text (ctx.hudText) over the
/// swapchain backbuffer with an own Dear ImGui context (no SDL backend, no input).
/// Command state works without a device; rendering is a no-op until initialize() succeeded.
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

    PlayerHudOverlay() = default;
    ~PlayerHudOverlay();
    PlayerHudOverlay(const PlayerHudOverlay&) = delete;
    PlayerHudOverlay& operator=(const PlayerHudOverlay&) = delete;

    /// Creates the ImGui context, loads fonts (system Korean/emoji fonts, built-in fallback) and
    /// the RHI renderer.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root = {});
    void destroy(rhi::IRhiDevice& device);

    /// clear_all -> drop everything, remove -> drop id, otherwise upsert by id.
    void apply_commands(std::span<const script::ScriptHudCommand> commands);

    /// Draws all items over `target` (existing contents preserved). No-op when there are no
    /// items or the overlay is not initialized. `scale` maps framebuffer pixels to the target
    /// (screenshots at another resolution keep the HUD layout).
    [[nodiscard]] Result<void> render(rhi::IRhiDevice& device,
                                      rhi::TextureHandle target,
                                      rhi::Format format,
                                      u32 width,
                                      u32 height,
                                      f32 scale = 1.0f);

    [[nodiscard]] usize item_count() const noexcept {
        return items_.size();
    }
    [[nodiscard]] const Item* find(std::string_view id) const noexcept;

private:
    ImGuiContext* context_ = nullptr;
    editor::ImGuiRhiRenderer renderer_;
    std::vector<Item> items_; // insertion order = draw order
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
