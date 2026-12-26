#pragma once

// Item 202 (Phase D1-a) Character Conditioner: turns a humanoid source (mesh + joints + sparse
// skin weights, e.g. the MPFB2 / MakeHuman CC0 base through tools/character_conditioner) into an
// engine character:
//  1. units / axes (source units -> m, Y up, feet on y = 0, root under the pelvis, target height)
//  2. A-pose normalization: each upper arm chain is rotated about its shoulder to `arm_angle_deg`
//     below horizontal by skinning the mesh with the source weights, then the bind is re-baked
//     (a T-pose source ends in the same pose)
//  3. at most `max_influences` weights per vertex (largest kept, renormalized to sum 1)
//  4. two layers: animation joints (source) + deform-only twist joints (upper arm, forearm, thigh)
//     whose weights are split from their bone by the vertex position along the bone
//  5. procedural clips (idle, walk, stop, reach with a "contact" event) and three extreme QA poses
//  6. extreme-pose QA (forearm / upper-arm / thigh volume loss, inverted triangles, edge stretch,
//     LBS without vs with the twist layer) + rig_qa (analyze_rig) on the deform skeleton
//  7. optional strand hair (Phase J-1): a recipe is grown on the conditioned head, checked, written as
//     <name>.hair.json and named by the character description
//  8. optional clips of another character (Phase J-2), retargeted to this body's proportions
// Output: <name>.glb (skin + clips), <name>.character.json (CharacterDesc), <name>.provenance.json
// and <name>.condition_report.json in output_dir; sources with body measurements (pack:body) also get
// <name>.body_measurements.json (schemas/yun.body_measurements.schema.json).

#include "yunreal/animation/character_lod.hpp"
#include "yunreal/animation/character_rig.hpp"
#include "yunreal/animation/clip_retarget.hpp"
#include "yunreal/animation/gltf_rig_export.hpp"
#include "yunreal/animation/hair_groom.hpp"
#include "yunreal/animation/joint_limits.hpp"
#include "yunreal/animation/pose_correctives.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace yr::animation {

struct CharacterSourceJoint {
    std::string name;
    i32 parent = -1;
    std::array<f32, 3> head{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> tail{0.0f, 1.0f, 0.0f};
};

struct CharacterSourceFile {
    std::string path;
    std::string sha256;
};

struct CharacterSourceLicense {
    std::string spdx;
    std::string author;
    std::string source_url;
    std::string title;
    /// Item 207: required (with author) for "self-generated" — how the asset was made without any
    /// third-party input (tool / procedure), so the claim is auditable instead of a free pass.
    std::string basis;
};

/// schemas/yun.body_measurements.schema.json: metres, chest / waist / hip / neck are circumferences.
struct BodyMeasurements {
    u32 version = 1;
    std::string units = "m";
    f32 height = 0.0f;
    f32 shoulder_width = 0.0f;
    f32 chest = 0.0f;
    f32 waist = 0.0f;
    f32 hip = 0.0f;
    f32 arm_length = 0.0f;
    f32 inseam = 0.0f;
    f32 neck = 0.0f;
};

/// `<name>.source.json` (tools/character_conditioner/mpfb_extract.py, packs/body/tools/mhr_body.py).
struct CharacterSource {
    std::string name;
    f32 unit_scale = 1.0f;     ///< source units -> meters
    std::string up = "y";      ///< "y" | "z"
    std::string forward = "+z";
    CharacterSourceLicense license;
    std::string modifications; ///< what the source tool changed (Apache-2.0 4(b)); goes into the provenance
    std::optional<BodyMeasurements> body_measurements;
    std::vector<CharacterSourceFile> files;
    std::vector<std::array<f32, 3>> positions;
    std::vector<std::array<u32, 3>> triangles;
    std::vector<CharacterSourceJoint> joints;              ///< parents precede children
    std::vector<std::vector<std::array<f32, 2>>> influences; ///< per vertex [joint, weight]
    /// Phase J-2b, optional. uv_triangles index uvs per triangle corner (glTF convention, v down); vertices on
    /// a seam are repeated in the output mesh. pose_correctives: .correctives.bin file next to the source, in
    /// source units and vertex / joint order.
    std::vector<std::array<f32, 2>> uvs;
    std::vector<std::array<u32, 3>> uv_triangles;
    std::string pose_correctives;
};

/// Phase J-2: clips of another humanoid GLB / glTF, added as `<prefix><clip name>`.
struct CharacterRetargetSource {
    std::string path;
    std::vector<std::string> clips; ///< empty = every clip except qa_*
    std::string prefix = "rt_";
    ClipRetargetOptions options;
};

struct CharacterConditionOptions {
    std::string source_path;       ///< .source.json (condition_character only)
    std::string output_dir;        ///< condition_character only
    std::string name;              ///< output base name; empty = source name
    /// 0 = keep the source height; nullopt = 1.78, or the source height when it has body measurements.
    std::optional<f32> target_height_m;
    f32 arm_angle_deg = 45.0f;     ///< A-pose: upper arm below horizontal
    u32 max_influences = 4;
    f32 min_weight = 0.005f;       ///< smaller influences are dropped before renormalizing
    bool twist_joints = true;
    /// Phase J-2b: 1 = one twist joint per bone with the ratios below; 2 or 3 = the whole roll spread linearly
    /// over that many joints per upper arm, forearm and thigh (the ratios are then not used).
    u32 twists_per_bone = 1;
    f32 forearm_twist_ratio = 0.5f;
    f32 upperarm_twist_ratio = -0.5f;
    f32 thigh_twist_ratio = -0.5f;
    bool clips = true;
    bool qa = true;
    /// Item 211: compare position-only vs skinned (pose-displacement) LODs on the qa_* poses
    /// (needs qa and clips); off = report unchanged.
    bool skinned_lods = false;
    /// Phase J-1: strand hair recipe (nullopt = none, outputs unchanged).
    std::optional<HairRecipe> hair;
    std::vector<CharacterRetargetSource> retarget; ///< Phase J-2 (empty = none, outputs unchanged)
    std::array<f32, 4> base_color{0.82f, 0.84f, 0.86f, 1.0f};
    /// "self-generated" needs license.author and license.basis (item 207).
    std::string spdx_allow_list = "CC0-1.0,CC-BY-4.0,MIT,Apache-2.0,OFL-1.1,self-generated";
};

struct ExtremePoseResult {
    std::string pose;              ///< qa_overhead_twist | qa_deep_squat | qa_cross_twist
    f64 forearm_loss_lbs = 0.0;    ///< worst limb volume loss, twist joints rigid (plain LBS)
    f64 forearm_loss_twist = 0.0;  ///< same pose with the deform layer
    f64 forearm_loss_dqs = 0.0;    ///< same pose, dual quaternion skinning (comparison)
    f64 upperarm_loss_dqs = 0.0;
    f64 thigh_loss_dqs = 0.0;
    f64 upperarm_loss_twist = 0.0;
    f64 thigh_loss_twist = 0.0;
    u32 inverted_triangles = 0;    ///< with the deform layer
    f64 max_edge_stretch = 0.0;    ///< posed / rest edge length, worst edge
    bool passed = true;
};

struct CharacterConditionReport {
    std::string name;
    std::string license;
    u32 vertices = 0;
    u32 triangles = 0;
    u32 animation_joints = 0;
    u32 deform_joints = 0;
    u32 twist_joints = 0;
    f32 source_height_m = 0.0f;
    f32 height_m = 0.0f;
    f32 scale = 1.0f;
    std::array<f32, 2> arm_angle_before_deg{0.0f, 0.0f}; ///< left, right
    std::array<f32, 2> arm_angle_after_deg{0.0f, 0.0f};
    std::array<u32, 8> influence_histogram{};            ///< source influences per vertex (index = count, 7 = 7+)
    u32 truncated_vertices = 0;
    f64 dropped_weight_max = 0.0;
    f64 dropped_weight_mean = 0.0;
    f64 max_weight_sum_error = 0.0;                      ///< |sum - 1| after normalization
    std::vector<std::string> clips;
    std::vector<ExtremePoseResult> extreme_poses;
    bool extreme_passed = true;
    bool rig_qa_passed = true;
    f64 rig_qa_max_twist_volume_loss = 0.0;
    u32 rig_qa_issues = 0;
    std::optional<SkinnedLodReport> skinned_lod; ///< item 211, only with options.skinned_lods
    std::optional<HairQa> hair;                  ///< Phase J-1, only with options.hair
    std::optional<std::vector<ClipRetargetReport>> retargeted; ///< Phase J-2, only with options.retarget
    std::optional<BodyMeasurements> body_measurements;         ///< Phase J-2, scaled with the character
    std::string glb_path;
    std::string character_path;
    std::string provenance_path;
    std::string correctives_path; ///< Phase J-2b, empty without pose correctives
    u32 uv_seam_vertices = 0;     ///< Phase J-2b: vertices added at UV seams
    std::string report_path;
    std::vector<std::string> warnings;
};

struct ConditionedCharacter {
    GltfRigExport rig;
    CharacterDesc desc;
    CharacterConditionReport report;
    std::optional<PoseCorrectives> correctives; ///< Phase J-2b, in the vertex order of rig.mesh
};

[[nodiscard]] Result<CharacterSource> parse_character_source(const std::string& json);

/// License gate, sizes and finite / range checks of a source (also run by condition_character_source).
[[nodiscard]] Result<void> validate_character_source(const CharacterSource& source,
                                                     const CharacterConditionOptions& options);

/// In-memory conditioning (no files): steps 1-6 above.
[[nodiscard]] Result<ConditionedCharacter> condition_character_source(const CharacterSource& source,
                                                                      const CharacterConditionOptions& options,
                                                                      const PoseCorrectives* correctives = nullptr);

/// Reads options.source_path, conditions it and writes the outputs into options.output_dir.
[[nodiscard]] Result<CharacterConditionReport> condition_character(const CharacterConditionOptions& options);

[[nodiscard]] std::string to_json(const CharacterConditionReport& report);

/// Extreme-pose metrics of one palette pair (rigid twist vs deform layer) — exposed for tests.
/// Phase J-2b: correctives deform the bind mesh before skinning, limits clamp the pose first.
[[nodiscard]] Result<ExtremePoseResult> measure_extreme_pose(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                            const ClipDesc& pose_clip, const PoseCorrectives* correctives = nullptr,
                                                            std::span<const JointLimit> limits = {});

} // namespace yr::animation
