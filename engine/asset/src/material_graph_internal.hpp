#pragma once

// Item 214 (Phase E4): material graph internals shared by the parser, the .ptex importer and the
// evaluators.

#include "yunreal/asset/material_graph.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset::detail {

/// One Material Maker node mapped onto a material graph node.
struct PtexMapped {
    MatNodeType type = MatNodeType::Constant;
    MatNodeParams params;
    std::vector<i32> port_map; ///< .ptex input port -> own port (-1 = ignored)
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<PtexMapped> map_ptex_node(const std::string& name, std::string_view type, const glz::generic& params);

/// Scratch segment: centre, unit direction, half length, half width, strength.
struct MatSegment {
    std::array<f32, 2> c{};
    std::array<f32, 2> d{};
    f32 half_length = 0.0f;
    f32 half_width = 0.0f;
    f32 strength = 0.0f;
};

/// Spot: centre, radius, strength.
struct MatSpot {
    std::array<f32, 2> c{};
    f32 radius = 0.0f;
    f32 strength = 0.0f;
};

/// Data both evaluators share, derived once from the graph: the generator instances (from the
/// graph and node seeds) and each noise node's mean (subtracted before the tiling blend so the
/// blend keeps the mean as well as the variance).
struct MatPrepared {
    std::vector<f32> noise_mean;                 ///< per node (0 for non-noise nodes)
    std::vector<i32> noise_seed;                 ///< per node, FastNoise Lite seed
    std::vector<std::vector<MatSegment>> segments; ///< per node (scratches)
    std::vector<std::vector<MatSpot>> spots;     ///< per node (spots)
};

[[nodiscard]] MatPrepared prepare_material_graph(const MatGraph& graph);

} // namespace yr::asset::detail
