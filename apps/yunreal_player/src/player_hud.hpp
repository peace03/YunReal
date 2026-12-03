#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/script/script_engine.hpp"

#include <array>
#include <filesystem>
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
    /// items or the overlay is not initialized.
    [[nodiscard]] Result<void> render(rhi::IRhiDevice& device,
                                      rhi::TextureHandle target,
                                      rhi::Format format,
                                      u32 width,
                                      u32 height);

    [[nodiscard]] usize item_count() const noexcept {
        return items_.size();
    }
    [[nodiscard]] const Item* find(std::string_view id) const noexcept;

private:
    ImGuiContext* context_ = nullptr;
    editor::ImGuiRhiRenderer renderer_;
    std::vector<Item> items_; // insertion order = draw order
};

} // namespace yr::player
