#pragma once

// Item 204 (Phase D1-b): tetrahedral XPBD soft tissue (face, biceps, belly) on top of the skinned
// character. Each region is an embedded lattice: the body voxels (rig_voxel) inside a bind-space
// spheroid are split into Freudenthal (Kuhn) tetrahedra, six per cube, with the cell size searched
// so a region has 100..300 tetrahedra (own tetrahedralizer, no TetGen). Lattice nodes are skinned
// like the surface (inverse-distance blend of the nearest vertices' weights); nodes in the bone
// core capsule and outside the spheroid are pinned to their skinned position. The solver is the
// "small steps" XPBD of the C2 cable (one iteration per substep, multipliers reset every substep)
// with edge (rest = this frame's skinned shape, shortened along the muscle fibre by activation),
// volume (rest = skinned volume scaled to the region's bind volume, restores LBS volume loss), goal
// (skinned position) and core capsule
// constraints; damping acts on the velocity relative to the skinned motion. Surface vertices are
// embedded with barycentric coordinates: vertex offset = sum bary * (node - skinned node) * falloff.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

/// One soft region (bind space, metres).
struct SoftTissueRegionDesc {
    std::string name;                 ///< face | biceps_l | biceps_r | belly (or custom)
    std::string bone;                 ///< core capsule start joint (and fibre axis start)
    std::string bone_end;             ///< core capsule end joint; empty: bone + end_offset
    Vec3 end_offset{0.0f, 0.15f, 0.0f};
    Vec3 center{0.0f};                ///< spheroid centre
    Vec3 axis{0.0f, 1.0f, 0.0f};      ///< spheroid symmetry axis (unit)
    f32 radius_axis = 0.1f;
    f32 radius_perp = 0.1f;
    f32 core_ratio = 0.7f;            ///< core radius = ratio x nearest embedded vertex distance to the bone
    u32 min_tets = 100;
    u32 max_tets = 300;
    /// Activation source: "" = manual (MCP), else three joints (shoulder, elbow, wrist) whose
    /// flex angle maps 20..120 deg to activation 0..1.
    std::array<std::string, 3> flex_joints{};
    f32 contraction = 0.0f;           ///< fibre (bone axis) shortening at activation 1 (0..0.5)
};

/// Solver parameters (per region). Frequencies are converted to compliances with the region's
/// mean node mass, so they do not depend on the lattice cell size.
struct SoftTissueParams {
    f32 goal_hz = 4.0f;               ///< spring to the skinned position (jiggle frequency)
    f32 edge_hz = 12.0f;              ///< shape stiffness
    f32 volume_compliance = 0.0f;     ///< 0 = incompressible (hard)
    /// Volume rest = skinned tet volume x (1 + restore x (bind / skinned region volume - 1)): the
    /// region's LBS volume loss is put back, spread over the tets in proportion (no local blobs).
    f32 volume_restore = 1.0f;
    f32 damping = 9.0f;               ///< 1/s on the velocity relative to the skinned motion
    f32 density = 1000.0f;            ///< kg/m^3
    f32 gravity_scale = 0.0f;         ///< 0: the bind shape already holds gravity (inertia still jiggles)
    u32 substeps = 4;
    f32 max_dt = 1.0f / 20.0f;        ///< longer frames are clamped (hitch guard)
    f32 sleep_speed = 0.005f;         ///< m/s relative RMS; 0 = never sleep
    u32 sleep_steps = 20;
    f32 explode_offset_m = 0.1f;      ///< larger offset (or non-finite) = explosion: reset to skinned
};

/// Presets for a conditioned humanoid (MPFB game-engine names): face, biceps_l, biceps_r, belly.
/// Centres / radii come from the rig's bind joints and height, so other proportions fit too.
[[nodiscard]] Result<std::vector<SoftTissueRegionDesc>> default_soft_tissue_regions(const CharacterRig& rig);

/// Embedded tetrahedral lattice of one region (bind space).
/// Nodes per embedded vertex: Shepard average of the lattice nodes within 1.75 cells (Wendland C2
/// kernel), the largest weights kept. Smooth across tetrahedra (a single-tet barycentric embedding
/// creases the surface along the lattice facets).
inline constexpr u32 kSoftEmbedNodes = 16;

struct SoftTissueMesh {
    std::string name;
    f32 cell_m = 0.0f;
    std::vector<Vec3> rest;                       ///< lattice nodes
    std::vector<std::array<u32, 4>> node_joints;  ///< skin influences (deform joint indices)
    std::vector<Vec4> node_weights;
    std::vector<u8> pinned;                       ///< 1 = follows the skinned position
    std::vector<f32> mass;                        ///< kg (lumped)
    std::vector<std::array<u32, 4>> tets;         ///< positive bind volume
    std::vector<f32> tet_volume;                  ///< bind volume (m^3)
    std::vector<std::array<u32, 2>> edges;        ///< unique tetrahedron edges
    std::vector<u32> embed_vertex;                ///< surface vertex index
    std::vector<std::array<u32, kSoftEmbedNodes>> embed_nodes;   ///< lattice nodes of that vertex
    std::vector<std::array<f32, kSoftEmbedNodes>> embed_weights; ///< smooth weights x falloff (0 = unused)
    u32 core_joint = 0, core_end_joint = 0;       ///< capsule ends (bind heads; end may use end_offset)
    Vec3 core_a{0.0f}, core_b{0.0f};              ///< bind-space capsule segment
    f32 core_radius = 0.0f;
    std::array<i32, 3> flex{-1, -1, -1};          ///< activation joints (shoulder, elbow, wrist), -1 = manual
    std::array<Vec3, 3> flex_bind{};              ///< their bind heads
    f32 flex_rest_deg = 0.0f;                     ///< bind flex angle (activation 0 up to +10 deg)
    Vec3 fibre{0.0f, 1.0f, 0.0f};                 ///< bind-space muscle fibre direction
    f32 contraction = 0.0f;
    u32 free_nodes = 0;
};

/// Builds the lattice, anchors and embedding of `desc` on `mesh` (the rig's bind mesh).
[[nodiscard]] Result<SoftTissueMesh> build_soft_tissue(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                       const SoftTissueRegionDesc& desc);

/// Same for several regions, voxelizing the body once.
[[nodiscard]] Result<std::vector<SoftTissueMesh>> build_soft_tissue_regions(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                                            std::span<const SoftTissueRegionDesc> descs);

/// Activation 0..1 from the region's flex joints (0 when manual).
[[nodiscard]] f32 soft_tissue_auto_activation(const SoftTissueMesh& mesh, std::span<const Mat4> palette) noexcept;

/// Linear blend skinning of a bind point with up to four influences.
[[nodiscard]] Vec3 skin_point(std::span<const Mat4> palette, const std::array<u32, 4>& joints, const Vec4& weights,
                              const Vec3& p) noexcept;

struct SoftTissueStepStats {
    f32 rms_rel_speed = 0.0f;   ///< m/s, free nodes, relative to the skinned motion
    f32 max_rel_speed = 0.0f;
    f32 max_offset_m = 0.0f;    ///< largest node offset from its skinned position
    f32 volume_ratio = 1.0f;    ///< current / bind volume of the region
    f32 skinned_volume_ratio = 1.0f; ///< pure LBS / bind volume (comparison)
    f32 activation = 0.0f;
    u32 inverted_tets = 0;
    u32 core_contacts = 0;      ///< nodes pushed out of the core capsule this step
    u32 substeps = 0;
    bool sleeping = false;
    bool exploded = false;      ///< reset to the skinned shape this step
};

/// XPBD state of one region in world space. Allocation free after reset().
class SoftTissueSolver {
public:
    /// `rest_delta` (item 225, optional, one per node): bind-space displacement of the rest shape by
    /// the facial morph (X = X0 + Bx * w). Targets, rest lengths and rest volumes then follow the
    /// expression, so the tissue swings about the morphed shape and never pulls it back.
    void reset(const SoftTissueMesh& mesh, const SoftTissueParams& params, std::span<const Mat4> palette,
               const Mat4& root_world, std::span<const Vec3> rest_delta = {});
    /// Advances dt; activation < 0 = automatic (flex joints, else 0).
    SoftTissueStepStats step(f32 dt, std::span<const Mat4> palette, const Mat4& root_world, f32 activation = -1.0f,
                             std::span<const Vec3> rest_delta = {});
    /// Node offsets in character (model) space: rotate(root_world)^T * (x - skinned).
    [[nodiscard]] std::span<const Vec4> node_offsets() const noexcept { return offsets_; }
    [[nodiscard]] std::span<const Vec3> positions() const noexcept { return x_; }
    [[nodiscard]] std::span<const Vec3> targets() const noexcept { return target_; }
    [[nodiscard]] const SoftTissueMesh* mesh() const noexcept { return mesh_; }
    [[nodiscard]] const SoftTissueParams& params() const noexcept { return params_; }
    [[nodiscard]] bool initialized() const noexcept { return mesh_ != nullptr; }

private:
    void skin_targets(std::span<const Mat4> palette, const Mat4& root_world, std::span<const Vec3> rest_delta,
                      std::vector<Vec3>& out) const;

    const SoftTissueMesh* mesh_ = nullptr;
    SoftTissueParams params_{};
    std::vector<Vec3> x_, v_, target_, target_prev_, sub_target_, sub_prev_, p_;
    std::vector<f32> w_, edge_rest_, vol_rest_;
    SoftTissueStepStats last_{};
    std::vector<Vec4> offsets_;
    f32 alpha_goal_ = 0.0f, alpha_edge_ = 0.0f;
    u32 calm_steps_ = 0;
};

/// CPU reference of the GPU embedding: positions[embed_vertex] += sum weights * offsets[nodes].
void apply_soft_offsets(const SoftTissueMesh& mesh, std::span<const Vec4> node_offsets, std::span<Vec3> positions) noexcept;

/// Embedded vertices of `mesh` inside its core capsule (posed by `palette`), positions in model space.
[[nodiscard]] u32 count_core_penetrations(const SoftTissueMesh& mesh, std::span<const Mat4> palette,
                                          std::span<const Vec3> positions) noexcept;

/// Region names list parser: "" -> none, "all" -> every preset, else comma separated names.
[[nodiscard]] std::vector<std::string> parse_soft_tissue_list(std::string_view list);

} // namespace yr::animation
