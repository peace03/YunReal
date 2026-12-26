#include "player_hud.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/platform/user_store.hpp"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <chrono>
#include <format>
#include <system_error>

namespace yr::player {

namespace {

constexpr f32 kToastFontSize = 26.0f; // virtual pixels
constexpr f32 kToastFade = 0.4f;      // seconds of fade in / out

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

/// Panel background and text content of a laid-out node; widgets draw the rest.
void draw_basic(ImDrawList* list, ImFont* font, const UiLayoutItem& item, f32 scale) {
    const UiNode& n = *item.node;
    const UiRect& r = item.rect;
    if (n.background[3] > 0.0f && n.type != "subtitle" && n.type != "worldPrompt") { // widgets own those
        list->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), ui_color(n.background, 1.0f),
                            n.corner_radius * scale);
    }
    if (n.type != "text" || n.text.empty()) {
        return;
    }
    const f32 px = n.font_size * scale;
    const f32 pad = n.padding * scale;
    const f32 wrap = n.wrap_width * scale;
    const ImVec2 size = ui_text_size(font, px, n.text, wrap);
    const f32 free = r.w - 2.0f * pad - size.x;
    const f32 x = r.x + pad + (n.align == "center" ? free * 0.5f : n.align == "end" ? free : 0.0f);
    ui_draw_text(list, font, px, ImVec2(x, r.y + pad), n.color, n.text, wrap);
}

/// subtitle.* settings override the script's subtitle styling (accessibility wins).
void restyle_subtitles(UiNode& n, const HudOptions& o) {
    if (n.type == "subtitle") {
        n.font_size = o.subtitle_size;
        n.background = {0.0f, 0.0f, 0.0f, o.subtitle_background_opacity};
        n.wrap_width = n.wrap_width > 0.0f ? n.wrap_width : 1400.0f;
        n.padding = n.padding > 0.0f ? n.padding : 12.0f;
    }
    for (UiNode& child : n.children) restyle_subtitles(child, o);
}

void request_tree(UiFontCache& fonts, const UiNode& n, f32 scale) {
    if (!n.text.empty()) fonts.request(n.text, n.font_size * scale);
    for (const UiMarker& m : n.markers) {
        if (!m.label.empty()) fonts.request(m.label, n.font_size * scale);
    }
    for (const UiNode& child : n.children) request_tree(fonts, child, scale);
}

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
    (void)fonts_.build_if_needed(*io.Fonts); // initial atlas: Latin-1 + Hangul jamo

    if (auto r = renderer_.initialize(device, shader_root); !r) {
        scope.destroy(context_);
        context_ = nullptr;
        return std::unexpected(r.error());
    }
    return {};
}

void PlayerHudOverlay::destroy(rhi::IRhiDevice& device) {
    images_.destroy(device);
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

u32 PlayerHudOverlay::apply_ui_commands(std::span<const script::ScriptUiCommand> commands) {
    using Kind = script::ScriptUiCommand::Kind;
    u32 rejected = 0;
    for (const auto& cmd : commands) {
        if (cmd.kind == Kind::Clear) {
            trees_.clear();
        } else if (cmd.kind == Kind::Remove) {
            std::erase_if(trees_, [&](const UiTree& t) { return t.id == cmd.id; });
        } else if (cmd.kind == Kind::Toast) {
            if (toasts_.size() >= kMaxToasts) {
                toasts_.erase(toasts_.begin()); // the oldest makes room
            }
            toasts_.push_back({.text = cmd.json, .seconds = cmd.seconds});
        } else if (auto tree = parse_ui_tree(cmd.json); !tree) {
            ++rejected;
            yr::log_warn("ctx.ui.draw('" + cmd.id + "') rejected: " + describe(tree.error()));
        } else if (auto it = std::ranges::find(trees_, cmd.id, &UiTree::id); it != trees_.end()) {
            it->root = std::move(*tree);
        } else if (trees_.size() >= kMaxUiTrees) {
            ++rejected;
            yr::log_warn("ctx.ui.draw('" + cmd.id + "') rejected: more than " + std::to_string(kMaxUiTrees) +
                         " trees (remove unused ones)");
        } else {
            trees_.push_back({.id = cmd.id, .root = std::move(*tree)});
        }
    }
    return rejected;
}

const PlayerHudOverlay::UiTree* PlayerHudOverlay::find_ui_tree(std::string_view id) const noexcept {
    const auto it = std::ranges::find(trees_, id, &UiTree::id);
    return it == trees_.end() ? nullptr : &*it;
}

void PlayerHudOverlay::update(const HudFrameContext& frame) {
    frame_ = frame;
    const f32 dt = std::isfinite(frame.dt) ? std::max(0.0f, frame.dt) : 0.0f;
    for (Toast& t : toasts_) t.age += dt;
    std::erase_if(toasts_, [](const Toast& t) { return t.age >= t.seconds; });
}

bool PlayerHudOverlay::font_has_glyph(char32_t codepoint) const {
    if (context_ == nullptr) {
        return false;
    }
    ScopedImGuiContext scope(context_);
    const ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    if (atlas->Fonts.empty()) {
        return false;
    }
    ImFont* font = atlas->Fonts[0];
    ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
    return baked != nullptr && baked->FindGlyphNoFallback(static_cast<ImWchar>(codepoint)) != nullptr;
}

void PlayerHudOverlay::request_glyphs(u32 width, u32 height, f32 scale) {
    for (const auto& item : items_) fonts_.request(item.text, item.size * scale);
    const f32 ui = ui_scale_for(width, height, options_.ui_scale);
    for (auto& tree : trees_) {
        restyle_subtitles(tree.root, options_);
        request_tree(fonts_, tree.root, ui);
    }
    for (const auto& toast : toasts_) fonts_.request(toast.text, kToastFontSize * ui);
}

Result<void> PlayerHudOverlay::render(rhi::IRhiDevice& device,
                                      rhi::TextureHandle target,
                                      rhi::Format format,
                                      u32 width,
                                      u32 height,
                                      f32 scale) {
    if (!has_content() || context_ == nullptr || !renderer_.is_initialized() || width == 0u || height == 0u) {
        return {};
    }
    ScopedImGuiContext scope(context_);
    ImGuiIO& io = ImGui::GetIO();
    request_glyphs(width, height, scale);
    if (fonts_.build_if_needed(*io.Fonts)) {
        if (auto r = renderer_.rebuild_font_atlas(device); !r) {
            return r;
        }
    }
    io.DisplaySize = ImVec2(static_cast<f32>(width), static_cast<f32>(height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;

    ImGui::NewFrame();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    for (const auto& item : items_) {
        if (script_hidden_) break; // item 239
        ui_draw_text(list, font, item.size * scale, ImVec2(item.x * scale, item.y * scale), item.color, item.text);
    }

    const f32 ui = ui_scale_for(width, height, options_.ui_scale);
    const UiTextMeasure measure = [font](std::string_view text, f32 px, f32 wrap) {
        const ImVec2 s = ui_text_size(font, px, text, wrap);
        return std::array<f32, 2>{s.x, s.y};
    };
    const UiRect screen{0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height)};
    std::vector<UiLayoutItem> laid_out;
    const WidgetFrame widgets{.list = list,
                              .font = font,
                              .scale = ui,
                              .width = screen.w,
                              .height = screen.h,
                              .camera = camera_,
                              .subtitles = options_.subtitles,
                              .device = &device,
                              .images = &images_,
                              .scene_dir = frame_.scene_dir};
    for (const auto& tree : trees_) {
        if (script_hidden_ && tree.id != kSequenceTree) continue;
        laid_out.clear();
        layout_ui(tree.root, screen, ui, measure, laid_out);
        for (const auto& item : laid_out) {
            draw_basic(list, font, item, ui);
            draw_widget(widgets, item);
        }
    }

    // Item 195 interaction reticle (screen centre).
    const HandIcon icon = hand_icon_ == HandIcon::None && center_dot_ ? HandIcon::Dot : hand_icon_;
    if (icon != HandIcon::None && !script_hidden_) {
        const ImVec2 c(0.5f * static_cast<f32>(width), 0.5f * static_cast<f32>(height));
        const ImU32 white = ui_color({1.0f, 1.0f, 1.0f, 0.85f});
        const ImU32 shade = ui_color({0.0f, 0.0f, 0.0f, 0.45f});
        if (icon == HandIcon::Dot) {
            list->AddCircleFilled(c, 3.5f * ui, shade);
            list->AddCircleFilled(c, 2.2f * ui, white);
        } else {
            // Palm + four fingers (open) or a fist (grab).
            const bool open = icon == HandIcon::Open;
            const f32 r = 7.0f * ui;
            list->AddCircleFilled(ImVec2(c.x, c.y + 3.0f * ui), r + 1.5f * ui, shade);
            list->AddCircleFilled(ImVec2(c.x, c.y + 3.0f * ui), r, white);
            for (int i = 0; i < 4; ++i) {
                const f32 x = c.x + (static_cast<f32>(i) - 1.5f) * 3.6f * ui;
                const f32 top = c.y - (open ? (i == 1 || i == 2 ? 11.0f : 9.0f) : 2.5f) * ui;
                list->AddLine(ImVec2(x, c.y), ImVec2(x, top), shade, 3.6f * ui);
                list->AddLine(ImVec2(x, c.y), ImVec2(x, top), white, 2.2f * ui);
            }
            if (open) {
                list->AddLine(ImVec2(c.x - 6.5f * ui, c.y + 4.0f * ui), ImVec2(c.x - 11.0f * ui, c.y - 1.0f * ui), white, 2.2f * ui);
            }
        }
    }

    // Toasts: newest at the bottom of a stack hugging the top-right corner.
    f32 y = 24.0f * ui;
    for (const Toast& t : toasts_) {
        const f32 alpha = std::clamp(std::min(t.age, t.seconds - t.age) / kToastFade, 0.0f, 1.0f);
        const f32 px = kToastFontSize * ui;
        const f32 pad = 12.0f * ui;
        const ImVec2 s = ui_text_size(font, px, t.text, 520.0f * ui);
        const ImVec2 p0(static_cast<f32>(width) - 24.0f * ui - s.x - 2.0f * pad, y);
        const ImVec2 p1(p0.x + s.x + 2.0f * pad, y + s.y + 2.0f * pad);
        list->AddRectFilled(p0, p1, ui_color({0.05f, 0.06f, 0.08f, 0.75f}, alpha), 8.0f * ui);
        ui_draw_text(list, font, px, ImVec2(p0.x + pad, p0.y + pad), {1.0f, 1.0f, 1.0f, alpha}, t.text, 520.0f * ui);
        y = p1.y + 8.0f * ui;
    }
    ImGui::Render();

    auto stats = renderer_.render_frame(device, target, format, width, height, ImGui::GetDrawData(),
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
        overlay = [hud, live_height, &runtime](rhi::IRhiDevice& device, rhi::TextureHandle target, u32 w, u32 h) {
            hud->set_camera(runtime.camera_view()); // the capture's own aspect ratio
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
