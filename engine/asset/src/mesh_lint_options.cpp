// MeshLintOptions from JSON and position welding of loaded glTF meshes.

#include "yunreal/asset/mesh_lint.hpp"

#include <glaze/glaze.hpp>

#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <unordered_map>

namespace yr::asset {

namespace lint_json_detail {

/// Every key optional; unknown keys are rejected so typos do not silently keep defaults.
struct LintOptionsJson {
    std::optional<f64> ground_y;
    std::optional<bool> require_ground;
    std::optional<bool> single_assembly;
    std::optional<f64> contact_tolerance;
    std::optional<f64> max_penetration;
    std::optional<f64> min_thickness;
    std::optional<std::vector<std::array<std::string, 2>>> allowed_overlaps;
    std::optional<std::vector<std::string>> anchored_parts;
};

} // namespace lint_json_detail

namespace {

using lint_json_detail::LintOptionsJson;

[[nodiscard]] bool in_range(const std::optional<f64>& v, f64 lo, f64 hi) {
    return !v || (std::isfinite(*v) && *v >= lo && *v <= hi);
}

struct PositionHash {
    std::size_t operator()(const std::array<f32, 3>& p) const noexcept {
        std::size_t h = 1469598103934665603ull;
        for (const f32 c : p) {
            u32 bits = 0;
            const f32 v = c == 0.0f ? 0.0f : c; // -0 and +0 weld
            std::memcpy(&bits, &v, sizeof bits);
            h = (h ^ bits) * 1099511628211ull;
        }
        return h;
    }
};

struct PositionEq {
    bool operator()(const std::array<f32, 3>& a, const std::array<f32, 3>& b) const noexcept {
        return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
    }
};

} // namespace

Result<void> parse_mesh_lint_options(std::string_view json, MeshLintOptions& options) {
    LintOptionsJson in{};
    if (json.size() > 65536u) {
        return make_error(ErrorCode::InvalidArgument, "Lint options are too large.");
    }
    if (auto ec = glz::read_json(in, json); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse lint options.",
                          glz::format_error(ec, json));
    }
    if (!in_range(in.ground_y, -1e4, 1e4) || !in_range(in.contact_tolerance, 0.0, 0.1) ||
        !in_range(in.max_penetration, 0.0, 1.0) || !in_range(in.min_thickness, 0.0, 1.0)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Lint options out of range (ground_y |y|<=1e4, contact_tolerance<=0.1, "
                          "max_penetration<=1, min_thickness<=1, all finite and >= 0).");
    }
    if ((in.allowed_overlaps && in.allowed_overlaps->size() > 1024) ||
        (in.anchored_parts && in.anchored_parts->size() > 1024)) {
        return make_error(ErrorCode::InvalidArgument, "Lint options list too many parts.");
    }
    options.ground_y = in.ground_y.value_or(options.ground_y);
    options.require_ground = in.require_ground.value_or(options.require_ground);
    options.single_assembly = in.single_assembly.value_or(options.single_assembly);
    options.contact_tolerance = in.contact_tolerance.value_or(options.contact_tolerance);
    options.max_penetration = in.max_penetration.value_or(options.max_penetration);
    options.min_thickness = in.min_thickness.value_or(options.min_thickness);
    if (in.allowed_overlaps) {
        options.allowed_overlaps = std::move(*in.allowed_overlaps);
    }
    if (in.anchored_parts) {
        options.anchored_parts = std::move(*in.anchored_parts);
    }
    return {};
}

PartMesh weld_part(std::string name, std::span<const std::array<f32, 3>> positions,
                   std::span<const u32> indices) {
    PartMesh part{.name = std::move(name)};
    std::unordered_map<std::array<f32, 3>, u32, PositionHash, PositionEq> welded;
    std::vector<u32> remap(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto [it, inserted] = welded.try_emplace(positions[i], static_cast<u32>(part.positions.size()));
        if (inserted) {
            part.positions.push_back(positions[i]);
        }
        remap[i] = it->second;
    }
    part.indices.reserve(indices.size());
    for (const u32 index : indices) {
        part.indices.push_back(index < remap.size() ? remap[index] : ~0u);
    }
    return part;
}

} // namespace yr::asset
