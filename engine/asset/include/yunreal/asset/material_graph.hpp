#pragma once

// Item 214 (Phase E4): procedural material graph -> tileable PBR texture bake. A small node graph
// (own format `*.yrmatgraph.json`, same shape as a Material Maker `.ptex`: `nodes` + `connections`)
// evaluated per texel as functions of uv in [0, 1)^2. The CPU interpreter here and the Slang code
// generator (material_graph_slang_source) evaluate the same expressions, so a GPU bake matches the
// CPU bake to float rounding. Noise is yr::noise (FastNoise Lite, E1); every generator is periodic
// over the tile (noise: variance-preserving cosine blend of four shifted samples), so the baked
// maps tile without a seam. Offline only: nothing in the runtime renderer reads these types.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

/// Node types (port layout in material_graph_node_info). Values are RGBA; greyscale = (v, v, v, 1)
/// and a scalar input reads .r.
enum class MatNodeType : u32 {
    Constant = 0, ///< params: value (f) or color ("#rrggbb" sRGB)
    Noise,        ///< yr::noise: noise, fractal, octaves, frequency (cycles per tile), lacunarity, gain, seed, cellular_*, tile
    Scratches,    ///< count, length [min, max], width, angle, angle_jitter (degrees), strength [min, max], seed
    Spots,        ///< count, radius [min, max], softness, ring (0..1 rim weight), strength [min, max], seed
    Warp,         ///< in, dx, dy (scalars, 0.5 = no offset); strength (uv units)
    Levels,       ///< in; in_min, in_max, gamma, out_min, out_max
    Smoothstep,   ///< in; edge0, edge1
    Blend,        ///< a (bottom), b (top), mask; mode, amount
    Invert,       ///< in
    Colorize,     ///< in (scalar); gradient [{pos, color}] (sRGB hex, interpolated in linear)
    Normal,       ///< in (height); strength (height amplitude in tile widths)
    Output,       ///< albedo, metallic, roughness, emission (ignored), normal, ao, height, opacity
};

enum class MatBlendMode : u32 { Mix = 0, Multiply, Add, Subtract, Screen, Max, Min, Overlay };

/// Numeric parameters after parsing (unused ones keep their defaults).
struct MatNodeParams {
    // Constant / colour
    std::array<f32, 4> value{0.5f, 0.5f, 0.5f, 1.0f};
    // Noise
    i32 noise_type = 0;   ///< yr::noise::NoiseType
    i32 fractal = 1;      ///< yr::noise::FractalType (default FBm)
    i32 octaves = 4;
    f32 frequency = 4.0f; ///< cycles per tile (also: generators' count is `count`)
    f32 lacunarity = 2.0f;
    f32 gain = 0.5f;
    i32 cellular_distance = 1;
    i32 cellular_return = 1;
    f32 cellular_jitter = 1.0f;
    bool tile = true;     ///< false = plain noise (the seam control in the E4 measurements)
    i32 seed = 0;         ///< added to the graph seed
    // Scratches / spots
    u32 count = 32;
    std::array<f32, 2> length{0.05f, 0.25f}; ///< scratches: segment length (uv); spots: radius (uv)
    f32 width = 0.003f;                       ///< scratches: half width (uv); spots: softness 0..1
    f32 angle = 0.0f;
    f32 angle_jitter = 180.0f;
    f32 ring = 0.0f;
    std::array<f32, 2> strength_range{0.5f, 1.0f};
    // Warp / normal / blend amount
    f32 strength = 0.05f;
    // Levels / smoothstep
    f32 in_min = 0.0f;
    f32 in_max = 1.0f;
    f32 gamma = 1.0f;
    f32 out_min = 0.0f;
    f32 out_max = 1.0f;
    MatBlendMode mode = MatBlendMode::Mix;
    f32 amount = 1.0f;
    /// Colorize: (pos, linear r, g, b, a), sorted by pos.
    std::vector<std::array<f32, 5>> gradient;
    // Output (multiplier when the port is connected, value when it is not)
    std::array<f32, 3> albedo{1.0f, 1.0f, 1.0f}; ///< linear
    f32 metallic = 0.0f;
    f32 roughness = 1.0f;
    f32 ao = 1.0f;
    f32 height = 0.5f;
    f32 opacity = 1.0f;
};

struct MatGraphNode {
    std::string name;
    MatNodeType type = MatNodeType::Constant;
    MatNodeParams params;
    std::vector<i32> inputs; ///< node index per input port, -1 = unconnected
};

struct MatGraph {
    std::string name;
    std::string source_format; ///< "yrmatgraph" | "ptex"
    u64 seed = 1;
    u32 size = 1024;           ///< baked texture edge (texels)
    std::vector<MatGraphNode> nodes; ///< topologically sorted (inputs before users)
    i32 output = -1;           ///< the Output node
    u64 hash = 0;              ///< FNV-1a over the canonical node list (provenance)
    std::vector<std::string> warnings; ///< import notes (unsupported .ptex parameters, ...)
};

struct MatNodeInfo {
    std::string_view name;
    u32 inputs = 0;
};
[[nodiscard]] MatNodeInfo material_graph_node_info(MatNodeType type) noexcept;

/// Parses `*.yrmatgraph.json` text (`format` "yr.matgraph") or a Material Maker `.ptex` graph
/// (`type` "graph"; supported node types: perlin, fbm2, colorize, blend2, invert, uniform_greyscale,
/// uniform, tones_map, normal_map, normal_map2, material). Unknown nodes / ports, cycles, a missing
/// or duplicate output fail with the offending node named.
[[nodiscard]] Result<MatGraph> parse_material_graph(std::string_view json);
[[nodiscard]] Result<MatGraph> load_material_graph(const std::string& path);

/// Output channels of one bake, linear floats, row major size * size.
struct MatBakeMaps {
    u32 size = 0;
    std::vector<std::array<f32, 3>> albedo; ///< linear
    std::vector<std::array<f32, 3>> normal; ///< encoded 0..1 (tangent space, +Y up / OpenGL)
    std::vector<f32> metallic;
    std::vector<f32> roughness;
    std::vector<f32> ao;
    std::vector<f32> height;
    std::vector<f32> opacity;
};

/// Number of floats per texel in the packed layout shared with the GPU bake:
/// albedo rgb, normal rgb, metallic, roughness, ao, height, opacity.
inline constexpr u32 kMatBakeChannels = 11;

/// CPU bake (threads 0/1 = calling thread, n = row bands; identical output).
[[nodiscard]] Result<MatBakeMaps> bake_material_graph(const MatGraph& graph, u32 size = 0, u32 threads = 0);
/// Value of node `node` at uv (tests, the GPU comparison).
[[nodiscard]] std::array<f32, 4> eval_material_node(const MatGraph& graph, i32 node, std::array<f32, 2> uv, u32 size);

/// Packs / unpacks the kMatBakeChannels layout (GPU readback order).
[[nodiscard]] std::vector<f32> pack_material_maps(const MatBakeMaps& maps);
[[nodiscard]] MatBakeMaps unpack_material_maps(std::span<const f32> packed, u32 size);

/// Slang compute source evaluating the graph (entry `cs_material_bake`, [numthreads(8, 8, 1)],
/// binding 0 = cbuffer {int size, ...}, binding 1 = RWStructuredBuffer<float> of
/// size * size * kMatBakeChannels). Includes "FastNoiseLite.hlsl" (pass shaders/third_party as an
/// include directory).
[[nodiscard]] std::string material_graph_slang_source(const MatGraph& graph);

/// Seam check of a tileable map: CIELAB dE76 of texel pairs adjacent across the wrap (column
/// size-1 | 0 and row size-1 | 0) and of all interior adjacent pairs. excess = seam mean - interior
/// mean (the tile-seam criterion, <= 2).
struct MatSeamStats {
    f64 seam_mean = 0.0;
    f64 interior_mean = 0.0;
    f64 excess = 0.0;
    f64 seam_max = 0.0;
};
[[nodiscard]] MatSeamStats material_seam_delta_e(std::span<const std::array<f32, 3>> linear_rgb, u32 size);

struct MatExportOptions {
    std::string output_dir;
    std::string name;          ///< file stem; empty = graph name
    std::string source_path;   ///< graph file recorded in the provenance
    bool run_conditioner = true;
};

struct MatExportReport {
    std::string name;
    std::vector<std::string> textures; ///< file names written (albedo, normal, orm, height, mask)
    std::string glb_path;              ///< preview 1 m plane with the material
    std::string provenance_path;
    std::string condition_report_path;
    bool conditioner_passed = false;   ///< license gate ok, no PBR fix, no warning
    u32 material_fixes = 0;
    std::vector<std::string> condition_warnings;
    MatSeamStats albedo_seam;
    MatSeamStats height_seam;
    u64 graph_hash = 0;
    u64 maps_hash = 0;                 ///< FNV-1a over the packed float maps
};

/// Writes PNGs (albedo sRGB, normal, ORM = ao/roughness/metallic, height, mask), the preview GLB,
/// `<name>.provenance.json` (generator, graph hash, seed, size, maps hash) and, when asked, runs the
/// Asset Conditioner on the GLB (license "self-generated").
[[nodiscard]] Result<MatExportReport> export_material_bake(const MatGraph& graph, const MatBakeMaps& maps,
                                                           const MatExportOptions& options);
[[nodiscard]] std::string to_json(const MatExportReport& report);

} // namespace yr::asset
