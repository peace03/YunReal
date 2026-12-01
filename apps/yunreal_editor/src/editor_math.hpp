#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#include <imgui.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <string>
#include <string_view>
#include <system_error>

namespace yr::editor::detail {

[[nodiscard]] inline std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] inline bool is_valid_ts_sdk_dir(const std::filesystem::path& dir) {
    if (dir.empty()) {
        return false;
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild.cmd", ec) &&
        !ec) {
        return true;
    }
    if (std::filesystem::is_regular_file(
            dir / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe", ec) &&
        !ec) {
        return true;
    }
    return std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild", ec) && !ec;
}

[[nodiscard]] inline std::filesystem::path detect_ts_sdk_dir(
    const std::filesystem::path& configured) {
    if (is_valid_ts_sdk_dir(configured)) {
        return configured;
    }

    auto search_up = [](std::filesystem::path cur) -> std::filesystem::path {
        std::error_code ec;
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / "sdk" / "ts";
            if (is_valid_ts_sdk_dir(candidate)) {
                return candidate.lexically_normal();
            }

            // Read-only git worktree fallback: inspect `.git` file to locate main repo's sdk/ts.
            const auto dot_git = cur / ".git";
            if (std::filesystem::is_regular_file(dot_git, ec) && !ec) {
                std::ifstream ifs(dot_git);
                std::string line;
                if (std::getline(ifs, line)) {
                    constexpr std::string_view kPrefix = "gitdir:";
                    if (line.starts_with(kPrefix)) {
                        std::string raw = line.substr(kPrefix.size());
                        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
                            raw.erase(raw.begin());
                        }
                        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' ||
                                                raw.back() == ' ')) {
                            raw.pop_back();
                        }
                        std::filesystem::path gd = path_from_utf8(raw);
                        if (gd.is_relative()) {
                            gd = (cur / gd).lexically_normal();
                        }
                        // `<main>/.git/worktrees/<name>` -> climb 3 levels to `<main>`
                        if (gd.parent_path().filename() == "worktrees" &&
                            gd.parent_path().parent_path().filename() == ".git") {
                            const auto main_sdk =
                                gd.parent_path().parent_path().parent_path() / "sdk" / "ts";
                            if (is_valid_ts_sdk_dir(main_sdk)) {
                                return main_sdk.lexically_normal();
                            }
                        }
                    }
                }
            }

            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        return {};
    };

    std::error_code ec;
    if (auto hit = search_up(std::filesystem::current_path(ec)); !hit.empty()) {
        return hit;
    }
    return search_up(std::filesystem::path(__FILE__).parent_path());
}

[[nodiscard]] inline std::filesystem::path find_repo_file(const std::filesystem::path& rel_path) {
    std::error_code ec;
    if (std::filesystem::exists(rel_path, ec) && !ec) {
        return rel_path.lexically_normal();
    }
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / rel_path;
            if (std::filesystem::exists(candidate, ec) && !ec) {
                return candidate.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        return {};
    };
    if (auto hit = search_up(std::filesystem::current_path(ec)); !hit.empty()) {
        return hit;
    }
    return search_up(std::filesystem::path(__FILE__).parent_path());
}

[[nodiscard]] inline bool is_user_scene_entity(flecs::entity entity) {
    if (!entity.is_alive() || !entity.is_valid()) {
        return false;
    }
    if (entity.id() == flecs::Wildcard || entity.id() == flecs::Any || entity.id() == flecs::This) {
        return false;
    }
    if (entity.has<EcsComponent>() || entity.has(EcsModule) || entity.has(EcsPrefab) ||
        entity.has<EcsMember>() || entity.has(flecs::Observer) ||
        entity.has(flecs::System) || entity.has(flecs::Pipeline)) {
        return false;
    }
    const char* name_cstr = entity.name().c_str();
    if (!name_cstr || name_cstr[0] == '\0') {
        return false;
    }
    const std::string_view name_sv{name_cstr};
    if (name_sv == "yr" || name_sv == "flecs" || name_sv == "core" || name_sv == "*" ||
        name_sv == "_" || name_sv.starts_with("flecs.") || name_sv.starts_with("yr.") ||
        name_sv.starts_with("$")) {
        return false;
    }
    for (flecs::entity p = entity.parent(); p.is_valid(); p = p.parent()) {
        if (p.has(EcsModule)) {
            return false;
        }
        if (const char* pn = p.name().c_str(); pn && pn[0] != '\0') {
            const std::string_view psv{pn};
            if (psv == "flecs" || psv == "yr" || psv == "core") {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] inline Mat4 make_euler_yxz(const std::array<f32, 3>& deg) {
    Mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(deg[1]), Vec3(0.0f, 1.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[0]), Vec3(1.0f, 0.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[2]), Vec3(0.0f, 0.0f, 1.0f));
    return r;
}

[[nodiscard]] inline Mat4 make_transform_mat(const ecs::Transform& tr) {
    const Mat4 t = glm::translate(Mat4(1.0f), Vec3(tr.position[0], tr.position[1], tr.position[2]));
    const Mat4 r = make_euler_yxz(tr.rotation_euler_deg);
    const Mat4 s = glm::scale(Mat4(1.0f), Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
    return t * r * s;
}

/// Inverse of make_transform_mat: extracts YXZ Euler angles (R = Ry * Rx * Rz) so the gizmo
/// round-trips through the same convention the renderer uses. ImGuizmo's own decompose is XYZ.
[[nodiscard]] inline ecs::Transform decompose_transform_mat(const Mat4& mat) {
    const Vec3 c0(mat[0]);
    const Vec3 c1(mat[1]);
    const Vec3 c2(mat[2]);
    const f32 sx = glm::length(c0);
    const f32 sy = glm::length(c1);
    const f32 sz = glm::length(c2);
    ecs::Transform out{};
    out.position = {mat[3][0], mat[3][1], mat[3][2]};
    out.scale = {sx > 1e-4f ? sx : 1.0f, sy > 1e-4f ? sy : 1.0f, sz > 1e-4f ? sz : 1.0f};

    // r(row, col) of the pure rotation; glm is column-major (mat[col][row]).
    const Vec3 r0 = c0 / out.scale[0];
    const Vec3 r1 = c1 / out.scale[1];
    const Vec3 r2 = c2 / out.scale[2];
    const f32 m12 = r2[1];
    const f32 x = std::asin(std::clamp(-m12, -1.0f, 1.0f));
    f32 y = 0.0f;
    f32 z = 0.0f;
    if (std::abs(m12) < 0.9999f) {
        y = std::atan2(r2[0], r2[2]);
        z = std::atan2(r0[1], r1[1]);
    } else {
        y = std::atan2(-r0[2], r0[0]); // gimbal lock: fold roll into yaw
    }
    out.rotation_euler_deg = {glm::degrees(x), glm::degrees(y), glm::degrees(z)};
    return out;
}

[[nodiscard]] inline Mat4 compute_entity_world_matrix(flecs::entity entity) {
    Mat4 world_mat(1.0f);
    if (entity.is_valid() && entity.has<ecs::Transform>()) {
        world_mat = make_transform_mat(entity.get<ecs::Transform>());
    }
    flecs::entity parent = entity.is_valid() ? entity.target(flecs::ChildOf) : flecs::entity{};
    while (parent.is_valid() && is_user_scene_entity(parent)) {
        if (parent.has<ecs::Transform>()) {
            world_mat = make_transform_mat(parent.get<ecs::Transform>()) * world_mat;
        }
        parent = parent.target(flecs::ChildOf);
    }
    return world_mat;
}

struct CameraMatrices {
    Mat4 view{1.0f};
    Mat4 proj{1.0f};
};

[[nodiscard]] inline CameraMatrices compute_primary_camera_matrices(const ecs::World& world,
                                                                    f32 aspect_ratio) {
    ecs::Transform cam_tr{.position = {0.0f, 1.5f, 5.0f}};
    ecs::Camera cam_cfg{};
    bool found_camera = false;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Camera& cam) {
        if (!found_camera || cam.primary) {
            cam_tr = tr;
            cam_cfg = cam;
            found_camera = true;
        }
    });

    const f32 safe_aspect = (std::isfinite(aspect_ratio) && aspect_ratio > 0.01f)
                                ? aspect_ratio
                                : (16.0f / 9.0f);
    const Vec3 cam_pos(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]);
    const Mat4 cam_rot = make_euler_yxz(cam_tr.rotation_euler_deg);
    const Vec3 cam_fwd = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 cam_up = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));

    CameraMatrices out{};
    out.view = glm::lookAtRH(cam_pos, cam_pos + cam_fwd, cam_up);
    out.proj = glm::perspectiveRH_ZO(
        glm::radians(cam_cfg.fov_deg), safe_aspect, cam_cfg.near_plane, cam_cfg.far_plane);
    return out;
}

[[nodiscard]] inline Result<std::string> build_component_patch_json(
    const ecs::World& world,
    std::string_view entity_id,
    std::string_view component_key,
    std::string_view component_value_json) {
    auto saved = ecs::save_scene_json(world);
    if (!saved) {
        return std::unexpected(saved.error());
    }

    ecs::SceneDocument doc{};
    if (auto ec = glz::read_json(doc, *saved); ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse active scene snapshot for RFC 6902 patch.");
    }

    for (usize i = 0; i < doc.entities.size(); ++i) {
        const auto& ent = doc.entities[i];
        if (ent.id != entity_id) {
            continue;
        }
        const bool is_prefab_instance = ent.prefab.has_value();
        const std::string container = is_prefab_instance ? "overrides" : "components";
        const bool container_exists =
            is_prefab_instance ? ent.overrides.has_value() : ent.components.has_value();

        std::string patch = "[";
        if (!container_exists) {
            patch += R"({"op":"add","path":"/entities/)" + std::to_string(i) + "/" + container +
                     R"(","value":{}},)";
        }
        patch += R"({"op":"add","path":"/entities/)" + std::to_string(i) + "/" + container + "/" +
                 std::string(component_key) + R"(","value":)" +
                 std::string(component_value_json) + "}]";
        return patch;
    }

    return make_error(ErrorCode::NotFound,
                      "Entity not found in active scene for patch: " + std::string(entity_id));
}

} // namespace yr::editor::detail
