#pragma once

// Item 212 (Phase E2): layered garment on the D1-a character, two interchangeable solvers fed the
// same per-frame input (skinning palette, model matrices, root matrix, wind):
//  - XpbdGarment: world-space particles, gravity, "small steps" XPBD (C2 cable / D1-b soft tissue
//    lineage): warp / weft / shear / bend distance links at bind length, long-range attachments,
//    maximum distance from the skinned position, capsule collision with friction and a one-sided
//    outer -> inner layer separation constraint.
//  - ThreadFitGarment: port of the ThreadFit runtime core (MIT, github.com/ycwdjb599-hub/ThreadFit
//    commit 86bfe66, ThreadFit/runtime/src; see THIRD_PARTY_LICENSES.md): displacement field over
//    the skinned guide in the character's in-place frame, guide return spring + Laplacian smoothing,
//    XPBD links at the guide's current length, per-node contact planes, reach radius, co-moving
//    frame inertia, capsule proximity set + swept capsule test, inner layer support.
// Display vertices are the control grid refined 2x (bilinear); a shared display fix-up pushes them
// out of the body capsules (ThreadFit's dense sweep, applied to both solvers).

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

/// Fabric parameters (ThreadFit materials.json "cotton" by default; game approximations).
struct GarmentMaterial {
    f32 gsm_kg_m2 = 0.115f;    ///< areal density
    f32 air = 0.29f;           ///< normal drag exposure
    f32 tangent = 0.05f;       ///< tangential drag
    f32 return_k = 16.0f;      ///< ThreadFit guide return stiffness (1/s^2)
    f32 damping = 5.8f;        ///< 1/s
    f32 friction = 0.16f;
    f32 preload = 1.0f;        ///< ThreadFit hanging tension multiplier
    f32 free_gap_m = 0.005f;   ///< contact clearance
    std::array<f32, 4> compliance{0.0225f, 0.039f, 0.12f, 0.182f}; ///< warp, weft, shear, bend
};

/// Distance link of a sewn-mesh layer (family indexes GarmentMaterial::compliance: 0 structural,
/// 2 shear, 3 bend). Rest length comes from the flat sewing pattern, not from the bind pose.
struct GarmentMeshLink {
    u32 i = 0;
    u32 j = 0;
    f32 rest = 0.0f;
    u8 family = 0;
    f32 strain_limit = 0.0f; ///< Phase J-3b: the fit relaxation lets the link out beyond this strain (0 = never)
};

/// One layer: regular grid, row 0 = pinned edge (waist), rows go down, columns go around.
struct GarmentLayerDesc {
    std::string name;
    u32 rows = 0;
    u32 cols = 0;
    bool closed = true;
    i32 inner = -1;                              ///< layer this one rests on (-1 = body only)
    std::vector<Vec3> bind;                      ///< rows * cols, character bind space (Y up)
    std::vector<std::array<u32, 4>> joints;      ///< deform joint indices
    std::vector<Vec4> weights;
    std::vector<f32> pin;                        ///< 0 fixed .. 1 free
    f32 cover = 1.0f;                            ///< +1/-1: grid normal orientation (outward)
    /// Sewn-mesh layer (Phase I-1): when `mesh_links` is non-empty the grid fields are not used;
    /// XPBD takes the links and triangle normals from here (no tethers, no cut, XPBD only).
    std::vector<GarmentMeshLink> mesh_links;
    std::vector<u32> mesh_triangles;
};

/// Body collision capsule between two deform joints (radius at each end).
struct GarmentCapsuleDesc {
    u32 joint_a = 0;
    u32 joint_b = 0;
    f32 radius_a = 0.05f;
    f32 radius_b = 0.05f;
};

/// Phase I-1b: body surface a sewn garment collides with (character bind space).
struct GarmentBodyMesh {
    std::vector<Vec3> positions;
    std::vector<std::array<u32, 4>> joints;
    std::vector<Vec4> weights;
    std::vector<u32> triangles;   ///< without the head
    std::vector<u8> part;         ///< per vertex: 0 torso / legs, 1 arm. Cloth collides with the part it covers
    std::vector<u8> arm_joint;    ///< per joint: upper arm and below
};

struct GarmentDesc {
    std::vector<GarmentLayerDesc> layers;
    std::shared_ptr<const GarmentBodyMesh> body; ///< set: mesh layers collide with the skin (sewn solver)
    std::vector<GarmentCapsuleDesc> capsules;
    GarmentMaterial material;
    f32 reach_m = 0.25f;     ///< max displacement from the skinned position (pin 1)
    f32 thickness_m = 0.004f; ///< minimum outer - inner separation
    u32 xpbd_substeps = 8;      ///< XPBD: substeps per frame, one constraint iteration each
    u32 xpbd_iterations = 1;    ///< sewn solver: link + contact sweeps per substep
    f32 xpbd_damping = 10.0f;   ///< XPBD: 1/s on the velocity relative to the skinned motion (tuned: 1.5 / 4 / 10)
    u32 threadfit_substeps = 4; ///< ThreadFit Cloth default
    u32 threadfit_passes = 8;   ///< ThreadFit adapter.make_panel default (link sweeps per substep)
};

struct SkirtParams {
    u32 rows = 10;
    u32 cols = 20;
    f32 length_m = 0.0f;      ///< 0: waist to just above the knee
    f32 flare = 0.18f;        ///< hem radius growth over the length (A-line), m
    f32 ease_m = 0.025f;      ///< inner layer clearance from the hips
    f32 layer_gap_m = 0.015f; ///< outer layer offset from the inner
    f32 leg_follow = 0.0f;    ///< hem share of the nearest body (leg) weights; the rest follows the pelvis
};

/// Two-layer skirt (lining + shell) fitted to the rig's bind pose and skinned from the body mesh
/// (inverse-distance blend of the nearest body vertices' weights, smoothed along the grid), plus
/// pelvis / thigh / calf capsules sized from the body.
[[nodiscard]] Result<GarmentDesc> build_skirt_garment(const CharacterRig& rig, const SkinnedMeshData& body,
                                                      const SkirtParams& params = {});

struct GarmentCapsule {
    Vec3 a{0.0f};
    f32 ra = 0.0f;
    Vec3 b{0.0f};
    f32 rb = 0.0f;
};

/// Per-frame input. `palette` / `model` are the animator's (character space, in place).
struct GarmentFrame {
    std::span<const Mat4> palette;
    std::span<const Mat4> model;
    Mat4 root_world{1.0f};
    Vec3 wind_world{0.0f};
    f32 dt = 1.0f / 60.0f;
    /// Phase J-3b: bind-space body surface of this frame (pose correctives), one position per body vertex.
    /// Sewn solver only; any other size than the built body's keeps the built one.
    std::span<const Vec3> body_positions{};
};

struct GarmentStepStats {
    f64 ms = 0.0;
    u32 capsule_hits = 0;
    f32 max_speed = 0.0f; ///< free node speed relative to the root frame, m/s
    bool non_finite = false;
};

/// Sewing-pattern garment as written by pack:garment (`*.garment.json`; metres, Y up, +Z front).
struct SewnPattern {
    std::string name;
    std::string material;                       ///< .yun.mat.json (optional), relative to the scene
    std::vector<std::array<f32, 3>> positions;  ///< panels placed around the body
    std::vector<std::array<f32, 2>> pattern_uv; ///< flat panel coordinates (rest shape)
    std::vector<std::array<f32, 2>> uvs;        ///< texture atlas coordinates (optional)
    std::vector<std::array<u32, 4>> quads;
    std::vector<std::array<u32, 2>> seams;      ///< vertex pairs sewn together
    std::vector<f32> reach_m;                   ///< anchors: max distance from the draped skin point (0 = waist line: pinned,
                                                ///< keeps its height while sewn on; -1 = free; optional)
    /// Phase J-3b: strain the fitted cloth may keep along warp (panel y), weft (panel x) and bias (45 degrees).
    /// Where the garment stays tighter with resting and hanging arms, the pattern is let out. All 0 = as drafted.
    std::array<f32, 3> strain_limit{};
};

struct SewnGarmentParams {
    f32 reach_m = 0.3f;          ///< of ordinary (free) nodes
    u32 sew_iterations = 600;    ///< panel placement -> body
    f32 drape_seconds = 1.5f;    ///< gravity in the rest pose before anything moves
    u32 relax_rounds = 3;        ///< hold poses + let out, only for patterns with a strain_limit
    u32 relax_steps = 14;        ///< solver steps per held pose
    f32 relax_max = 0.2f;        ///< a link is let out by at most this share of its drafted length
};

/// Smooth render mesh of one sewn layer: one Catmull-Clark refinement of the solver quads, with the
/// pattern's UV seams kept. `point_*` is a sparse matrix from solver nodes to refined points.
struct SewnDisplay {
    std::vector<u32> point_first;           ///< points + 1 offsets into point_node / point_weight
    std::vector<u32> point_node;
    std::vector<f32> point_weight;
    std::vector<u32> point_triangles;
    std::vector<u32> point_of;              ///< render vertex -> refined point
    std::vector<Vec2> uvs;                  ///< per render vertex
    std::vector<u32> indices;
};

struct SewnGarment {
    GarmentDesc desc;                            ///< one mesh layer per pattern (seams welded), innermost first
    std::vector<std::vector<u32>> node_of;       ///< per layer: pattern vertex -> solver node
    std::vector<SewnDisplay> display;            ///< per layer
    std::vector<f32> let_out;                    ///< Phase J-3b: per layer, mean growth of the rest lengths (0 = as drafted)
};

[[nodiscard]] Result<SewnPattern> parse_sewn_pattern(std::string_view json);

/// Welds the seams, links quad edges / diagonals / bends with flat-pattern rest lengths, sews the
/// panels onto the rest-pose body surface, pins the top opening (neckline / waistline) of each piece,
/// limits the anchors to their reach and lets everything drape under gravity. Patterns are worn over
/// each other in order (the first one lies on the skin).
[[nodiscard]] Result<SewnGarment> build_sewn_garment(const CharacterRig& rig, const SkinnedMeshData& body,
                                                     std::span<const SewnPattern> patterns, const SewnGarmentParams& params = {});

class GarmentSolver {
public:
    virtual ~GarmentSolver() = default;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
    /// Snaps every node to its skinned position (no velocity).
    virtual void reset(const GarmentFrame& frame) = 0;
    virtual GarmentStepStats step(const GarmentFrame& frame) = 0;
    /// Control node positions of one layer, character space (root frame).
    [[nodiscard]] virtual std::span<const Vec3> nodes(u32 layer) const = 0;
    /// Node velocities relative to the root frame (m/s), character space.
    [[nodiscard]] virtual std::span<const Vec3> velocities(u32 layer) const = 0;
    /// Disables the links of `layer` crossing the grid segment (row/col coordinates) a -> b.
    /// Returns the number of links removed. Takes effect on the next step.
    virtual u32 cut(u32 layer, const Vec2& a, const Vec2& b) = 0;
    [[nodiscard]] virtual u32 link_count() const noexcept = 0;
    /// Sewn solver: moves points of a layer's refined surface off the body and the inner layer at the last
    /// step's pose. `hint` is a solver node next to each point. Character space; the grid solvers do nothing.
    virtual void push_out(u32 layer, std::span<const u32> hint, std::span<Vec3> points) const {
        (void)layer, (void)hint, (void)points;
    }
};

[[nodiscard]] std::unique_ptr<GarmentSolver> make_xpbd_garment(const GarmentDesc& desc);
/// Refined positions, normals and tangents (render vertices) of one sewn layer at the solver's last pose.
struct SewnDisplayFrame {
    std::vector<Vec3> points, point_normals; ///< refined points (seams closed)
    std::vector<Vec3> positions, normals;    ///< per render vertex
    std::vector<Vec4> tangents;
};
void update_sewn_display(const SewnDisplay& mesh, const GarmentSolver& solver, u32 layer, SewnDisplayFrame& out);

[[nodiscard]] std::unique_ptr<GarmentSolver> make_threadfit_garment(const GarmentDesc& desc);

/// LBS of the control grid (character space).
void skin_garment_layer(const GarmentLayerDesc& layer, std::span<const Mat4> palette, std::span<Vec3> out);
/// Capsules of the desc posed by `model` (character space).
void pose_garment_capsules(const GarmentDesc& desc, std::span<const Mat4> model, std::vector<GarmentCapsule>& out);

/// Display mesh of one layer: control grid refined 2x (bilinear), rows 2R - 1, columns 2C (closed).
struct GarmentDisplay {
    u32 rows = 0;
    u32 cols = 0;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;  ///< outward (cover applied)
    std::vector<u32> indices;
};
void build_garment_display(const GarmentLayerDesc& layer, std::span<const Vec3> nodes, GarmentDisplay& out);
/// Recomputes the outward normals after the display positions changed (e.g. capsule push-out).
void update_display_normals(const GarmentLayerDesc& layer, GarmentDisplay& out);
/// Pushes display vertices out of the capsules (+ clearance). Returns vertices moved.
u32 push_out_of_capsules(std::span<Vec3> positions, std::span<const GarmentCapsule> capsules, f32 clearance);
/// Display fix-up for layer order: outer vertices closer than `thickness` to the inner display
/// surface along its normal move out (same index = same grid position). Returns vertices moved.
u32 push_out_of_layer(std::span<Vec3> outer, const GarmentDisplay& inner, f32 thickness);

/// Quality of one frame on the display meshes (layers in desc order).
struct GarmentQuality {
    u32 vertices = 0;
    u32 in_body = 0;        ///< display vertices inside a capsule (no clearance)
    u32 in_inner = 0;       ///< outer layer display vertices behind the inner layer (order inversion)
    u32 nodes_in_body = 0;  ///< control nodes inside a capsule (raw solver output)
    f32 max_depth_m = 0.0f; ///< deepest capsule penetration
    f32 max_stretch = 0.0f; ///< structural (warp / weft) control links: length / bind - 1
    std::vector<f32> stretch; ///< every structural link strain (for percentiles)
};
[[nodiscard]] GarmentQuality measure_garment(const GarmentDesc& desc, std::span<const GarmentDisplay> display,
                                             std::span<const std::span<const Vec3>> nodes,
                                             std::span<const GarmentCapsule> capsules);

} // namespace yr::animation
