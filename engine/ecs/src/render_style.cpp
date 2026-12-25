// Checks of RenderStyle and the Camera projection fields (no GPU).
#include "yunreal/ecs/render_style.hpp"

#include <algorithm>

namespace yr::ecs {

namespace {

[[nodiscard]] Result<void> in_range(std::string_view name, f32 v, f32 lo, f32 hi) {
    if (std::isfinite(v) && v >= lo && v <= hi) return {};
    return make_error(ErrorCode::InvalidArgument, std::string(name) + " must be between " + std::to_string(lo) + " and " +
                                                      std::to_string(hi) + ".");
}

} // namespace

std::optional<usize> style_preset_index(std::string_view name) noexcept {
    const auto it = std::ranges::find(kStylePresets, name);
    if (it == kStylePresets.end()) return std::nullopt;
    return static_cast<usize>(it - kStylePresets.begin());
}

Result<void> validate_render_style(const RenderStyle& s) {
    if (!style_preset_index(s.preset)) {
        std::string names;
        for (const auto n : kStylePresets) names += (names.empty() ? "" : ", ") + std::string(n);
        return make_error(ErrorCode::InvalidArgument, "Unknown style preset '" + s.preset + "' (" + names + ").");
    }
    if (auto r = in_range("strength", s.strength, 0.0f, 1.0f); !r) return r;
    if (auto r = in_range("outline", s.outline, 0.0f, 2.0f); !r) return r;
    if (auto r = in_range("pattern_scale", s.pattern_scale, 0.25f, 4.0f); !r) return r;
    if (s.pixel_height != 0u && (s.pixel_height < 60u || s.pixel_height > 1080u)) {
        return make_error(ErrorCode::InvalidArgument, "pixel_height must be 0 (preset default) or between 60 and 1080.");
    }
    if (s.levels != 0u && (s.levels < 2u || s.levels > 64u)) {
        return make_error(ErrorCode::InvalidArgument, "levels must be 0 (preset default) or between 2 and 64.");
    }
    for (const auto* c : {&s.ink, &s.paper}) {
        if (!*c) continue;
        for (const f32 v : **c) {
            if (auto r = in_range(c == &s.ink ? "ink" : "paper", v, 0.0f, 1.0f); !r) return r;
        }
    }
    return {};
}

Result<void> validate_camera_projection(const Camera& c) {
    if (c.projection != "perspective" && c.projection != "orthographic" && c.projection != "isometric") {
        return make_error(ErrorCode::InvalidArgument,
                          "Unknown projection '" + c.projection + "' (perspective, orthographic, isometric).");
    }
    if (auto r = in_range("ortho_height_m", c.ortho_height_m, 0.01f, 100000.0f); !r) return r;
    if (auto r = in_range("iso_yaw_deg", c.iso_yaw_deg, -360.0f, 360.0f); !r) return r;
    if (auto r = in_range("iso_pitch_deg", c.iso_pitch_deg, 5.0f, 89.0f); !r) return r;
    if (auto r = in_range("iso_distance_m", c.iso_distance_m, 0.0f, 100000.0f); !r) return r;
    for (const f32 v : c.iso_focus) {
        if (auto r = in_range("iso_focus", v, -1.0e6f, 1.0e6f); !r) return r;
    }
    return {};
}

std::array<f32, 3> isometric_target_position(const World& world, const Camera& camera) {
    std::array<f32, 3> at{0.0f, 0.0f, 0.0f};
    if (camera.projection != "isometric" || camera.iso_target.empty()) return at;
    bool exact = false;
    world.raw().each([&](flecs::entity e, const Transform& tr) {
        if (exact) return;
        const std::string_view leaf(e.name().c_str());
        const Name* label = e.try_get<Name>();
        // Cheap test first: the last part of the id has to match before the parents are walked.
        const bool by_name = leaf == camera.iso_target || (label != nullptr && label->value == camera.iso_target);
        if (!by_name && (leaf.empty() || !camera.iso_target.ends_with(leaf))) return;
        std::string id(leaf);
        for (flecs::entity p = e.parent(); p.is_valid() && p.name().size() > 0; p = p.parent()) {
            id = std::string(p.name().c_str()) + "__" + id;
        }
        exact = id == camera.iso_target;
        if (exact || by_name) {
            const Mat4 m = world_matrix(e, tr);
            at = {m[3][0], m[3][1], m[3][2]};
        }
    });
    return at;
}

} // namespace yr::ecs
