#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace yr::player {

struct ActiveCamera {
    Mat4 view_proj{1.0f};
    Vec3 pos{0.0f, 1.5f, 5.0f};
    f32 near_plane = 0.1f;
    f32 far_plane = 250.0f;
};

[[nodiscard]] Mat4 make_euler_yxz(const std::array<f32, 3>& deg);
[[nodiscard]] Mat4 make_transform_mat(const ecs::Transform& tr);
[[nodiscard]] ActiveCamera extract_active_camera(const ecs::World& world, u32 width, u32 height);

/// Captures a linearized depth PNG for `--aov depth` using the active ECS world.
[[nodiscard]] Result<std::string> capture_depth_aov_png(runtime::EngineRuntime& runtime,
                                                        u32 width,
                                                        u32 height,
                                                        const std::filesystem::path& out_png);

/// Rasterizes Jolt physics debug collider lines projected by the active ECS camera.
[[nodiscard]] Result<std::string> capture_physics_colliders_png(runtime::EngineRuntime& runtime,
                                                                u32 width,
                                                                u32 height,
                                                                const std::filesystem::path& out_png);

/// Writes a Glaze-serialized FrameReport JSON file to disk.
[[nodiscard]] Result<std::string> write_frame_report_json(const ai_bridge::FrameReport& report,
                                                          const std::filesystem::path& report_path);

} // namespace yr::player
