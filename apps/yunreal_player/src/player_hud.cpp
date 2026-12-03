#include "player_hud.hpp"

#include <imgui.h>
#include <imgui_freetype.h>

#include <algorithm>
#include <system_error>

namespace yr::player {

namespace {

constexpr f32 kAtlasPixelSize = 24.0f; // baked size; Item::size scales from it
constexpr const char* kKoreanFont = "C:/Windows/Fonts/malgun.ttf";
constexpr const char* kEmojiFont = "C:/Windows/Fonts/seguiemj.ttf";

[[nodiscard]] bool file_exists(const char* path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

/// Missing fonts never fail: the ImGui default font stays (Hangul/emoji then render as '?').
void load_fonts(ImGuiIO& io) {
    bool has_base = false;
    if (file_exists(kKoreanFont)) {
        ImFontConfig cfg{};
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        has_base = io.Fonts->AddFontFromFileTTF(kKoreanFont, kAtlasPixelSize, &cfg,
                                                io.Fonts->GetGlyphRangesKorean()) != nullptr;
    }
    if (!has_base) {
        io.Fonts->AddFontDefault();
    }
    if (file_exists(kEmojiFont)) {
        static const ImWchar kEmojiRanges[] = {0x2600, 0x27BF, 0x1F300, 0x1FAFF, 0};
        ImFontConfig cfg{};
        cfg.MergeMode = true;
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_LoadColor;
        io.Fonts->AddFontFromFileTTF(kEmojiFont, kAtlasPixelSize, &cfg, kEmojiRanges);
    }
}

[[nodiscard]] ImU32 to_col(const std::array<f32, 4>& c, f32 alpha_scale) {
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(c[0], c[1], c[2], std::clamp(c[3] * alpha_scale, 0.0f, 1.0f)));
}

/// Makes `ctx` current for a scope and restores whatever context was current before
/// (e.g. the editor's), so the HUD never leaks its context into the host process.
class ScopedImGuiContext {
public:
    explicit ScopedImGuiContext(ImGuiContext* ctx) : prev_(ImGui::GetCurrentContext()) {
        if (ctx != nullptr) {
            ImGui::SetCurrentContext(ctx);
        }
    }
    ~ScopedImGuiContext() {
        ImGui::SetCurrentContext(prev_ == destroyed_ ? nullptr : prev_);
    }
    ScopedImGuiContext(const ScopedImGuiContext&) = delete;
    ScopedImGuiContext& operator=(const ScopedImGuiContext&) = delete;

    /// Destroys `ctx` (which may be current); the restore then skips it if it was `prev_`.
    void destroy(ImGuiContext* ctx) {
        destroyed_ = ctx;
        ImGui::DestroyContext(ctx);
    }

private:
    ImGuiContext* prev_;
    ImGuiContext* destroyed_ = nullptr;
};

} // namespace

PlayerHudOverlay::~PlayerHudOverlay() {
    if (context_ != nullptr) { // destroy() was not called (no device); release CPU state only
        ScopedImGuiContext scope(nullptr);
        scope.destroy(context_);
    }
}

Result<void> PlayerHudOverlay::initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root) {
    if (context_ != nullptr) {
        return {};
    }
    IMGUI_CHECKVERSION();
    ScopedImGuiContext scope(nullptr); // CreateContext() makes the new context current
    context_ = ImGui::CreateContext();
    if (context_ == nullptr) {
        return make_error(ErrorCode::Unknown, "Failed to create HUD Dear ImGui context.");
    }
    ImGui::SetCurrentContext(context_);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DisplaySize = ImVec2(1.0f, 1.0f);
    load_fonts(io);

    if (auto r = renderer_.initialize(device, shader_root); !r) {
        scope.destroy(context_);
        context_ = nullptr;
        return std::unexpected(r.error());
    }
    return {};
}

void PlayerHudOverlay::destroy(rhi::IRhiDevice& device) {
    ScopedImGuiContext scope(context_);
    if (renderer_.is_initialized()) {
        renderer_.destroy(device);
    }
    if (context_ != nullptr) {
        scope.destroy(context_);
        context_ = nullptr;
    }
}

void PlayerHudOverlay::apply_commands(std::span<const script::ScriptHudCommand> commands) {
    for (const auto& cmd : commands) {
        if (cmd.clear_all) {
            items_.clear();
            continue;
        }
        auto it = std::ranges::find(items_, cmd.id, &Item::id);
        if (cmd.remove) {
            if (it != items_.end()) {
                items_.erase(it);
            }
            continue;
        }
        if (it == items_.end()) {
            items_.emplace_back();
            it = std::prev(items_.end());
            it->id = cmd.id;
        }
        it->text = cmd.text;
        it->x = cmd.x;
        it->y = cmd.y;
        it->size = cmd.size;
        it->color = cmd.color;
    }
}

const PlayerHudOverlay::Item* PlayerHudOverlay::find(std::string_view id) const noexcept {
    const auto it = std::ranges::find(items_, id, &Item::id);
    return it == items_.end() ? nullptr : &*it;
}

Result<void> PlayerHudOverlay::render(rhi::IRhiDevice& device,
                                      rhi::TextureHandle target,
                                      rhi::Format format,
                                      u32 width,
                                      u32 height) {
    if (items_.empty() || context_ == nullptr || !renderer_.is_initialized()) {
        return {};
    }
    ScopedImGuiContext scope(context_);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<f32>(width), static_cast<f32>(height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;

    ImGui::NewFrame();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    for (const auto& item : items_) {
        const f32 shadow = std::max(1.0f, item.size / 16.0f);
        list->AddText(font, item.size, ImVec2(item.x + shadow, item.y + shadow),
                      IM_COL32(0, 0, 0, static_cast<int>(item.color[3] * 160.0f)),
                      item.text.c_str());
        list->AddText(font, item.size, ImVec2(item.x, item.y), to_col(item.color, 1.0f),
                      item.text.c_str());
    }
    ImGui::Render();

    auto stats = renderer_.render_frame(device, target, format, width, height,
                                        ImGui::GetDrawData(),
                                        {.rgba = {0, 0, 0, 0}, .should_clear = false});
    if (!stats) {
        return std::unexpected(stats.error());
    }
    return {};
}

} // namespace yr::player
