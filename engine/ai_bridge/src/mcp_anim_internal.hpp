#pragma once

// anim.import / anim.edit / anim.qa (mcp_anim_tools.cpp) and the .yrclip.json clip file
// (mcp_anim_io.cpp): one skeleton (bind pose) + one clip, keys as [time, x, y, z(, w)] rows.

#include "mcp_mesh_internal.hpp"

#include "yunreal/animation/clip_edit.hpp"
#include "yunreal/animation/motion_qa.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace yr::ai_bridge::anim_tools_detail {

using namespace mesh_tools_detail;

inline constexpr std::string_view kClipSuffix = ".yrclip.json";
inline constexpr std::string_view kClipFormat = "yunreal.anim_clip.v1";
inline constexpr std::uintmax_t kMaxClipBytes = 64u * 1024u * 1024u;
inline constexpr usize kMaxEditOps = 64;

struct ClipJointDto {
    std::string name;
    i32 parent = -1;
    std::array<f32, 3> t{0.0f, 0.0f, 0.0f};
    std::array<f32, 4> r{0.0f, 0.0f, 0.0f, 1.0f}; ///< x, y, z, w (glTF order)
    std::array<f32, 3> s{1.0f, 1.0f, 1.0f};
};

struct ClipTrackDto {
    std::string joint;
    std::vector<std::array<f32, 4>> t; ///< [time, x, y, z]
    std::vector<std::array<f32, 5>> r; ///< [time, x, y, z, w]
    std::vector<std::array<f32, 4>> s;
};

struct ClipFileDto {
    std::string format{kClipFormat};
    std::string name;
    f32 duration_sec = 0.0f;
    std::string source;
    std::vector<ClipJointDto> skeleton;
    std::vector<ClipTrackDto> tracks; ///< joints without keys are omitted (bind pose)
};

struct LoadedClip {
    std::vector<animation::JointDesc> skeleton;
    animation::ClipDesc clip;
    std::string source;
};

/// Where a clip comes from: a .yrclip.json, or a .gltf / .glb with an animation name (default:
/// the first animation).
struct ClipSource {
    std::optional<std::string> clip_path;
    std::optional<std::string> source_path;
    std::optional<std::string> clip;
};

[[nodiscard]] Result<LoadedClip> load_clip(const McpEngineHooks& hooks, const fs::path& scene_dir, const ClipSource& src);

/// Builds the skeleton and clip with ozz (rejects what the runtime would reject).
[[nodiscard]] Result<void> validate_clip(const LoadedClip& c);

[[nodiscard]] Result<std::string> encode_clip_file(const LoadedClip& c);

/// Confined atomic write of a .yrclip.json; refuses to replace a file unless `overwrite`.
/// Returns the stored (scene-relative) form of `path`.
[[nodiscard]] Result<std::string> write_clip_file(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                  const std::string& path, const LoadedClip& c, bool overwrite);

/// Only the fields of `op` that apply, rounded: the anim.edit `ops` / anim.qa `edits` element.
[[nodiscard]] std::string edit_op_json(const animation::ClipEditOp& op);

} // namespace yr::ai_bridge::anim_tools_detail
