#pragma once

// Item 208: JSON shapes and helpers shared by the narrative.* (runtime_narrative_mcp.cpp) and
// camera.* (runtime_camera_mcp.cpp) MCP handlers.

#include "runtime_narrative_state.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <optional>

namespace yr::runtime {

namespace narrative_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct Hint {
    u32 level = 0;
    std::string target;
    std::string location;
    std::string text;
    f32 idle_s = 0.0f;
    u32 idle_scans = 0;
    u32 failures = 0;
    u32 escalations = 0;
};

struct Status {
    bool active = false;
    std::string graph;
    std::string error;
    u32 nodes = 0;
    u32 facts = 0;
    std::vector<std::string> fired;
    std::vector<std::string> enabled;
    std::map<std::string, i32> meters;
    std::string ending;
    std::string state_hash;
    Hint hint{};
    std::string highlight;
    std::vector<std::string> events;
    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;
    bool accepted = true;           ///< narrative.act: the node fired
};

struct ActParams {
    std::string node;
    bool fail = false;
    bool idle_scan = false;
    bool quiet = false;
    bool reset = false;
};

struct StatusParams {
    bool take_events = true;
};

struct HintParams {
    f32 seconds = 0.0f;
};

struct InkParams {
    std::string graph;
    std::string path;
};

struct InkResult {
    std::string graph;
    u32 vars = 0;
    u32 knots = 0;
    u32 choices = 0;
    u32 bytes = 0;
    std::string path;
    std::string ink;
};

struct Request {
    u32 id = 0;
    std::string kind;
    i32 priority = 0;
};

struct CameraStats {
    u64 frames = 0;
    u64 penetration_frames = 0;
    u64 arm_hits = 0;
    u64 occluded_frames = 0;
    u64 transitions = 0;
    u64 cuts = 0;
    u64 pops = 0;
    f32 max_step_m = 0.0f;
    f32 max_step_deg = 0.0f;
    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;
};

struct Camera {
    std::string entity;
    std::string mode;
    std::string active;
    std::vector<Request> stack;
    std::array<f32, 3> position{};
    f32 yaw_deg = 0.0f;
    f32 pitch_deg = 0.0f;
    f32 fov_deg = 0.0f;
    f32 arm = 0.0f;
    CameraStats stats{};
};

struct CameraStatus {
    bool active = false;
    std::vector<Camera> cameras;
    u32 pushed = 0;
};

struct DirectorParams {
    std::string entity;
    std::string push;
    std::optional<i32> priority;
    std::string shot_entity;
    std::optional<std::array<f32, 3>> position;
    std::optional<std::array<f32, 3>> look_at;
    f32 fov_deg = 50.0f;
    u32 pop = 0;
    std::string pop_kind;
    bool clear = false;
    std::string mode;
    std::optional<std::string> target;
    std::optional<std::string> partner;
    std::optional<std::string> focus;
    std::optional<f32> probe_radius;
    std::optional<f32> blend_s;
    std::optional<bool> enabled;
    bool reset_stats = false;
};

struct LookParams {
    std::string entity;
    f32 yaw_delta_deg = 0.0f;
    f32 pitch_delta_deg = 0.0f;
    bool recenter = false;
};
struct LookResult {
    bool accepted = false;  ///< false = a dialogue / cutscene shot or the timeline owns the camera
    bool free_look = false;
    f32 yaw_deg = 0.0f;     ///< camera after the last frame
    f32 pitch_deg = 0.0f;
};

struct TelemetryParams {
    bool reset = false;
    bool route = true;
    std::string path;
};

} // namespace narrative_json

namespace narrative_mcp {

template <typename T>
Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    const std::string_view text = params.empty() ? std::string_view("{}") : params;
    if (auto ec = glz::read<narrative_json::kLenient>(p, text); ec) {
        return make_error(ErrorCode::ParseError, std::string(tool) + " parameters", glz::format_error(ec, text));
    }
    return p;
}

template <typename T>
Result<std::string> write(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::Unknown, "narrative JSON write failed");
    return out;
}

/// Output files only with the expected extension (never overwrite scripts, assets or binaries);
/// confinement to the host roots is applied by the MCP path guard.
[[nodiscard]] inline bool has_extension(std::string_view path, std::string_view ext) {
    const std::filesystem::path p = detail::path_from_utf8(std::string(path));
    std::string e = p.extension().string();
    std::ranges::transform(e, e.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return e == ext && !p.filename().empty();
}

/// Graph files are read relative to the scene folder only: no absolute paths, no "..".
[[nodiscard]] inline bool scene_relative(std::string_view path) {
    const std::filesystem::path p = detail::path_from_utf8(std::string(path));
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false;
    return std::ranges::none_of(p, [](const std::filesystem::path& part) { return part == ".."; });
}

[[nodiscard]] inline bool finite_or_empty(const std::optional<std::array<f32, 3>>& v) {
    return !v || (std::isfinite((*v)[0]) && std::isfinite((*v)[1]) && std::isfinite((*v)[2]));
}

} // namespace narrative_mcp

} // namespace yr::runtime
