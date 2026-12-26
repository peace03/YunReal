#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace yr::editor {

enum class AovChannel : u32 {
    Lit = 0,
    Albedo,
    Normal,
    Depth,
    MeshletId,
    Overdraw,
    GiIrradiance,
    PhysicsColliders,
};

constexpr u32 kAovChannelCount = 8;

[[nodiscard]] constexpr const char* aov_channel_label(AovChannel channel) noexcept {
    switch (channel) {
    case AovChannel::Lit:
        return "Lit";
    case AovChannel::Albedo:
        return "Albedo";
    case AovChannel::Normal:
        return "Normal";
    case AovChannel::Depth:
        return "Depth";
    case AovChannel::MeshletId:
        return "MeshletId";
    case AovChannel::Overdraw:
        return "Overdraw";
    case AovChannel::GiIrradiance:
        return "GiIrradiance";
    case AovChannel::PhysicsColliders:
        return "PhysicsColliders";
    default:
        return "Lit";
    }
}

[[nodiscard]] constexpr std::string_view aov_channel_key(AovChannel channel) noexcept {
    switch (channel) {
    case AovChannel::Lit:
        return "lit";
    case AovChannel::Albedo:
        return "albedo";
    case AovChannel::Normal:
        return "normal";
    case AovChannel::Depth:
        return "depth";
    case AovChannel::MeshletId:
        return "meshlet_id";
    case AovChannel::Overdraw:
        return "overdraw";
    case AovChannel::GiIrradiance:
        return "gi_irradiance";
    case AovChannel::PhysicsColliders:
        return "physics_colliders";
    default:
        return "lit";
    }
}

enum class GizmoOperation : u32 {
    Translate = 0,
    Rotate,
    Scale,
};

enum class GizmoSpace : u32 {
    World = 0,
    Local,
};

struct EditorConfig {
    bool headless = true;
    bool enable_validation = true;
    bool enable_gpu_timestamps = true;
    bool enable_physics = true;
    bool enable_audio = true;
    bool enable_animation = true;
    bool enable_scripts = true;
    bool enable_meshlets = false;
    bool enable_rt_gi = false;
    bool enable_particles = true;
    bool enable_hot_reload = true;
    u32 width = 1280;
    u32 height = 720;
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    std::filesystem::path initial_scene;
    std::filesystem::path shader_root;
    std::filesystem::path ts_sdk_dir;
    bool check_updates = false;           ///< compare with origin/main in the background after startup
    u32 update_fetch_timeout_ms = 10'000; ///< a slower or missing network counts as offline
    std::filesystem::path engine_root;    ///< empty: found from the executable path
    std::filesystem::path update_report;  ///< result file of update_engine.ps1 to show once
    platform::IWindow* window = nullptr;
};

struct McpConsoleEntry {
    std::string label;
    std::string request_json;
    std::string response_json;
    bool is_error = false;
    bool is_live_sync = false;
};

struct EditorFrameMetrics {
    u64 frame_index = 0;
    u32 width = 0;
    u32 height = 0;
    u32 imgui_vertices = 0;
    u32 imgui_indices = 0;
    u32 imgui_draw_calls = 0;
    u32 validation_errors = 0;
    bool gizmo_drawn = false;
    runtime::RuntimeFrameStats runtime_stats{};
};

} // namespace yr::editor
