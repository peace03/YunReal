#include "player_ui_layout.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>

template <>
struct glz::meta<yr::player::UiMarker> : glz::camel_case {};
template <>
struct glz::meta<yr::player::UiNode> : glz::camel_case {};

namespace yr::player {

namespace {

constexpr std::size_t kMaxTextBytes = 4096u;
constexpr std::size_t kMaxMarkers = 64u;
constexpr f32 kMaxLength = 16384.0f;

/// Bracket nesting outside strings. Checked before glaze recurses into the tree, so a hostile
/// "[[[[..." can never exhaust the stack.
[[nodiscard]] u32 json_nesting(std::string_view json) noexcept {
    u32 depth = 0;
    u32 max_depth = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (in_string) {
            if (c == '\\') ++i;
            else if (c == '"') in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            max_depth = std::max(max_depth, ++depth);
        } else if ((c == '}' || c == ']') && depth > 0) {
            --depth;
        }
    }
    return max_depth;
}

[[nodiscard]] bool finite_in(f32 v, f32 lo, f32 hi) noexcept {
    return std::isfinite(v) && v >= lo && v <= hi;
}

template <std::size_t N>
[[nodiscard]] bool all_finite(const std::array<f32, N>& a, f32 lo, f32 hi) noexcept {
    return std::ranges::all_of(a, [&](f32 v) { return finite_in(v, lo, hi); });
}

[[nodiscard]] bool one_of(std::string_view v, std::initializer_list<std::string_view> names) {
    return std::ranges::find(names, v) != names.end();
}

[[nodiscard]] Result<void> fail(std::string what) {
    return make_error(ErrorCode::InvalidArgument, "ui tree: " + std::move(what));
}

[[nodiscard]] Result<void> validate(const UiNode& n, u32 depth, u32& count) {
    if (depth > kUiMaxDepth) return fail("nesting deeper than 16");
    if (++count > kUiMaxNodes) return fail("more than 512 nodes");
    if (!one_of(n.type, {"panel", "stack", "text", "image", "compass", "minimap", "viewfinder", "subtitle",
                         "worldPrompt"})) {
        return fail("unknown node type '" + n.type + "'");
    }
    if (!one_of(n.direction, {"row", "column"})) return fail("direction must be row | column");
    if (!one_of(n.align, {"start", "center", "end"})) return fail("align must be start | center | end");
    const bool numbers =
        all_finite(n.anchor, -4.0f, 4.0f) && all_finite(n.pivot.value_or(n.anchor), -4.0f, 4.0f) &&
        all_finite(n.offset, -kMaxLength, kMaxLength) && all_finite(n.size, 0.0f, kMaxLength) &&
        finite_in(n.padding, 0.0f, 4096.0f) && finite_in(n.gap, 0.0f, 4096.0f) &&
        all_finite(n.color, -1e6f, 1e6f) && all_finite(n.background, -1e6f, 1e6f) &&
        finite_in(n.corner_radius, 0.0f, 4096.0f) && finite_in(n.font_size, 1.0f, 512.0f) &&
        finite_in(n.wrap_width, 0.0f, kMaxLength) && all_finite(n.world_pos, -1e7f, 1e7f) &&
        finite_in(n.fade_start, 0.0f, 1e6f) && finite_in(n.fade_end, n.fade_start, 1e6f) &&
        all_finite(n.world_min, -1e7f, 1e7f) && all_finite(n.world_max, -1e7f, 1e7f) &&
        n.world_max[0] > n.world_min[0] && n.world_max[1] > n.world_min[1] && finite_in(n.fov_deg, 10.0f, 360.0f);
    if (!numbers) return fail("a number of '" + n.type + "' is not finite or out of range");
    if (n.text.size() > kMaxTextBytes || n.image.size() > 260u) return fail("text or image path too long");
    if (n.markers.size() > kMaxMarkers) return fail("more than 64 markers");
    for (const UiMarker& m : n.markers) {
        if (!all_finite(m.world_pos, -1e7f, 1e7f) || !all_finite(m.color, -1e6f, 1e6f) || m.label.size() > 256u) {
            return fail("invalid marker");
        }
    }
    for (const UiNode& child : n.children) {
        if (auto r = validate(child, depth + 1u, count); !r) return r;
    }
    return {};
}

struct LayoutCtx {
    f32 scale;
    const UiTextMeasure& measure;
};

[[nodiscard]] bool is_text(const UiNode& n) {
    return n.type == "text" || n.type == "subtitle" || n.type == "worldPrompt";
}

[[nodiscard]] std::array<f32, 2> default_size(const UiNode& n) {
    if (n.type == "compass") return {600.0f, 48.0f};
    if (n.type == "minimap") return {256.0f, 256.0f};
    if (n.type == "image") return {64.0f, 64.0f};
    return {0.0f, 0.0f};
}

[[nodiscard]] std::array<f32, 2> measure_node(const UiNode& n, const LayoutCtx& c) {
    const f32 pad = 2.0f * n.padding * c.scale;
    std::array<f32, 2> content{0.0f, 0.0f};
    if (is_text(n)) {
        content = c.measure(n.text, n.font_size * c.scale, n.wrap_width * c.scale);
    } else if (n.type == "stack") {
        const int main = n.direction == "row" ? 0 : 1;
        for (const UiNode& child : n.children) {
            const auto s = measure_node(child, c);
            content[main] += s[main];
            content[1 - main] = std::max(content[1 - main], s[1 - main]);
        }
        if (!n.children.empty()) {
            content[main] += n.gap * c.scale * static_cast<f32>(n.children.size() - 1u);
        }
    } else if (n.type == "panel") {
        for (const UiNode& child : n.children) {
            const auto s = measure_node(child, c);
            content = {std::max(content[0], s[0]), std::max(content[1], s[1])};
        }
    } else {
        const auto d = default_size(n);
        content = {d[0] * c.scale, d[1] * c.scale};
    }
    return {n.size[0] > 0.0f ? n.size[0] * c.scale : content[0] + pad,
            n.size[1] > 0.0f ? n.size[1] * c.scale : content[1] + pad};
}

void place(const UiNode& n, const UiRect& rect, const LayoutCtx& c, std::vector<UiLayoutItem>& out);

/// Free placement inside `parent` by anchor / pivot / offset.
void place_anchored(const UiNode& n, const UiRect& parent, const LayoutCtx& c, std::vector<UiLayoutItem>& out) {
    std::array<f32, 2> s = measure_node(n, c);
    if (n.type == "viewfinder" && n.size[0] <= 0.0f && n.size[1] <= 0.0f) {
        s = {parent.w, parent.h}; // the frame guides cover the whole parent by default
    }
    const auto pivot = n.pivot.value_or(n.anchor);
    place(n,
          {parent.x + n.anchor[0] * parent.w + n.offset[0] * c.scale - pivot[0] * s[0],
           parent.y + n.anchor[1] * parent.h + n.offset[1] * c.scale - pivot[1] * s[1], s[0], s[1]},
          c, out);
}

void place(const UiNode& n, const UiRect& rect, const LayoutCtx& c, std::vector<UiLayoutItem>& out) {
    out.push_back({.node = &n, .rect = rect});
    const f32 pad = n.padding * c.scale;
    const UiRect inner{rect.x + pad, rect.y + pad, std::max(0.0f, rect.w - 2.0f * pad),
                       std::max(0.0f, rect.h - 2.0f * pad)};
    if (n.type != "stack") {
        for (const UiNode& child : n.children) place_anchored(child, inner, c, out);
        return;
    }
    const bool row = n.direction == "row";
    const f32 cross_extent = row ? inner.h : inner.w;
    f32 cursor = row ? inner.x : inner.y;
    for (const UiNode& child : n.children) {
        const auto s = measure_node(child, c);
        const f32 main_size = row ? s[0] : s[1];
        const f32 cross_size = row ? s[1] : s[0];
        const f32 free = cross_extent - cross_size;
        const f32 cross = (row ? inner.y : inner.x) +
                          (n.align == "center" ? free * 0.5f : n.align == "end" ? free : 0.0f);
        UiRect r = row ? UiRect{cursor, cross, s[0], s[1]} : UiRect{cross, cursor, s[0], s[1]};
        r.x += child.offset[0] * c.scale;
        r.y += child.offset[1] * c.scale;
        place(child, r, c, out);
        cursor += main_size + n.gap * c.scale;
    }
}

} // namespace

Result<UiNode> parse_ui_tree(std::string_view json) {
    if (json.size() > kUiMaxJsonBytes) {
        return make_error(ErrorCode::InvalidArgument, "ui tree: JSON larger than 256 KiB");
    }
    if (json_nesting(json) > 2u * kUiMaxDepth + 4u) {
        return make_error(ErrorCode::InvalidArgument, "ui tree: nesting deeper than 16");
    }
    UiNode root;
    const std::string buffer(json); // glaze expects a null-terminated buffer
    if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(root, buffer)) {
        return make_error(ErrorCode::ParseError, "ui tree: invalid JSON", glz::format_error(ec, buffer));
    }
    u32 count = 0;
    if (auto r = validate(root, 1u, count); !r) {
        return std::unexpected(r.error());
    }
    return root;
}

f32 ui_scale_for(u32 width, u32 height, f32 user_scale) noexcept {
    const f32 user = std::isfinite(user_scale) ? std::clamp(user_scale, 0.5f, 2.0f) : 1.0f;
    return std::min(static_cast<f32>(width) / kUiVirtualWidth, static_cast<f32>(height) / kUiVirtualHeight) * user;
}

void layout_ui(const UiNode& root,
               const UiRect& screen,
               f32 scale,
               const UiTextMeasure& measure,
               std::vector<UiLayoutItem>& out) {
    const LayoutCtx ctx{.scale = scale, .measure = measure};
    place_anchored(root, screen, ctx, out);
}

} // namespace yr::player
