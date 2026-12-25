// Phase I-3: where the overlay panels go. Every visible docked panel gets its own rectangle between
// the top bar and the message area, so panels never cover each other or a message.
#include "yunreal/editor_overlay/overlay_panel.hpp"

#include "yunreal/editor_overlay/tool_style.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::editor_overlay {

using tool_style::kGap;
using tool_style::kPanelWidth;

namespace {

[[nodiscard]] f32 snap4(f32 v) { return std::floor(v / 4.0f) * 4.0f; }

/// Stacks `items` in one column. When the preferred heights do not fit, all shrink by the same share.
void stack(std::span<const PanelDock> docks, const std::vector<usize>& items, f32 x, f32 width, f32 top, f32 bottom,
           std::vector<OverlayRect>& out) {
    if (items.empty()) return;
    f32 wanted = 0.0f;
    for (const usize i : items) wanted += docks[i].height;
    const f32 room = (std::max)(bottom - top - kGap * static_cast<f32>(items.size() - 1u), 0.0f);
    const f32 share = (std::min)(1.0f, room / (std::max)(wanted, 1.0f));
    f32 y = top;
    for (const usize i : items) {
        const f32 h = snap4(docks[i].height * share);
        out[i] = {std::floor(x), std::floor(y), std::floor(width), h};
        y += h + kGap;
    }
}

} // namespace

std::vector<OverlayRect> layout_panels(std::span<const PanelDock> docks, f32 width, f32 height, f32 top_inset,
                                       f32 bottom_inset) {
    std::vector<OverlayRect> out(docks.size());
    std::array<std::vector<usize>, 3> columns; // left, center, right
    const f32 top = std::ceil(top_inset + kGap);
    const f32 bottom = std::floor(height - bottom_inset - kGap);
    const f32 side = std::floor((std::min)(kPanelWidth, (width - 3.0f * kGap) * 0.5f));
    // The center lies between the side columns even when those are empty: opening one moves nothing.
    const f32 center_x0 = side + 2.0f * kGap;
    const f32 center_w = width - 2.0f * center_x0;
    constexpr f32 kMinCenter = 280.0f;
    for (usize i = 0; i < docks.size(); ++i) {
        if (docks[i].column == PanelDock::Column::Left) columns[0].push_back(i);
        if (docks[i].column == PanelDock::Column::Center) columns[center_w < kMinCenter ? 2 : 1].push_back(i);
        if (docks[i].column == PanelDock::Column::Right) columns[2].push_back(i);
    }
    stack(docks, columns[0], kGap, side, top, bottom, out);
    stack(docks, columns[2], width - kGap - side, side, top, bottom, out);
    if (columns[1].empty()) return out;

    // As many center columns as fit, filled from the right edge.
    const usize fit = static_cast<usize>((center_w + kGap) / (kPanelWidth + kGap));
    const usize n = std::clamp<usize>(fit, 1u, columns[1].size());
    const f32 w = (std::min)(kPanelWidth, center_w);
    for (usize c = 0; c < n; ++c) {
        std::vector<usize> items;
        for (usize k = c; k < columns[1].size(); k += n) items.push_back(columns[1][k]);
        const f32 x = center_x0 + center_w - w - static_cast<f32>(c) * (w + kGap);
        stack(docks, items, x, w, top, bottom, out);
    }
    return out;
}

} // namespace yr::editor_overlay
