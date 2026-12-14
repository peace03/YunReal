#pragma once

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <limits>
#include <string>
#include <vector>

/// Procedural terrain recipes (the MCP `terrain.generate` tool): an ordered list of height
/// operations (fBm / ridged noise, mountain masses and ranges, hydraulic and thermal erosion,
/// flatten, lake basins, paths, smoothing) and splat rules (height / slope / distance / flow /
/// noise) that also give the far-field macro color, AO and canopy detail normal.
/// Every coordinate is world XZ meters; `origin` is the Terrain Transform.position XZ.
namespace yr::asset {

/// One height operation, applied in recipe order. Fields not used by `type` are ignored.
///  - noise:    h += amplitude_m * ramp * (fbm(p) + bias) (fbm in about [-1, 1]; `ridged` 0..1 blends
///              toward ridged multifractal crests, `warp_m` domain-warps p, bias 0.5..1 keeps hills
///              above the base instead of digging pits). ramp = distance ramp below.
///  - mountain: h += height_m * bell(d / radius_m) * (1 - ridged + ridged * crest noise), d = distance
///              to `center`, or to the `points` polyline (a range) when it has >= 2 points; `warp_m`
///              makes the outline irregular.
///  - erode:    hydraulic droplet erosion (droplets, erosion, deposition, evaporation, inertia,
///              capacity, max_steps, radius_m brush, 0 = 3 samples); also records the flow used by
///              TerrainLayerRule::flow.
///  - thermal:  `iterations` of talus relaxation above `talus_deg`.
///  - smooth:   `iterations` of 3x3 blur; inside radius_m (+ falloff_m) of center when radius_m > 0.
///  - flatten:  blend toward height_m inside the `points` polygon (>= 3) or the radius_m circle,
///              over falloff_m outside it.
///  - basin:    lake: inside the polygon / circle, h = min(h, height_m - depth_m * s) with s rising
///              over falloff_m from the shore; outside, a width_m shore band blends toward height_m.
///              warp_m (at feature_size_m) roughens the polygon / circle edge into a natural shore
///              (flatten too).
///  - path:     along the `points` polyline (width_m wide), h follows the line's own height sampled
///              at its points minus depth_m; blends back over falloff_m.
/// Lake mask (noise, mountain): `outside` polygons scale the amount to 0 inside them, rising over
/// outside_blend_m away from their edge (mountains climb gently out of a lake basin).
/// Distance ramp (noise; erode / thermal skip it): with outer_m != inner_m the amount is
/// smoothstep of (distance to center - inner_m) / (outer_m - inner_m), so outer_m > inner_m grows
/// away from center and outer_m < inner_m fades away from it.
struct TerrainGenOp {
    std::string type;
    std::array<f32, 2> center{0.0f, 0.0f};
    f32 inner_m = 0.0f;
    f32 outer_m = 0.0f;
    // noise / mountain
    f32 amplitude_m = 10.0f;
    f32 feature_size_m = 200.0f;
    u32 octaves = 6;
    f32 persistence = 0.5f;
    f32 lacunarity = 2.0f;
    f32 ridged = 0.0f;
    f32 warp_m = 0.0f;
    f32 bias = 0.0f;
    f32 radius_m = 0.0f;
    f32 height_m = 0.0f;
    // flatten / basin / path / smooth
    f32 falloff_m = 10.0f;
    f32 depth_m = 0.0f;
    f32 width_m = 4.0f;
    std::vector<std::array<f32, 2>> points;
    std::vector<std::vector<std::array<f32, 2>>> outside;
    f32 outside_blend_m = 100.0f;
    // erode
    u32 droplets = 0;
    f32 erosion = 0.3f;
    f32 deposition = 0.3f;
    f32 evaporation = 0.02f;
    f32 inertia = 0.05f;
    f32 capacity = 4.0f;
    u32 max_steps = 64;
    // thermal / smooth
    u32 iterations = 0;
    f32 talus_deg = 35.0f;
};

/// One splat / color rule. Its weight at a point is `weight` times each condition (1 when the
/// condition is left at its default): height and distance-to-center windows with soft edges, a
/// slope window in degrees, `flow` (0..1 blend toward the erosion flow), and `noise` (0..1) that
/// breaks the edges up at noise_size_m. Weights of all rules are normalized per texel; rules may
/// share a layer. The splatmap gets each rule's weight in its `layer` (0-7); the macro albedo is
/// the weighted mix of `color` (sRGB 0-1) varied by color_noise at color_noise_size_m. `bump_m`
/// adds canopy-like relief of that height at bump_size_m to the macro detail normal. `inside`
/// (polygons, world XZ) limits the rule to them and `outside` cuts them out, both soft over
/// region_blend_m (paint a path, clearing or view corridor that foliage splat gates then skip).
struct TerrainLayerRule {
    u32 layer = 0;
    f32 weight = 1.0f;
    f32 min_height_m = -std::numeric_limits<f32>::infinity();
    f32 max_height_m = std::numeric_limits<f32>::infinity();
    f32 height_blend_m = 2.0f;
    f32 min_slope_deg = 0.0f;
    f32 max_slope_deg = 90.0f;
    f32 slope_blend_deg = 4.0f;
    f32 min_distance_m = 0.0f;
    f32 max_distance_m = std::numeric_limits<f32>::infinity();
    f32 distance_blend_m = 20.0f;
    f32 flow = 0.0f;
    f32 noise = 0.0f;
    f32 noise_size_m = 10.0f;
    std::array<f32, 3> color{0.3f, 0.3f, 0.3f};
    f32 color_noise = 0.15f;
    f32 color_noise_size_m = 25.0f;
    f32 bump_m = 0.0f;
    f32 bump_size_m = 6.0f;
    std::vector<std::vector<std::array<f32, 2>>> inside;
    std::vector<std::vector<std::array<f32, 2>>> outside;
    f32 region_blend_m = 1.0f;
};

struct TerrainGenSpec {
    u32 width = 1025;  ///< heightmap samples along X (2..8193)
    u32 height = 1025; ///< samples along Z
    f32 sample_spacing_m = 1.0f;
    std::array<f32, 2> origin{0.0f, 0.0f}; ///< world XZ of sample (0, 0)
    u32 seed = 1;
    f32 base_height_m = 0.0f;
    std::vector<TerrainGenOp> ops;
    std::vector<TerrainLayerRule> layers;
    std::array<f32, 2> center{0.0f, 0.0f}; ///< reference point of the rules' distance windows
    u32 map_size = 0;         ///< splat / macro texture size; 0 = min(width, 4096)
    f32 ao_strength = 0.0f;   ///< 0..1 darkening of the macro albedo in hollows
    f32 ao_radius_m = 60.0f;
    f32 ao_depth_m = 20.0f;   ///< hollow depth below the ao_radius_m average that is fully dark
};

inline constexpr u32 kTerrainGenMaxSamples = 8193;
inline constexpr u32 kTerrainGenMaxOps = 64;
inline constexpr u32 kTerrainGenMaxLayers = 16;
inline constexpr u32 kTerrainGenMaxDroplets = 4'000'000;

/// Heights in meters (row-major, `width` x `height`) and the erosion flow (0..1, same grid).
struct TerrainHeightField {
    u32 width = 0;
    u32 height = 0;
    f32 sample_spacing_m = 1.0f;
    std::array<f32, 2> origin{0.0f, 0.0f};
    std::vector<f32> heights;
    std::vector<f32> flow;
    f32 min_height_m = 0.0f;
    f32 max_height_m = 0.0f;
};

/// Checks the spec (sizes, op types, finite values) and runs the ops in order.
[[nodiscard]] Result<TerrainHeightField> generate_terrain_heights(const TerrainGenSpec& spec);

/// Normalized 16-bit little-endian `.r16` bytes and the matching Terrain.height_offset / scale.
struct TerrainR16 {
    std::vector<u8> bytes;
    f32 height_offset = 0.0f;
    f32 height_scale = 1.0f;
};
[[nodiscard]] TerrainR16 encode_terrain_r16(const TerrainHeightField& field);

/// Splatmaps (1 or 2, layers 0-3 / 4-7), macro albedo (sRGB), macro detail normal and a shaded
/// relief preview of `preview_size` (0 = none), all over the whole terrain (UV = local XZ / extent).
struct TerrainMaps {
    std::vector<ImageRgba8> splatmaps;
    ImageRgba8 macro_albedo;
    ImageRgba8 macro_normal;
    ImageRgba8 preview;
    std::array<f32, 8> layer_coverage{}; ///< mean splat weight of each layer
};
[[nodiscard]] Result<TerrainMaps> build_terrain_maps(const TerrainGenSpec& spec, const TerrainHeightField& field,
                                                     u32 preview_size);

} // namespace yr::asset
