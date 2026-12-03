#include "player_ui_widgets.hpp"

#include "player_options.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <numbers>

namespace yr::player {

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kBehindW = 1e-4f; // clip.w at or below this counts as behind the camera

[[nodiscard]] std::array<f32, 4> transform(const std::array<f32, 16>& m, const std::array<f32, 3>& p) noexcept {
    std::array<f32, 4> out{};
    for (int r = 0; r < 4; ++r) {
        out[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]; // column-major
    }
    return out;
}

[[nodiscard]] f32 wrap180(f32 deg) noexcept {
    deg = std::fmod(deg + 180.0f, 360.0f);
    return (deg < 0.0f ? deg + 360.0f : deg) - 180.0f;
}

[[nodiscard]] ImVec2 rotate(ImVec2 v, f32 rad) noexcept {
    const f32 c = std::cos(rad);
    const f32 s = std::sin(rad);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

/// Filled triangle pointing along `rad` (screen space, +y down) centred on `at`.
void arrow(ImDrawList* list, ImVec2 at, f32 rad, f32 size, ImU32 col) {
    const ImVec2 tip = rotate({size, 0.0f}, rad);
    const ImVec2 l = rotate({-size * 0.6f, -size * 0.6f}, rad);
    const ImVec2 r = rotate({-size * 0.6f, size * 0.6f}, rad);
    list->AddTriangleFilled({at.x + tip.x, at.y + tip.y}, {at.x + l.x, at.y + l.y}, {at.x + r.x, at.y + r.y}, col);
}

void draw_prompt(const WidgetFrame& f, const UiNode& n) {
    const f32 margin = 48.0f * f.scale;
    const PromptPlacement p =
        place_world_prompt(f.camera, n.world_pos, f.width, f.height, margin, n.fade_start, n.fade_end, n.clamp_to_edge);
    if (!p.visible || p.alpha <= 0.0f) {
        return;
    }
    const f32 px = n.font_size * f.scale;
    const f32 pad = std::max(n.padding, 8.0f) * f.scale;
    const ImVec2 s = ui_text_size(f.font, px, n.text, n.wrap_width * f.scale);
    const ImVec2 p0(p.x - s.x * 0.5f - pad, p.y - s.y * 0.5f - pad);
    const ImVec2 p1(p.x + s.x * 0.5f + pad, p.y + s.y * 0.5f + pad);
    const std::array<f32, 4> bg = n.background[3] > 0.0f ? n.background : std::array<f32, 4>{0.0f, 0.0f, 0.0f, 0.55f};
    f.list->AddRectFilled(p0, p1, ui_color(bg, p.alpha), std::max(n.corner_radius, 6.0f) * f.scale);
    ui_draw_text(f.list, f.font, px, {p0.x + pad, p0.y + pad}, {n.color[0], n.color[1], n.color[2], n.color[3] * p.alpha},
                 n.text, n.wrap_width * f.scale);
    if (p.clamped) {
        const f32 reach = std::max(s.x, s.y) * 0.5f + pad + 14.0f * f.scale;
        arrow(f.list, {p.x + std::cos(p.arrow_rad) * reach, p.y + std::sin(p.arrow_rad) * reach}, p.arrow_rad,
              12.0f * f.scale, ui_color(n.color, p.alpha));
    }
}

void draw_compass(const WidgetFrame& f, const UiNode& n, const UiRect& r) {
    const ImVec2 a(r.x, r.y);
    const ImVec2 b(r.x + r.w, r.y + r.h);
    const std::array<f32, 4> bg = n.background[3] > 0.0f ? n.background : std::array<f32, 4>{0.0f, 0.0f, 0.0f, 0.4f};
    f.list->AddRectFilled(a, b, ui_color(bg), n.corner_radius * f.scale);
    f.list->PushClipRect(a, b, true);
    const f32 heading = f.camera.heading_deg;
    const f32 px = std::min(n.font_size * f.scale, r.h * 0.6f);
    static constexpr const char* kCardinals[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    for (int deg = 0; deg < 360; deg += 15) {
        const auto off = compass_offset(heading, static_cast<f32>(deg), n.fov_deg);
        if (!off) continue;
        const f32 x = r.x + (0.5f + *off) * r.w;
        if (deg % 45 == 0) {
            const char* label = kCardinals[deg / 45];
            const ImVec2 s = ui_text_size(f.font, px, label, 0.0f);
            ui_draw_text(f.list, f.font, px, {x - s.x * 0.5f, r.y + (r.h - s.y) * 0.5f},
                         deg == 0 ? std::array<f32, 4>{1.0f, 0.35f, 0.3f, 1.0f} : n.color, label);
        } else {
            f.list->AddLine({x, r.y + r.h * 0.7f}, {x, r.y + r.h}, ui_color(n.color, 0.6f), std::max(1.0f, f.scale));
        }
    }
    for (const UiMarker& m : n.markers) {
        if (const auto off = compass_offset(heading, bearing_deg(f.camera.position, m.world_pos), n.fov_deg)) {
            arrow(f.list, {r.x + (0.5f + *off) * r.w, r.y + r.h * 0.2f}, kPi * 0.5f, 7.0f * f.scale, ui_color(m.color));
        }
    }
    f.list->PopClipRect();
    f.list->AddLine({r.x + r.w * 0.5f, r.y}, {r.x + r.w * 0.5f, r.y + r.h * 0.25f}, ui_color(n.color), 2.0f * f.scale);
}

void draw_minimap(const WidgetFrame& f, const UiNode& n, const UiRect& r) {
    const ImVec2 a(r.x, r.y);
    const ImVec2 b(r.x + r.w, r.y + r.h);
    f.list->AddRectFilled(a, b, ui_color({0.0f, 0.0f, 0.0f, 0.5f}), n.corner_radius * f.scale);
    if (f.device != nullptr && f.images != nullptr && !n.image.empty()) {
        if (const auto tex = f.images->get(*f.device, f.scene_dir, n.image); tex.is_valid()) {
            f.list->AddImage(editor::ImGuiRhiRenderer::encode_texture_id(tex), a, b, {0, 0}, {1, 1}, ui_color(n.color));
        }
    }
    f.list->PushClipRect(a, b, true);
    auto to_screen = [&](const std::array<f32, 3>& w) {
        const auto uv = minimap_uv(w, n.world_min, n.world_max);
        return ImVec2(r.x + uv[0] * r.w, r.y + uv[1] * r.h);
    };
    for (const UiMarker& m : n.markers) {
        f.list->AddCircleFilled(to_screen(m.world_pos), 5.0f * f.scale, ui_color(m.color));
    }
    // Player: heading 0 (north) points up the map.
    const f32 rad = (f.camera.heading_deg - 90.0f) * kPi / 180.0f;
    arrow(f.list, to_screen(f.camera.position), rad, 9.0f * f.scale, ui_color({1.0f, 0.85f, 0.2f, 1.0f}));
    f.list->PopClipRect();
    f.list->AddRect(a, b, ui_color(n.color, 0.8f), n.corner_radius * f.scale, 0, std::max(1.0f, 2.0f * f.scale));
}

void draw_viewfinder(const WidgetFrame& f, const UiNode& n, const UiRect& r) {
    const ImU32 col = ui_color(n.color, 0.7f);
    const f32 t = std::max(1.0f, f.scale);
    if (n.grid) {
        for (int i = 1; i < 3; ++i) {
            const f32 x = r.x + r.w * static_cast<f32>(i) / 3.0f;
            const f32 y = r.y + r.h * static_cast<f32>(i) / 3.0f;
            f.list->AddLine({x, r.y}, {x, r.y + r.h}, col, t);
            f.list->AddLine({r.x, y}, {r.x + r.w, y}, col, t);
        }
    }
    const ImVec2 c(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
    if (n.horizon) {
        // Level line counter-rotated by the camera roll: horizontal when the horizon is level.
        const ImVec2 d = rotate({r.w * 0.12f, 0.0f}, -f.camera.roll_deg * kPi / 180.0f);
        const bool level = std::abs(wrap180(f.camera.roll_deg)) < 0.5f;
        f.list->AddLine({c.x - d.x, c.y - d.y}, {c.x + d.x, c.y + d.y},
                        level ? ui_color({0.4f, 1.0f, 0.5f, 0.9f}) : col, 2.0f * t);
    }
    // Focus frame: four corner brackets around the centre.
    const f32 hw = r.w * 0.1f;
    const f32 hh = r.h * 0.1f;
    const f32 l = std::min(hw, hh) * 0.35f;
    for (const f32 sx : {-1.0f, 1.0f}) {
        for (const f32 sy : {-1.0f, 1.0f}) {
            const ImVec2 k(c.x + sx * hw, c.y + sy * hh);
            f.list->AddLine(k, {k.x - sx * l, k.y}, col, 2.0f * t);
            f.list->AddLine(k, {k.x, k.y - sy * l}, col, 2.0f * t);
        }
    }
}

} // namespace

PromptPlacement place_world_prompt(const runtime::CameraView& camera,
                                   const std::array<f32, 3>& world,
                                   f32 width,
                                   f32 height,
                                   f32 margin,
                                   f32 fade_start,
                                   f32 fade_end,
                                   bool clamp_to_edge) {
    PromptPlacement p;
    const f32 dx = world[0] - camera.position[0];
    const f32 dy = world[1] - camera.position[1];
    const f32 dz = world[2] - camera.position[2];
    p.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    p.alpha = p.distance <= fade_start ? 1.0f
              : p.distance >= fade_end ? 0.0f
                                       : 1.0f - (p.distance - fade_start) / std::max(fade_end - fade_start, 1e-3f);
    const auto clip = transform(camera.view_proj, world);
    const bool behind = clip[3] <= kBehindW;
    const f32 half_w = width * 0.5f;
    const f32 half_h = height * 0.5f;
    // Offset from the screen centre in pixels (+y down). Behind the camera the perspective divide
    // mirrors the direction, so the undivided clip x/y is used instead.
    f32 ox = (behind ? clip[0] : clip[0] / clip[3]) * half_w;
    f32 oy = (behind ? -clip[1] : -clip[1] / clip[3]) * half_h;
    const f32 lim_x = std::max(half_w - margin, 1.0f);
    const f32 lim_y = std::max(half_h - margin, 1.0f);
    const bool inside = !behind && std::abs(ox) <= lim_x && std::abs(oy) <= lim_y;
    if (!inside) {
        if (!clamp_to_edge) {
            return p; // visible = false
        }
        if (std::abs(ox) < 1e-6f && std::abs(oy) < 1e-6f) {
            oy = 1.0f; // straight behind: bottom centre
        }
        const f32 t = std::min(std::abs(ox) > 1e-6f ? lim_x / std::abs(ox) : FLT_MAX,
                               std::abs(oy) > 1e-6f ? lim_y / std::abs(oy) : FLT_MAX);
        p.arrow_rad = std::atan2(oy, ox);
        ox *= t;
        oy *= t;
        p.clamped = true;
    }
    p.x = half_w + ox;
    p.y = half_h + oy;
    p.visible = true;
    return p;
}

f32 bearing_deg(const std::array<f32, 3>& from, const std::array<f32, 3>& to) noexcept {
    const f32 deg = std::atan2(to[0] - from[0], -(to[2] - from[2])) * 180.0f / kPi;
    return deg < 0.0f ? deg + 360.0f : deg;
}

std::optional<f32> compass_offset(f32 heading_deg, f32 bearing, f32 fov_deg) noexcept {
    const f32 delta = wrap180(bearing - heading_deg);
    if (std::abs(delta) > fov_deg * 0.5f) {
        return std::nullopt;
    }
    return delta / fov_deg;
}

std::array<f32, 2> minimap_uv(const std::array<f32, 3>& world,
                              const std::array<f32, 2>& world_min,
                              const std::array<f32, 2>& world_max) noexcept {
    return {(world[0] - world_min[0]) / (world_max[0] - world_min[0]),
            (world[2] - world_min[1]) / (world_max[1] - world_min[1])};
}

std::optional<std::filesystem::path> resolve_ui_image(const std::filesystem::path& scene_dir,
                                                      std::string_view relative) {
    const std::filesystem::path rel = path_from_utf8(relative);
    if (relative.empty() || scene_dir.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        return std::nullopt;
    }
    for (const auto& part : rel) {
        if (part == "..") return std::nullopt;
    }
    std::string ext = path_to_utf8(rel.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext != ".png") {
        return std::nullopt;
    }
    return scene_dir / rel;
}

rhi::TextureHandle UiImageCache::get(rhi::IRhiDevice& device, const std::filesystem::path& scene_dir,
                                     std::string_view relative) {
    const auto path = resolve_ui_image(scene_dir, relative);
    const std::string key = path ? path_to_utf8(*path) : std::string(relative);
    if (const auto it = textures_.find(key); it != textures_.end()) {
        return it->second;
    }
    rhi::TextureHandle handle{};
    if (!path) {
        yr::log_warn("ui image rejected (scene-relative .png without '..' required): " + std::string(relative));
    } else if (auto image = asset::load_image_rgba8(key); !image) {
        yr::log_warn("ui image skipped: " + describe(image.error()));
    } else if (auto tex = device.create_texture({.width = image->width,
                                                 .height = image->height,
                                                 .format = rhi::Format::RGBA8_UNORM,
                                                 .debug_name = "ui_image"});
               tex) {
        if (device.upload_texture(*tex, image->pixels)) {
            handle = *tex;
        } else {
            device.destroy_texture(*tex);
        }
    }
    textures_.emplace(key, handle); // failures too: never retry every frame
    return handle;
}

void UiImageCache::destroy(rhi::IRhiDevice& device) {
    for (const auto& [key, tex] : textures_) {
        if (tex.is_valid()) device.destroy_texture(tex);
    }
    textures_.clear();
}

ImU32 ui_color(const std::array<f32, 4>& c, f32 alpha_scale) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(std::clamp(c[0], 0.0f, 1.0f), std::clamp(c[1], 0.0f, 1.0f),
                                                 std::clamp(c[2], 0.0f, 1.0f),
                                                 std::clamp(c[3] * alpha_scale, 0.0f, 1.0f)));
}

ImVec2 ui_text_size(ImFont* font, f32 px, std::string_view text, f32 wrap) {
    return font->CalcTextSizeA(px, FLT_MAX, wrap, text.data(), text.data() + text.size());
}

void ui_draw_text(ImDrawList* list, ImFont* font, f32 px, ImVec2 pos, const std::array<f32, 4>& color,
                  std::string_view text, f32 wrap) {
    const f32 shadow = std::max(1.0f, px / 16.0f);
    const char* b = text.data();
    const char* e = b + text.size();
    list->AddText(font, px, ImVec2(pos.x + shadow, pos.y + shadow),
                  IM_COL32(0, 0, 0, static_cast<int>(std::clamp(color[3], 0.0f, 1.0f) * 160.0f)), b, e, wrap);
    list->AddText(font, px, pos, ui_color(color), b, e, wrap);
}

void draw_widget(const WidgetFrame& f, const UiLayoutItem& item) {
    const UiNode& n = *item.node;
    const UiRect& r = item.rect;
    if (n.type == "worldPrompt") {
        if (f.camera.valid) draw_prompt(f, n);
    } else if (n.type == "compass") {
        draw_compass(f, n, r);
    } else if (n.type == "minimap") {
        draw_minimap(f, n, r);
    } else if (n.type == "viewfinder") {
        draw_viewfinder(f, n, r);
    } else if (n.type == "image" && f.device != nullptr && f.images != nullptr) {
        if (const auto tex = f.images->get(*f.device, f.scene_dir, n.image); tex.is_valid()) {
            f.list->AddImage(editor::ImGuiRhiRenderer::encode_texture_id(tex), {r.x, r.y}, {r.x + r.w, r.y + r.h},
                             {0, 0}, {1, 1}, ui_color(n.color));
        }
    } else if (n.type == "subtitle" && f.subtitles && !n.text.empty()) {
        if (n.background[3] > 0.0f) {
            f.list->AddRectFilled({r.x, r.y}, {r.x + r.w, r.y + r.h}, ui_color(n.background), n.corner_radius * f.scale);
        }
        const f32 px = n.font_size * f.scale;
        const f32 pad = n.padding * f.scale;
        const f32 wrap = n.wrap_width * f.scale;
        const ImVec2 s = ui_text_size(f.font, px, n.text, wrap);
        const f32 free = r.w - 2.0f * pad - s.x;
        const f32 x = r.x + pad + (n.align == "center" ? free * 0.5f : n.align == "end" ? free : 0.0f);
        ui_draw_text(f.list, f.font, px, {x, r.y + pad}, n.color, n.text, wrap);
    }
}

} // namespace yr::player
