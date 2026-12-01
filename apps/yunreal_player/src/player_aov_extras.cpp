#include "player_aov_extras.hpp"

#include "player_options.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/physics/physics_world.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>

namespace yr::player {

namespace {

void draw_line_rgba8(asset::ImageRgba8& img,
                     i32 x0,
                     i32 y0,
                     i32 x1,
                     i32 y1,
                     const std::array<u8, 4>& rgba) {
    const i32 w = static_cast<i32>(img.width);
    const i32 h = static_cast<i32>(img.height);
    i32 dx = std::abs(x1 - x0);
    i32 sx = x0 < x1 ? 1 : -1;
    i32 dy = -std::abs(y1 - y0);
    i32 sy = y0 < y1 ? 1 : -1;
    i32 err = dx + dy;

    while (true) {
        if (x0 >= 0 && x0 < w && y0 >= 0 && y0 < h) {
            const usize idx = (static_cast<usize>(y0) * img.width + static_cast<usize>(x0)) * 4u;
            img.pixels[idx + 0] = rgba[0];
            img.pixels[idx + 1] = rgba[1];
            img.pixels[idx + 2] = rgba[2];
            img.pixels[idx + 3] = rgba[3];
        }
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const i32 e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

} // namespace

Mat4 make_euler_yxz(const std::array<f32, 3>& deg) {
    Mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(deg[1]), Vec3(0.0f, 1.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[0]), Vec3(1.0f, 0.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[2]), Vec3(0.0f, 0.0f, 1.0f));
    return r;
}

Mat4 make_transform_mat(const ecs::Transform& tr) {
    const Mat4 t = glm::translate(Mat4(1.0f), Vec3(tr.position[0], tr.position[1], tr.position[2]));
    const Mat4 r = make_euler_yxz(tr.rotation_euler_deg);
    const Mat4 s = glm::scale(Mat4(1.0f), Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
    return t * r * s;
}

ActiveCamera extract_active_camera(const ecs::World& world, u32 width, u32 height) {
    ecs::Transform cam_tr{.position = {0.0f, 1.5f, 5.0f}};
    ecs::Camera cam_cfg{};
    bool found = false;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Camera& cam) {
        if (!found || cam.primary) {
            cam_tr = tr;
            cam_cfg = cam;
            found = true;
        }
    });

    const Vec3 pos(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]);
    const Mat4 rot = make_euler_yxz(cam_tr.rotation_euler_deg);
    const Vec3 fwd = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 up = glm::normalize(Vec3(rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(pos, pos + fwd, up);
    const Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(cam_cfg.fov_deg),
        static_cast<f32>(width) / static_cast<f32>(height),
        cam_cfg.near_plane,
        cam_cfg.far_plane);
    return ActiveCamera{
        .view_proj = proj * view,
        .pos = pos,
        .near_plane = cam_cfg.near_plane,
        .far_plane = cam_cfg.far_plane,
    };
}

Result<std::string> capture_physics_colliders_png(runtime::EngineRuntime& runtime,
                                                  u32 width,
                                                  u32 height,
                                                  const std::filesystem::path& out_png) {
    asset::ImageRgba8 img{};
    img.width = width;
    img.height = height;
    img.pixels.resize(static_cast<usize>(width) * height * 4u, 0u);
    for (usize i = 0; i < static_cast<usize>(width) * height; ++i) {
        img.pixels[i * 4u + 0] = 12u;
        img.pixels[i * 4u + 1] = 16u;
        img.pixels[i * 4u + 2] = 22u;
        img.pixels[i * 4u + 3] = 255u;
    }

#ifdef YR_RUNTIME_HAS_PHASE3
    if (const auto* phys = runtime.physics_world()) {
        const ActiveCamera cam = extract_active_camera(runtime.world(), width, height);
        const f32 max_coord = static_cast<f32>((std::max)(width, height) * 4u);
        for (const auto& line : phys->collect_debug_lines()) {
            const Vec4 c0 = cam.view_proj * Vec4(line.from, 1.0f);
            const Vec4 c1 = cam.view_proj * Vec4(line.to, 1.0f);
            if (c0.w <= cam.near_plane || c1.w <= cam.near_plane) {
                continue;
            }
            const f32 x0 = (c0.x / c0.w * 0.5f + 0.5f) * static_cast<f32>(width - 1);
            const f32 y0 = (0.5f - c0.y / c0.w * 0.5f) * static_cast<f32>(height - 1);
            const f32 x1 = (c1.x / c1.w * 0.5f + 0.5f) * static_cast<f32>(width - 1);
            const f32 y1 = (0.5f - c1.y / c1.w * 0.5f) * static_cast<f32>(height - 1);
            if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
                std::abs(x0) > max_coord || std::abs(y0) > max_coord ||
                std::abs(x1) > max_coord || std::abs(y1) > max_coord) {
                continue;
            }
            const std::array<u8, 4> col{
                static_cast<u8>((line.color_rgba >> 24u) & 0xFFu),
                static_cast<u8>((line.color_rgba >> 16u) & 0xFFu),
                static_cast<u8>((line.color_rgba >> 8u) & 0xFFu),
                255u,
            };
            draw_line_rgba8(img,
                            static_cast<i32>(std::lround(x0)),
                            static_cast<i32>(std::lround(y0)),
                            static_cast<i32>(std::lround(x1)),
                            static_cast<i32>(std::lround(y1)),
                            col);
        }
    }
#else
    (void)runtime;
#endif

    const std::string out_utf8 = path_to_utf8(out_png);
    if (auto r = asset::write_png_rgba8(out_utf8, img); !r) {
        return std::unexpected(r.error());
    }
    return out_utf8;
}

Result<std::string> write_frame_report_json(const ai_bridge::FrameReport& report,
                                            const std::filesystem::path& report_path) {
    auto json_res = ai_bridge::frame_report_to_json(report);
    if (!json_res) {
        return std::unexpected(json_res.error());
    }
    std::ofstream ofs(report_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!ofs.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open frame_report.json for writing: " +
                              path_to_utf8(report_path));
    }
    ofs << *json_res << '\n';
    if (!ofs.good()) {
        return make_error(ErrorCode::IoError,
                          "Failed while writing frame_report.json: " +
                              path_to_utf8(report_path));
    }
    return path_to_utf8(report_path);
}

} // namespace yr::player
