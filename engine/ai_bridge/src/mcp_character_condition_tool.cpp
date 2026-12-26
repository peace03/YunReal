// Item 208 (D1-a IMPOSSIBLE follow-up): MCP character.condition -> animation::condition_character.
// Conditions a `<name>.source.json` (tools/character_conditioner/mpfb_extract.py output: license,
// positions, triangles, joints, influences) into a game-ready character: SPDX license gate, unit /
// up axis, target height, A-pose, influence cap + renormalisation, twist joints, clips and the
// extreme-pose / rig QA. Writes <name>.glb, .character.json, provenance and report to output_dir.
// Both paths are confined like every other writing tool; the source is only read.

#include "mcp_rig_internal.hpp"

#include "yunreal/animation/character_conditioner.hpp"

#include <cmath>

namespace yr::ai_bridge::rig_tools_detail {

// Request types stay out of the anonymous namespace: glaze reflection needs linkage.
struct CharacterRetargetParams {
    std::string source_path;
    std::vector<std::string> clips;
    std::string prefix = "rt_";
    std::vector<std::array<std::string, 2>> joint_map;
    bool plant_feet = true;
};

struct CharacterConditionParams {
    std::string source_path;
    std::string output_dir;
    std::string name;
    std::optional<f32> target_height_m;
    f32 arm_angle_deg = 45.0f;
    u32 max_influences = 4;
    f32 min_weight = 0.005f;
    bool twist_joints = true;
    u32 twists_per_bone = 1;
    bool clips = true;
    bool qa = true;
    bool skinned_lods = false;
    std::optional<std::array<f32, 4>> base_color;
    std::optional<animation::HairRecipe> hair;
    std::vector<CharacterRetargetParams> retarget;
};

namespace {

[[nodiscard]] Result<std::string> run_character_condition(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                          const CharacterConditionParams& p) {
    if (!p.name.empty() && !is_safe_file_name(p.name)) {
        return make_error(ErrorCode::InvalidArgument, "character.condition: name must be a plain file name.", p.name);
    }
    const f32 height = p.target_height_m.value_or(0.0f);
    if (!std::isfinite(height) || height < 0.0f || height > 10.0f ||
        !std::isfinite(p.arm_angle_deg) || p.arm_angle_deg < 0.0f || p.arm_angle_deg > 90.0f ||
        p.twists_per_bone < 1 || p.twists_per_bone > 3 || p.max_influences < 1 || p.max_influences > 8 || !std::isfinite(p.min_weight) || p.min_weight < 0.0f ||
        p.min_weight > 0.5f) {
        return make_error(ErrorCode::InvalidArgument,
                          "character.condition: target_height_m 0..10, arm_angle_deg 0..90, max_influences 1..8, "
                          "twists_per_bone 1..3, min_weight 0..0.5.");
    }
    if (p.base_color) {
        for (const f32 c : *p.base_color) {
            if (!std::isfinite(c) || c < 0.0f || c > 1.0f) {
                return make_error(ErrorCode::InvalidArgument, "character.condition: base_color components 0..1.");
            }
        }
    }
    auto source = checked_path(hooks, scene_dir, p.source_path, {".json"}, "source_path");
    if (!source) return std::unexpected(source.error());
    if (p.output_dir.empty()) return make_error(ErrorCode::InvalidArgument, "character.condition: output_dir is required.");
    auto out = tool_paths::confine(hooks, from_utf8(p.output_dir), scene_dir, base_dir(scene_dir));
    if (!out) return std::unexpected(out.error());
    std::error_code ec;
    if (fs::exists(*out, ec) && !fs::is_directory(*out, ec)) {
        return make_error(ErrorCode::InvalidArgument, "character.condition: output_dir names a file.", p.output_dir);
    }
    animation::CharacterConditionOptions o{.source_path = to_utf8(*source),
                                           .output_dir = to_utf8(*out),
                                           .name = p.name,
                                           .target_height_m = p.target_height_m,
                                           .arm_angle_deg = p.arm_angle_deg,
                                           .max_influences = p.max_influences,
                                           .min_weight = p.min_weight,
                                           .twist_joints = p.twist_joints,
                                           .twists_per_bone = p.twists_per_bone,
                                           .clips = p.clips,
                                           .qa = p.qa,
                                           .skinned_lods = p.skinned_lods};
    if (p.base_color) o.base_color = *p.base_color;
    if (p.hair) {
        if (auto r = animation::validate_hair_recipe(*p.hair); !r) return std::unexpected(r.error());
        o.hair = p.hair;
    }
    if (p.retarget.size() > 16) return make_error(ErrorCode::InvalidArgument, "character.condition: at most 16 retarget sources.");
    for (const CharacterRetargetParams& r : p.retarget) {
        auto path = checked_path(hooks, scene_dir, r.source_path, {".glb", ".gltf"}, "retarget.source_path");
        if (!path) return std::unexpected(path.error());
        o.retarget.push_back({.path = to_utf8(*path), .clips = r.clips, .prefix = r.prefix,
                              .options = {.joint_map = r.joint_map, .plant_feet = r.plant_feet}});
    }
    auto rep = animation::condition_character(o);
    if (!rep) return std::unexpected(rep.error());
    return animation::to_json(*rep);
}

} // namespace

void register_character_condition_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                                       std::function<std::filesystem::path()> scene_dir) {
    registry.register_tool(
        McpToolInfo{
            .name = "character.condition",
            .description = "Item 208: conditions a character source (.source.json from tools/character_conditioner: "
                           "license, positions, triangles, joints parents-first, per-vertex influences) into a "
                           "game-ready character in output_dir (<name>.glb, <name>.character.json, provenance, "
                           "condition report): SPDX allow-list gate (self-generated needs author + basis), unit / up "
                           "axis, target height, A-pose arm angle, influence cap + renormalisation, twist joints, "
                           "locomotion clips and the extreme-pose / rig QA; skinned_lods (item 211) compares position-only and "
                           "pose-displacement LODs on the qa poses (skinned_lod in the report). hair (Phase J-1) is a .hair.json recipe object (scalp, style, clump, curl, frizz, look; omitted values keep "
                           "their defaults): grown on the conditioned head, checked and saved as <name>.hair.json. retarget (Phase J-2) adds clips of other humanoid GLB files, fitted "
                           "to this body (leg length ratio, ankle IK; joint_map = [source, target] pairs for other joint names). target_height_m defaults to 1.78, or to the "
                           "source height when it has body_measurements (pack:body), which are then also written as <name>.body_measurements.json. twists_per_bone (Phase J-2b) 2 or 3 spreads the arm and thigh roll over that many joints per bone. A source with uvs / uv_triangles gets TEXCOORD_0 "
                           "(seam vertices repeated), one with pose_correctives a <name>.correctives.bin. Returns the condition report. The source "
                           "is never modified; both paths are confined.",
            .input_schema_json =
                R"({"type":"object","properties":{"source_path":{"type":"string"},"output_dir":{"type":"string"},"name":{"type":"string"},"target_height_m":{"type":"number","minimum":0,"maximum":10},"arm_angle_deg":{"type":"number","minimum":0,"maximum":90,"default":45},"max_influences":{"type":"integer","minimum":1,"maximum":8,"default":4},"min_weight":{"type":"number","minimum":0,"maximum":0.5,"default":0.005},"twist_joints":{"type":"boolean","default":true},"twists_per_bone":{"type":"integer","minimum":1,"maximum":3,"default":1},"clips":{"type":"boolean","default":true},"qa":{"type":"boolean","default":true},"skinned_lods":{"type":"boolean","default":false},"base_color":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":4,"maxItems":4},"hair":{"type":"object"},"retarget":{"type":"array","maxItems":16,"items":{"type":"object","properties":{"source_path":{"type":"string"},"clips":{"type":"array","items":{"type":"string"}},"prefix":{"type":"string","default":"rt_"},"joint_map":{"type":"array","items":{"type":"array","items":{"type":"string"},"minItems":2,"maxItems":2}},"plant_feet":{"type":"boolean","default":true}},"required":["source_path"]}}},"required":["source_path","output_dir"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (auto r = check_request(params_json); !r) return std::unexpected(r.error());
            auto p = parse_params<CharacterConditionParams>(params_json, "character.condition");
            if (!p) return std::unexpected(p.error());
            return run_character_condition(hooks, scene_dir(), *p);
        });
}

} // namespace yr::ai_bridge::rig_tools_detail
