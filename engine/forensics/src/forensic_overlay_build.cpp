// Item 205 (Phase D1-c): CPU layout of the analysis overlay (forensic_internal.hpp). Trajectories
// become near-plane clipped pixel segments carrying 1/z for the shader's depth test; labels become
// a panel, a leader line, an anchor dot and one MSDF quad per glyph at a fixed pixel size.
#include "forensic_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::forensics::detail {

namespace {

struct Projector {
    const Mat4& view_proj;
    const Mat4& view;
    f32 width;
    f32 height;
    f32 near_m;

    [[nodiscard]] f32 distance(const Vec3& w) const noexcept { return -(view * Vec4(w, 1.0f)).z; }
    [[nodiscard]] Vec2 pixel(const Vec3& w) const noexcept {
        const Vec4 c = view_proj * Vec4(w, 1.0f);
        const f32 iw = 1.0f / (std::max)(c.w, 1e-6f);
        return {(c.x * iw * 0.5f + 0.5f) * width, (0.5f - c.y * iw * 0.5f) * height};
    }
};

void push(std::vector<OverlayQuadGpu>& out, const OverlayQuadGpu& q) {
    if (out.size() < kMaxOverlayQuads) out.push_back(q);
}

void segment(std::vector<OverlayQuadGpu>& out, const Projector& pj, Vec3 a, Vec3 b, const std::array<f32, 4>& color,
             f32 width_px, OverlayBuildStats& stats) {
    f32 za = pj.distance(a);
    f32 zb = pj.distance(b);
    if (za < pj.near_m && zb < pj.near_m) return;
    if (za < pj.near_m || zb < pj.near_m) { // clip at the near plane (linear in world space)
        const f32 t = (pj.near_m - za) / (zb - za);
        const Vec3 c = a + (b - a) * t;
        if (za < pj.near_m) {
            a = c;
            za = pj.near_m;
        } else {
            b = c;
            zb = pj.near_m;
        }
    }
    const Vec2 pa = pj.pixel(a);
    const Vec2 pb = pj.pixel(b);
    push(out, {.a = {pa.x, pa.y, pb.x, pb.y},
               .b = {1.0f / za, 1.0f / zb, (std::max)(width_px, 0.5f), 9.0f},
               .color = color,
               .meta = {kQuadSegment, 0u, 0u, 0u}});
    ++stats.segments;
}

} // namespace

std::vector<OverlayQuadGpu> build_overlay_quads(const ForensicFrame& frame, const asset::MsdfAtlas& atlas,
                                                const Mat4& view_proj, const Mat4& view, u32 width, u32 height,
                                                OverlayBuildStats& stats) {
    std::vector<OverlayQuadGpu> out;
    const Projector pj{.view_proj = view_proj, .view = view, .width = static_cast<f32>(width),
                       .height = static_cast<f32>(height), .near_m = (std::max)(frame.camera.near_plane, 0.01f)};
    for (const OverlayLine& line : frame.lines) {
        for (usize i = 0; i + 1 < line.points.size(); ++i) {
            const auto& p = line.points[i];
            const auto& q = line.points[i + 1];
            segment(out, pj, Vec3(p[0], p[1], p[2]), Vec3(q[0], q[1], q[2]), line.color, line.width_px, stats);
        }
    }
    // Without a font atlas the panels and leader lines still draw (text-less labels).
    const bool font = atlas.width != 0 && atlas.columns != 0 && atlas.cell_height_px > 2u * atlas.pad_px;
    const f32 line_px = std::clamp(frame.label_px, 8.0f, 96.0f);
    const f32 scale = font ? line_px / static_cast<f32>(atlas.cell_height_px - 2u * atlas.pad_px) : 0.0f;
    const f32 advance = line_px * (font ? atlas.advance_over_height : 0.55f);
    const f32 cell_w = static_cast<f32>(atlas.cell_width_px) * scale;
    const f32 cell_h = static_cast<f32>(atlas.cell_height_px) * scale;
    const f32 pad = static_cast<f32>(atlas.pad_px) * scale;
    const auto glyphs = [&](const std::string& text, f32 x, f32 y, const std::array<f32, 4>& color) {
        if (!font) return;
        for (const char32_t cp : asset::utf8_to_codepoints(text)) {
            const i32 g = asset::msdf_glyph_index(atlas, cp);
            if (g >= 0 && cp != U' ') {
                const u32 col = static_cast<u32>(g) % atlas.columns;
                const u32 row = static_cast<u32>(g) / atlas.columns;
                const f32 u0 = static_cast<f32>(col * atlas.cell_width_px) / static_cast<f32>(atlas.width);
                const f32 v0 = static_cast<f32>(row * atlas.cell_height_px) / static_cast<f32>(atlas.height);
                const f32 u1 = u0 + static_cast<f32>(atlas.cell_width_px) / static_cast<f32>(atlas.width);
                const f32 v1 = v0 + static_cast<f32>(atlas.cell_height_px) / static_cast<f32>(atlas.height);
                push(out, {.a = {x - pad, y - pad, x - pad + cell_w, y - pad + cell_h},
                           .b = {u0, v0, u1, v1},
                           .color = color,
                           .meta = {kQuadGlyph, 0u, 0u, 0u}});
                ++stats.glyphs;
            }
            x += advance;
        }
    };
    for (const OverlayLabel& label : frame.labels) {
        const Vec3 anchor(label.anchor[0], label.anchor[1], label.anchor[2]);
        if (pj.distance(anchor) < pj.near_m) continue;
        const Vec2 ap = pj.pixel(anchor);
        if (ap.x < -200.0f || ap.y < -200.0f || ap.x > pj.width + 200.0f || ap.y > pj.height + 200.0f) continue;
        const usize chars = (std::max)(asset::utf8_to_codepoints(label.text).size(),
                                       asset::utf8_to_codepoints(label.detail).size());
        const f32 margin = 7.0f;
        const f32 box_w = static_cast<f32>(chars) * advance + 2.0f * margin;
        const f32 lines = label.detail.empty() ? 1.0f : 2.0f;
        const f32 box_h = lines * line_px * 1.1f + 2.0f * margin;
        const f32 bx = std::clamp(ap.x + 34.0f, 4.0f, (std::max)(4.0f, pj.width - box_w - 4.0f));
        const f32 by = std::clamp(ap.y - 34.0f - box_h, 4.0f, (std::max)(4.0f, pj.height - box_h - 4.0f));
        const std::array<f32, 4> border{label.color[0], label.color[1], label.color[2], 0.85f};
        // Leader line (never depth-hidden: 1/z of the near plane) and the anchor dot.
        const f32 near_inv = 1.0f / pj.near_m;
        const Vec2 corner(bx, by + box_h);
        push(out, {.a = {ap.x, ap.y, corner.x, corner.y}, .b = {near_inv, near_inv, 1.5f, 9.0f},
                   .color = border, .meta = {kQuadSegment, 0u, 0u, 0u}});
        push(out, {.a = {ap.x - 3.0f, ap.y - 3.0f, ap.x + 3.0f, ap.y + 3.0f}, .b = {3.0f, label.color[0],
                   label.color[1], label.color[2]}, .color = border, .meta = {kQuadPanel, 0u, 0u, 0u}});
        push(out, {.a = {bx, by, bx + box_w, by + box_h}, .b = {1.5f, 0.02f, 0.05f, 0.07f},
                   .color = {label.color[0], label.color[1], label.color[2], 0.72f},
                   .meta = {kQuadPanel, 0u, 0u, 0u}});
        glyphs(label.text, bx + margin, by + margin, {label.color[0], label.color[1], label.color[2], 1.0f});
        if (!label.detail.empty()) {
            glyphs(label.detail, bx + margin, by + margin + line_px * 1.1f, {0.85f, 0.88f, 0.9f, 0.95f});
        }
    }
    return out;
}

} // namespace yr::forensics::detail
