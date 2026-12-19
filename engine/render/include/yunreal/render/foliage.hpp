#pragma once

// ECR-G03/G04 GPU-driven foliage: CPU-scattered instances culled on the GPU (frustum + 2-phase
// Hi-Z), drawn with fixed-count indirect draws per (species, LOD, part), 3 LODs with dithered
// cross-fades (mesh, simplified mesh, 8x8 hemi-octahedral impostor) and a global wind field.
// The pure functions below are the CPU mirrors of shaders/pbr/foliage_*.slang (tests compare them).
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::render {

inline constexpr u32 kMaxFoliageSpecies = 16;
inline constexpr u32 kMaxFoliageInteractors = 8;
inline constexpr u32 kFoliageImpostorGrid = 8;        ///< 8 x 8 hemi-octahedral views
inline constexpr u32 kFoliageImpostorCellPx = 128;    ///< atlas = 1024 x 1024
inline constexpr u32 kFoliageImpostorMaxMips = 5;     ///< 128 px cells -> 8 px (no cross-cell bleed)

/// StructuredBuffer<FoliageInstance> element (32 B), sorted by species then by 64 m chunk.
struct FoliageInstance {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f}; ///< world-space base of the plant
    f32 scale = 1.0f;
    f32 yaw = 0.0f; ///< radians around +Y
    u32 seed = 0;   ///< per-instance random bits (wind phase, dither)
    u32 species = 0;
    u32 pad = 0;
};
static_assert(sizeof(FoliageInstance) == 32);

/// Interleaved foliage vertex (52 B): asset::Vertex + packed RGBA8 COLOR_0 (R lowest byte).
/// COLOR_0: R = branch flutter weight, G = leaf jitter weight, B = flutter phase, A = thickness.
struct FoliageVertex {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> normal{0.0f, 1.0f, 0.0f};
    std::array<f32, 4> tangent{1.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 2> uv0{0.0f, 0.0f};
    u32 color = 0xFFFFFFFFu;
};
static_assert(sizeof(FoliageVertex) == 52);

/// Element id of a vertex that belongs to no Pivot Painter element (trunk: only the trunk bend).
inline constexpr u32 kNoFoliagePivot = 0xFFFFFFFFu;
/// Elements chained above one vertex at most (twig -> branch -> limb -> bough).
inline constexpr u32 kMaxFoliagePivotDepth = 4;

/// One Pivot Painter element (32 B, 8 u32 in the pivot buffer): a rigid part (branch, twig card,
/// frond) rotating around `pivot`, its attachment point, after its children. Mesh-local, scale 1.
struct FoliagePivotElement {
    std::array<f32, 3> pivot{0.0f, 0.0f, 0.0f};
    /// bits 0-19: parent element (0xFFFFF = hangs from the trunk), bit 20: leaf (no children),
    /// bits 24-31: depth (0 = attached to the trunk).
    u32 parent_flags = 0xFFFFFu;
    std::array<f32, 3> axis{0.0f, 1.0f, 0.0f}; ///< unit direction from the pivot into the element
    f32 extent = 0.0f;                          ///< farthest element vertex from the pivot (m)
};
static_assert(sizeof(FoliagePivotElement) == 32);

inline constexpr u32 kFoliagePivotParentMask = 0xFFFFFu;
inline constexpr u32 kFoliagePivotLeafBit = 1u << 20u;

[[nodiscard]] constexpr u32 foliage_pivot_parent(u32 parent_flags) noexcept {
    return (parent_flags & kFoliagePivotParentMask) == kFoliagePivotParentMask ? kNoFoliagePivot
                                                                               : (parent_flags & kFoliagePivotParentMask);
}
[[nodiscard]] constexpr bool foliage_pivot_leaf(u32 parent_flags) noexcept { return (parent_flags & kFoliagePivotLeafBit) != 0u; }
[[nodiscard]] constexpr u32 foliage_pivot_depth(u32 parent_flags) noexcept { return parent_flags >> 24u; }

/// Per-vertex element ids and the elements of one mesh (foliage::bake_pivots).
struct FoliagePivots {
    std::vector<u32> vertex_element; ///< one per vertex, kNoFoliagePivot = trunk
    std::vector<FoliagePivotElement> elements;
    u32 trunk_vertices = 0;
    u32 contact_pivots = 0; ///< elements pivoting at their contact with a larger piece
    /// ... of which the pivot lies > 1/4 of the piece size from the vertex nearest the trunk axis
    /// (the pre-item-191 pivot): pieces that used to swing around the wrong end.
    u32 moved_pivots = 0;
    /// Wind bound inputs (mesh-local, scale 1), over the elements the shaders follow per vertex
    /// (kMaxFoliagePivotDepth): the largest sum of a vertex's distances to its branch pivots, and the
    /// largest distance of a leaf vertex to its own pivot (wind_max_displacement, hierarchy motion).
    f32 branch_reach = 0.0f;
    f32 leaf_reach = 0.0f;
};

/// One material range of a foliage mesh (one indirect draw per LOD and phase).
struct PbrFoliageMeshPart {
    u32 first_index = 0;
    u32 index_count = 0;
    PbrMaterialData material{};
};

struct PbrFoliageMesh {
    rhi::BufferHandle vertex_buffer{}; ///< FoliageVertex[]
    rhi::BufferHandle index_buffer{};  ///< u32 indices
    std::vector<PbrFoliageMeshPart> parts;
    bool has_colors = false; ///< false = procedural wind weights (height, axis distance)
    /// Pivot Painter data (u32 storage buffer): vertex element ids at [0, pivot_base), then the
    /// FoliagePivotElement of element e at pivot_base + 8 e (pivot_base a multiple of 4: the shaders
    /// read uint4 entries). Invalid = no elements (legacy wind).
    rhi::BufferHandle pivots{};
    u32 pivot_base = 0;
    f32 pivot_branch_reach = 0.0f; ///< FoliagePivots::branch_reach
    f32 pivot_leaf_reach = 0.0f;   ///< FoliagePivots::leaf_reach
};

/// Local-space bounds of a species at scale 1 (sphere around `center`, plant height for sway).
struct FoliageBounds {
    std::array<f32, 3> center{0.0f, 0.5f, 0.0f};
    f32 radius = 1.0f;
    f32 height = 1.0f; ///< max local Y (trunk sway is weighted by (y / height)^2)
};

/// RGBA8 1024^2 atlases of one species (mip chain <= kFoliageImpostorMaxMips): albedo + coverage
/// alpha (linear, base color baked in) and object-space normal (rgb * 0.5 + 0.5) + thickness.
struct PbrFoliageImpostor {
    rhi::TextureHandle albedo_alpha{};
    rhi::TextureHandle normal_thickness{};
};

struct PbrFoliageSpecies {
    PbrFoliageMesh lod0;
    PbrFoliageMesh lod1;            ///< no parts = lod0 again
    PbrFoliageImpostor impostor{};  ///< invalid = no impostor LOD
    FoliageBounds bounds{};
    f32 lod1_distance_m = 30.0f;
    f32 impostor_distance_m = 80.0f; ///< 0 or no impostor textures = LOD1 until cull distance
    f32 cull_distance_m = 400.0f;
    f32 fade_width_m = 4.0f;
    u32 first_instance = 0; ///< range inside PbrFoliageData::instances
    u32 instance_count = 0;
    bool cast_shadows = true;
    f32 trunk_sway = 1.0f;
    f32 branch_flutter = 1.0f;
    f32 leaf_jitter = 1.0f;
    /// Hierarchical wind (meshes with pivots): elements rotate around their attachment points
    /// (branch -> twig) and the trunk bends length-preserving; false = legacy translation weights.
    bool pivot_wind = false;
};

/// One frame of the wind field. `scroll_offset` is integrated on the CPU (offset += direction *
/// scroll_speed * dt) so script changes never make the gust noise jump.
struct FoliageWindState {
    std::array<f32, 2> direction{1.0f, 0.0f};
    f32 strength = 0.0f;
    f32 gust_strength = 0.0f;
    f32 turbulence_scale_m = 24.0f;
    std::array<f32, 2> scroll_offset{0.0f, 0.0f};
    f32 time_s = 0.0f;
    f32 interaction_strength = 1.0f;
    /// Item 191 hierarchical motion of pivot-wind species: branches 5-10 deg at 1-2 Hz, leaves
    /// 15-30 deg at 4-8 Hz (per element), trunk 1-3 deg (per instance), each instance at its own
    /// rate, plus a gust front travelling downwind through the crown. false = the earlier sways.
    bool hierarchy_motion = false;
    /// Shading normals rotate with the pivot elements (G-Buffer only).
    bool animated_normals = false;
    /// Wind debug view of the foliage G-Buffer: 0 off, 1 hierarchy (pivot depth, leaf weight),
    /// 2 motion weight (foliage_wind.slang foliage_wind_debug_color).
    u32 debug_view = 0;
};

/// Pushes foliage away horizontally (and slightly down) within `radius` meters.
struct FoliageInteractor {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 radius = 0.8f;
};

/// Foliage of one frame. Current and previous wind/interactors feed the motion vectors.
struct PbrFoliageData {
    rhi::BufferHandle instances{}; ///< storage buffer of FoliageInstance (owned by the caller)
    u32 instance_count = 0;
    std::vector<PbrFoliageSpecies> species; ///< at most kMaxFoliageSpecies
    FoliageWindState wind{};
    FoliageWindState prev_wind{};
    std::vector<FoliageInteractor> interactors;      ///< at most kMaxFoliageInteractors
    std::vector<FoliageInteractor> prev_interactors;
    bool occlusion_culling = true; ///< 2-phase Hi-Z (false = frustum/distance only)
    /// CSM cascades (from the nearest) whose casters use the LOD1 mesh; later cascades draw every
    /// caster of a species with an impostor as that impostor (4 = mesh casters in every cascade).
    u32 shadow_mesh_cascades = 4;
};

/// GPU counters of one completed foliage frame (read back without waiting).
struct FoliageStats {
    u32 total_instances = 0;
    u32 visible_instances = 0;          ///< passed distance, frustum and both occlusion phases
    std::array<u32, 3> lod_instances{}; ///< LOD0 / LOD1 / impostor draws (fade bands count twice)
    u32 phase1_rejected = 0;            ///< failed the previous-frame Hi-Z test
    u32 phase2_recovered = 0;           ///< ... but passed the current-frame Hi-Z test
    u32 shadow_casters = 0;             ///< mesh + impostor casters summed over cascades (fade bands count twice)
    u32 camera_draw_calls = 0;          ///< indirect G-Buffer draws of the last recorded frame (both phases)
    u32 shadow_draw_calls = 0;          ///< indirect shadow draws of the last recorded frame (all cascades)
    bool valid = false;
};

namespace foliage {

/// Terrain heights (entity-local meters) for the scatter; `origin` is the world position of
/// sample (0, 0).
struct HeightfieldView {
    std::span<const f32> heights;
    u32 width = 0;
    u32 depth = 0;
    f32 spacing_m = 1.0f;
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    /// Local XZ rectangles (min x, min z, max x, max z) left empty: min <= p < max, like terrain holes.
    std::span<const std::array<f32, 4>> holes;
};

/// RGBA8 splat map covering the terrain extent (layers 4 * map_index + channel).
struct SplatView {
    std::span<const u8> rgba;
    u32 width = 0;
    u32 height = 0;
};

/// Density accounting of one species' scatter (placements excluded): `requested` = instances the
/// density and rules ask for (estimated from the coarser grid when density x area exceeds
/// 4 x max_instances), `kept` = instances left after the max_instances thinning. kept < requested
/// means max_instances cut the density.
struct ScatterBudget {
    u64 requested = 0;
    u32 kept = 0;
};

struct ScatterResult {
    std::vector<FoliageInstance> instances; ///< sorted by species, then chunk
    std::vector<std::array<u32, 2>> ranges; ///< (first, count) per species
    std::vector<ScatterBudget> budget;      ///< per species
};

/// Deterministic jittered-grid scatter of every species (same inputs = same bytes). Rules:
/// density, height range, slope (normal.y >= min_normal_y), splat weight, holes and max_instances.
/// FoliageSpecies.placements (first kMaxFoliagePlacements finite ones with scale > 0) are added as
/// given and never thinned: the scatter is thinned to max_instances minus their count.
/// ScatterResult.budget reports per species how much of the requested density was kept.
[[nodiscard]] ScatterResult scatter_foliage(const ecs::FoliageField& field, const HeightfieldView& terrain,
                                            std::span<const SplatView> splats);

/// Hemi-octahedral mapping of an upper-hemisphere direction (y >= 0) to [0, 1]^2 and back.
[[nodiscard]] Vec2 hemi_oct_encode(Vec3 dir) noexcept;
[[nodiscard]] Vec3 hemi_oct_decode(Vec2 uv) noexcept;
/// View direction (object space, toward the viewer) baked into impostor cell (x, y).
[[nodiscard]] Vec3 impostor_cell_direction(u32 x, u32 y) noexcept;

/// Inputs of one vertex for the wind mirror (shaders/pbr/foliage_wind.slang).
struct WindVertex {
    Vec3 local_position{0.0f};
    Vec3 local_normal{0.0f, 1.0f, 0.0f};
    u32 color = 0xFFFFFFFFu;
    bool has_color = false;
};

struct WindSpecies {
    f32 height = 1.0f;
    f32 trunk_sway = 1.0f;
    f32 branch_flutter = 1.0f;
    f32 leaf_jitter = 1.0f;
    /// Pivot elements of the drawn mesh (empty = legacy wind) and the bounds radius (scale 1) that
    /// bounds every vertex's distance to a pivot (wind_max_displacement).
    std::span<const FoliagePivotElement> pivots{};
    f32 radius = 0.0f;
    /// Hierarchy-motion bound (FoliagePivots::branch_reach / leaf_reach, scale 1); both 0 = use the
    /// bounds diameter (the loose bound).
    f32 branch_reach = 0.0f;
    f32 leaf_reach = 0.0f;
};

/// World-space displacement of a vertex by wind and interactors. `vertex_element` is the vertex's
/// pivot element (pivot wind when species.pivots is not empty). `lod_fade` scales the wind (not the
/// interactors): wind_lod_fade of the camera distance.
[[nodiscard]] Vec3 wind_displacement(const FoliageWindState& wind, std::span<const FoliageInteractor> interactors,
                                     const FoliageInstance& instance, const WindSpecies& species,
                                     const WindVertex& vertex, u32 vertex_element = kNoFoliagePivot,
                                     f32 lod_fade = 1.0f) noexcept;
/// Wind (WPO) fade band of a species with an impostor: full wind up to x, none from y on, where y is
/// the start of the LOD1 -> impostor cross-fade, so the static impostor meets a static mesh (no pop).
/// {0, 0} = no fade (no impostor LOD).
[[nodiscard]] std::array<f32, 2> wind_lod_band(f32 lod1_end, f32 impostor_end, f32 fade_width, bool has_impostor) noexcept;
/// 1 up to band[0], 0 from band[1] on, smoothstep between (band[1] <= band[0]: always 1).
[[nodiscard]] f32 wind_lod_fade(std::array<f32, 2> band, f32 distance) noexcept;
/// Pivot Painter elements of a mesh (mesh-local positions, triangle list), deterministic. Parts
/// that do not share a welded vertex are elements; those touching the trunk axis near the ground
/// (or long and near the axis) are the trunk. Each element pivots at its vertex nearest to the trunk
/// axis and hangs from the nearest larger element there (1.5x extent), else from the trunk.
[[nodiscard]] FoliagePivots bake_pivots(std::span<const Vec3> positions, std::span<const u32> indices);
/// Upper bound of |wind_displacement| (culling spheres grow by it so swaying edges never pop).
[[nodiscard]] f32 wind_max_displacement(const FoliageWindState& wind, std::span<const FoliageInteractor> interactors,
                                        const WindSpecies& species, f32 scale) noexcept;
/// Rotated, scaled vertex position relative to the instance base (before wind).
[[nodiscard]] Vec3 instance_local_to_world(const FoliageInstance& instance, Vec3 local) noexcept;

} // namespace foliage

} // namespace yr::render
