#pragma once

// Mechanical lint for multi-part hard-surface assemblies: watertightness, part-to-part
// penetration, thin walls, and floating / disconnected parts (contact graph searched from the
// ground). Evaluated with elalish/manifold (Apache-2.0); no manifold type crosses this header.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

/// One closed part: welded positions (meters, +Y up) and counter-clockwise outward triangles.
struct PartMesh {
    std::string name;
    std::string material;
    std::vector<std::array<f32, 3>> positions;
    std::vector<u32> indices;
};

struct MeshLintOptions {
    /// Height of the ground plane parts rest on.
    f64 ground_y = 0.0;
    /// true: parts must be reachable from the ground (or an anchored part) through contacts.
    /// false: reachable from the anchored parts, or from the largest part when none is anchored.
    bool require_ground = true;
    /// true: every part must belong to one contact component; separate grounded islands (a bench
    /// beside a table) are reported as disconnected.
    bool single_assembly = false;
    /// Surfaces closer than this touch (meters). Must stay below the smallest gap to detect.
    f64 contact_tolerance = 0.0002;
    /// Overlap of two parts deeper than this is a penetration (meters).
    f64 max_penetration = 0.001;
    /// Walls thinner than this are reported (meters).
    f64 min_thickness = 0.004;
    /// Part name pairs whose overlap is intended (a peg in a socket).
    std::vector<std::array<std::string, 2>> allowed_overlaps;
    /// Parts treated as supported (wall / ceiling mounts) besides the ground contacts.
    std::vector<std::string> anchored_parts;
};

/// type: "non_manifold" | "empty_volume" | "penetration" | "thin_wall" | "floating" |
/// "disconnected". `value` is in `unit` ("m", or "edges" for non_manifold).
struct MeshLintDefect {
    std::string type;
    std::string part;
    std::string other_part; ///< other part of a pair, the nearest support or "ground"
    f64 value = 0.0;
    std::string unit = "m";
    std::string hint;
    std::vector<std::string> parts; ///< floating / disconnected: every part of that island
};

struct MeshLintReport {
    bool ok = true;
    u32 part_count = 0;
    u32 contact_count = 0; ///< touching or overlapping part pairs
    std::vector<std::string> grounded_parts;
    std::vector<MeshLintDefect> defects;
    f64 lint_ms = 0.0;
};

/// Lints parts. Fails only on invalid input (more than `max_parts`, bad indices, non-finite
/// options); geometry problems are defects in the report.
[[nodiscard]] Result<MeshLintReport> lint_parts(std::span<const PartMesh> parts,
                                                const MeshLintOptions& options = {},
                                                u32 max_parts = 256);

/// Merges the JSON object `json` (keys of MeshLintOptions) into `options`.
[[nodiscard]] Result<void> parse_mesh_lint_options(std::string_view json, MeshLintOptions& options);

/// Splits a loaded glTF mesh back into a welded part (positions equal bit for bit are merged).
[[nodiscard]] PartMesh weld_part(std::string name,
                                 std::span<const std::array<f32, 3>> positions,
                                 std::span<const u32> indices);

} // namespace yr::asset
