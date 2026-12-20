#pragma once

// rig.qa / rig.weight_edit (mcp_rig_tools.cpp) and rig.auto (mcp_rig_auto_tool.cpp): shared
// request types and the self-contained skinned glTF source loader.

#include "mcp_mesh_internal.hpp"

#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/animation/rig_qa.hpp"
#include "yunreal/animation/skin_weight_edit.hpp"

#include <string>
#include <vector>

namespace yr::ai_bridge::rig_tools_detail {

using namespace mesh_tools_detail;

inline constexpr std::uintmax_t kMaxRigSourceBytes = 64u * 1024u * 1024u;

/// A skinned glTF read for rig QA / edits: the skin and all its meshes merged into one.
struct LoadedRig {
    animation::GltfRig rig;
    animation::SkinnedMeshData mesh;
    fs::path path;
};

/// Confined .gltf / .glb (<= 64 MiB, no external URIs) with a skin and at least one skinned mesh.
[[nodiscard]] Result<LoadedRig> load_rig_source(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                const std::string& source_path, u32 skin_index);

/// Confined .gltf / .glb (<= 64 MiB, no external URIs) path check only.
[[nodiscard]] Result<fs::path> checked_gltf_source(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                   const std::string& source_path);

/// The fields of `op` that apply, rounded: the rig.weight_edit `ops` / rig.qa `weight_edits` element.
[[nodiscard]] std::string weight_edit_json(const animation::SkinWeightEditOp& op);

/// Gate failure of one rig QA issue.
[[nodiscard]] qa_gate::GateFailure rig_gate_failure(const animation::RigQaIssue& issue);

/// JSON schema of one weight edit (rig.qa weight_edits, rig.weight_edit ops).
inline constexpr const char* kWeightEditSchema =
    R"({"type":"object","properties":{"op":{"type":"string","enum":["smooth","isolate","falloff"]},"bone":{"type":"string"},"vertices":{"type":"array","items":{"type":"integer"}},"center":{"type":"array","items":{"type":"number"}},"radius":{"type":"number"},"passes":{"type":"integer","default":3},"near_radius":{"type":"number","default":0},"width":{"type":"number","default":0}},"required":["op"]})";

/// rig.auto (mcp_rig_auto_tool.cpp).
void register_rig_auto_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                            std::function<std::filesystem::path()> scene_dir);

/// character.condition (mcp_character_condition_tool.cpp, item 208).
void register_character_condition_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                                       std::function<std::filesystem::path()> scene_dir);

} // namespace yr::ai_bridge::rig_tools_detail
