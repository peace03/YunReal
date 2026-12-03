#include "player_hud.hpp"

#include "yunreal/platform/user_store.hpp"

#include <imgui.h>
#include <imgui_freetype.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <system_error>

namespace yr::player {

namespace {

constexpr f32 kAtlasPixelSize = 24.0f; // baked size; Item::size scales from it
constexpr const char* kKoreanFont = "C:/Windows/Fonts/malgun.ttf";
constexpr const char* kEmojiFont = "C:/Windows/Fonts/seguiemj.ttf";
constexpr const char* kSymbolFont = "C:/Windows/Fonts/seguisym.ttf";

[[nodiscard]] bool file_exists(const char* path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

constexpr ImWchar kRockCodepoint = 0x1FAA8; // Emoji 13: absent from Windows 10 system fonts
constexpr int kRockPixels = 22;

[[nodiscard]] bool inside_polygon(std::span<const ImVec2> poly, f32 x, f32 y) {
    bool inside = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const ImVec2 a = poly[i];
        const ImVec2 b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

/// Paints a small boulder into the reserved atlas rect and registers it as U+1FAA8, only when no
/// loaded font supplied that code point (ECR-12). Must run after the atlas is built.
void add_rock_fallback(ImFontAtlas& atlas, int rect_id) {
    ImFont* font = atlas.Fonts[0];
    if (font->FindGlyphNoFallback(kRockCodepoint) != nullptr) {
        return;
    }
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
    const ImFontAtlasCustomRect* rect = atlas.GetCustomRectByIndex(rect_id);
    if (pixels == nullptr || !rect->IsPacked()) {
        return;
    }

    // Unit-square outline and the lit upper-left facet.
    static const ImVec2 kBody[] = {{0.04f, 0.76f}, {0.14f, 0.46f}, {0.32f, 0.22f},
                                   {0.57f, 0.14f}, {0.80f, 0.30f}, {0.96f, 0.64f},
                                   {0.90f, 0.84f}, {0.70f, 0.92f}, {0.20f, 0.90f}};
    static const ImVec2 kFacet[] = {{0.14f, 0.46f}, {0.32f, 0.22f}, {0.57f, 0.14f},
                                    {0.52f, 0.46f}, {0.34f, 0.56f}};
    constexpr int kSamples = 4; // per axis, for anti-aliased edges
    // Never write past the packed rect or the atlas buffer, whatever the packer returned.
    const int draw_w = std::min({kRockPixels, static_cast<int>(rect->Width),
                                 width - static_cast<int>(rect->X)});
    const int draw_h = std::min({kRockPixels, static_cast<int>(rect->Height),
                                 height - static_cast<int>(rect->Y)});
    for (int py = 0; py < draw_h; ++py) {
        for (int px = 0; px < draw_w; ++px) {
            int covered = 0;
            for (int s = 0; s < kSamples * kSamples; ++s) {
                const f32 u = (static_cast<f32>(px * kSamples + s % kSamples) + 0.5f) /
                              (kRockPixels * kSamples);
                const f32 v = (static_cast<f32>(py * kSamples + s / kSamples) + 0.5f) /
                              (kRockPixels * kSamples);
                covered += inside_polygon(kBody, u, v) ? 1 : 0;
            }
            const f32 u = (static_cast<f32>(px) + 0.5f) / kRockPixels;
            const f32 v = (static_cast<f32>(py) + 0.5f) / kRockPixels;
            const int shade = inside_polygon(kFacet, u, v) ? 180 : (v > 0.68f ? 100 : 138);
            unsigned char* out = pixels + (static_cast<std::size_t>(rect->Y + py) * width +
                                           static_cast<std::size_t>(rect->X + px)) * 4u;
            out[0] = static_cast<unsigned char>(shade + 8); // slightly warm grey
            out[1] = static_cast<unsigned char>(shade);
            out[2] = static_cast<unsigned char>(shade - 10);
            out[3] = static_cast<unsigned char>(covered * 255 / (kSamples * kSamples));
        }
    }

    ImVec2 uv0;
    ImVec2 uv1;
    atlas.CalcCustomRectUV(rect, &uv0, &uv1);
    const f32 scale = font->FontSize / kAtlasPixelSize; // the built-in fallback font is smaller
    const f32 min = 1.0f * scale;
    const f32 max = min + kRockPixels * scale;
    font->AddGlyph(nullptr, kRockCodepoint, min, min, max, max, uv0.x, uv0.y, uv1.x, uv1.y,
                   kAtlasPixelSize * scale);
    font->BuildLookupTable();
    font->FindGlyphNoFallback(kRockCodepoint)->Colored = 1; // keep its colors, like emoji
    atlas.TexPixelsUseColors = true;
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
    // Merge order is priority: color emoji first, then Segoe UI Symbol fills what it lacks
    // (e.g. U+2605, which seguiemj.ttf does not contain).
    static const ImWchar kSymbolRanges[] = {0x2600, 0x27BF, 0x1F300, 0x1FAFF, 0};
    for (const char* path : {kEmojiFont, kSymbolFont}) {
        if (!file_exists(path)) {
            continue;
        }
        ImFontConfig cfg{};
        cfg.MergeMode = true;
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_LoadColor;
        io.Fonts->AddFontFromFileTTF(path, kAtlasPixelSize, &cfg, kSymbolRanges);
    }
    const int rock_rect = io.Fonts->AddCustomRectRegular(kRockPixels, kRockPixels);
    if (io.Fonts->Build()) {
        add_rock_fallback(*io.Fonts, rock_rect);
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
                                      u32 height,
                                      f32 scale) {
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
        const f32 size = item.size * scale;
        const ImVec2 pos(item.x * scale, item.y * scale);
        const f32 shadow = std::max(1.0f, size / 16.0f);
        list->AddText(font, size, ImVec2(pos.x + shadow, pos.y + shadow),
                      IM_COL32(0, 0, 0, static_cast<int>(item.color[3] * 160.0f)),
                      item.text.c_str());
        list->AddText(font, size, pos, to_col(item.color, 1.0f), item.text.c_str());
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

std::optional<Result<std::filesystem::path>> process_screenshot_request(
    runtime::EngineRuntime& runtime,
    std::string_view project_name,
    PlayerHudOverlay* hud,
    u32 live_height) {
    auto* scripts = runtime.script_engine();
    const auto request = scripts != nullptr ? scripts->take_screenshot_request()
                                            : std::optional<script::ScriptScreenshotRequest>{};
    if (!request) {
        return std::nullopt;
    }
    auto dir = platform::resolve_screenshot_dir(project_name);
    if (!dir) {
        return std::unexpected(dir.error());
    }
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    const std::string stamp =
        std::format("{:%Y%m%d_%H%M%S}_{:03}", std::chrono::floor<std::chrono::seconds>(now), ms.count());
    std::filesystem::path path = *dir / (std::string(project_name) + "_" + stamp + ".png");

    runtime::EngineRuntime::CaptureOverlayFn overlay;
    if (!request->hide_ui && hud != nullptr && live_height > 0) {
        overlay = [hud, live_height](rhi::IRhiDevice& device, rhi::TextureHandle target, u32 w, u32 h) {
            return hud->render(device, target, rhi::Format::RGBA8_UNORM, w, h,
                               static_cast<f32>(h) / static_cast<f32>(live_height));
        };
    }
    if (auto r = runtime.capture_screenshot(request->width, request->height, path, overlay); !r) {
        return std::unexpected(r.error());
    }
    return path;
}

} // namespace yr::player
