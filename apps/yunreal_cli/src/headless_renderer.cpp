#include "headless_renderer.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::cli {

struct MaterialJsonDoc {
    std::string shader = "pbr_forward";
    std::unordered_map<std::string, yr::f32> scalars;
    std::unordered_map<std::string, std::vector<yr::f32>> vectors;
};

namespace {

struct alignas(16) FrameConstants {
    yr::Mat4 view_proj{1.0f};
    yr::Vec3 camera_pos{0.0f, 0.0f, 5.0f};
    yr::f32 near_plane = 0.1f;
    yr::Vec3 sun_dir{0.4f, 0.8f, 0.4f};
    yr::f32 far_plane = 500.0f;
    yr::Vec3 sun_color{3.0f, 2.88f, 2.7f};
    yr::u32 aov_mode = 0;
};

struct alignas(16) MaterialConstants {
    yr::Mat4 model{1.0f};
    yr::Vec4 base_color{0.8f, 0.8f, 0.8f, 1.0f};
    yr::f32 metallic = 0.0f;
    yr::f32 roughness = 0.5f;
    yr::f32 pad0 = 0.0f;
    yr::f32 pad1 = 0.0f;
};

struct RenderObject {
    yr::Mat4 model{1.0f};
    yr::asset::MeshAsset mesh;
    MaterialConstants material{};
    yr::rhi::BufferHandle vb{};
    yr::rhi::BufferHandle ib{};
    yr::rhi::BufferHandle ubo{};
};

yr::Mat4 make_euler_yxz_matrix(const std::array<yr::f32, 3>& euler_deg) {
    yr::Mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(euler_deg[1]), yr::Vec3(0.0f, 1.0f, 0.0f));
    r = glm::rotate(r, glm::radians(euler_deg[0]), yr::Vec3(1.0f, 0.0f, 0.0f));
    r = glm::rotate(r, glm::radians(euler_deg[2]), yr::Vec3(0.0f, 0.0f, 1.0f));
    return r;
}

yr::Mat4 make_transform_matrix(const yr::ecs::Transform& tr) {
    const yr::Mat4 t = glm::translate(
        yr::Mat4(1.0f), yr::Vec3(tr.position[0], tr.position[1], tr.position[2]));
    const yr::Mat4 r = make_euler_yxz_matrix(tr.rotation_euler_deg);
    const yr::Mat4 s = glm::scale(
        yr::Mat4(1.0f), yr::Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
    return t * r * s;
}

std::string find_repo_file(const std::string& rel_path) {
    if (std::filesystem::exists(rel_path)) {
        return std::filesystem::path(rel_path).lexically_normal().string();
    }
    auto cur = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::exists(cur / rel_path)) {
            return (cur / rel_path).lexically_normal().string();
        }
        if (cur.has_parent_path() && cur.parent_path() != cur) {
            cur = cur.parent_path();
        } else {
            break;
        }
    }
    return rel_path;
}

void load_material_file(const std::filesystem::path& scene_dir,
                        const std::string& mat_rel_path,
                        MaterialConstants& out_mat) {
    if (mat_rel_path.empty()) {
        return;
    }
    std::filesystem::path mat_path(mat_rel_path);
    if (mat_path.is_relative()) {
        mat_path = scene_dir / mat_path;
    }
    std::ifstream ifs(mat_path);
    if (!ifs) {
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    MaterialJsonDoc doc;
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, text)) {
        return;
    }
    if (auto it = doc.scalars.find("metallic"); it != doc.scalars.end()) {
        out_mat.metallic = it->second;
    }
    if (auto it = doc.scalars.find("roughness"); it != doc.scalars.end()) {
        out_mat.roughness = it->second;
    }
    if (auto it = doc.vectors.find("base_color"); it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.base_color = yr::Vec4(
            it->second[0],
            it->second[1],
            it->second[2],
            it->second.size() >= 4 ? it->second[3] : 1.0f);
    }
}

yr::u32 aov_name_to_mode(const std::string& name) {
    if (name == "albedo") {
        return 1;
    }
    if (name == "normal") {
        return 2;
    }
    if (name == "roughness_metallic") {
        return 3;
    }
    if (name == "depth") {
        return 4;
    }
    if (name == "wireframe") {
        return 5;
    }
    return 0;
}

template <typename T>
std::span<const yr::u8> as_bytes(const T& val) {
    return std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(&val), sizeof(T));
}

} // namespace

yr::Result<std::vector<std::string>> render_scene_headless_aovs(
    const yr::ai_bridge::AovCaptureRequest& req,
    yr::ai_bridge::FrameReport* out_report) {
    using namespace yr;

    if (req.scene_path.empty() || req.output_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "scene_path and output_dir are required.");
    }
    const u32 width = (std::max)(req.width, 64u);
    const u32 height = (std::max)(req.height, 64u);
    const auto cpu_start = std::chrono::steady_clock::now();

    ecs::World world;
    auto scene_res = ecs::load_scene_file(world, req.scene_path);
    if (!scene_res) {
        return std::unexpected(scene_res.error());
    }

    const std::filesystem::path scene_dir = std::filesystem::path(req.scene_path).parent_path();

    ecs::Transform cam_tr{.position = {0.0f, 1.2f, 4.5f}};
    ecs::Camera cam_cfg{};
    bool found_camera = false;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Camera& cam) {
        if (!found_camera || cam.primary) {
            cam_tr = tr;
            cam_cfg = cam;
            found_camera = true;
        }
    });

    Vec3 sun_dir = glm::normalize(Vec3(0.45f, 0.8f, 0.45f));
    Vec3 sun_color{3.2f, 3.07f, 2.88f};
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::DirectionalLight& dl) {
        const Mat4 rot = make_euler_yxz_matrix(tr.rotation_euler_deg);
        const Vec3 forward = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        sun_dir = -forward;
        const f32 intensity_scale = std::clamp(dl.intensity_lux / 30000.0f, 0.5f, 6.0f);
        sun_color = Vec3(dl.color[0], dl.color[1], dl.color[2]) * intensity_scale;
    });

    std::vector<RenderObject> objects;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::MeshRenderer& mr) {
        if (!mr.visible) {
            return;
        }
        RenderObject obj;
        obj.model = make_transform_matrix(tr);
        if (mr.mesh == "procedural://cube") {
            obj.mesh = asset::create_procedural_cube(1.0f);
        } else if (mr.mesh == "procedural://uv_sphere" || mr.mesh.empty()) {
            obj.mesh = asset::create_procedural_uv_sphere(0.55f, 32, 48);
        } else {
            auto gltf = asset::load_gltf_scene((scene_dir / mr.mesh).string());
            if (gltf && !gltf->meshes.empty()) {
                obj.mesh = std::move(gltf->meshes.front());
            } else {
                obj.mesh = asset::create_procedural_uv_sphere(0.55f, 32, 48);
            }
        }
        obj.material.model = obj.model;
        load_material_file(scene_dir, mr.material, obj.material);
        objects.push_back(std::move(obj));
    });

    auto rhi_res = rhi::create_rhi_device({
        .backend = rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    if (!rhi_res) {
        return std::unexpected(rhi_res.error());
    }
    auto device = std::move(*rhi_res);

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }
    const std::string shader_path = find_repo_file("shaders/passes/pbr_forward.slang");
    auto vs_res = (*compiler_res)->compile({
        .source_path = shader_path,
        .entry_point = "vs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!vs_res) {
        return std::unexpected(vs_res.error());
    }
    auto fs_res = (*compiler_res)->compile({
        .source_path = shader_path,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!fs_res) {
        return std::unexpected(fs_res.error());
    }

    auto vs_handle = device->create_shader({
        .stage = rhi::ShaderStage::Vertex,
        .spirv = vs_res->bytecode,
        .entry_point = "main",
        .debug_name = "pbr_vs",
    });
    auto fs_handle = device->create_shader({
        .stage = rhi::ShaderStage::Fragment,
        .spirv = fs_res->bytecode,
        .entry_point = "main",
        .debug_name = "pbr_fs",
    });
    if (!vs_handle || !fs_handle) {
        return make_error(ErrorCode::RhiError, "Failed to create RHI shaders for PBR pass.");
    }

    auto color_tex = device->create_texture({
        .width = width,
        .height = height,
        .format = rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "headless_aov_color",
    });
    auto depth_tex = device->create_texture({
        .width = width,
        .height = height,
        .format = rhi::Format::D32_FLOAT,
        .render_target = true,
        .debug_name = "headless_aov_depth",
    });
    auto frame_ubo = device->create_buffer({
        .size_bytes = sizeof(FrameConstants),
        .uniform_buffer = true,
        .debug_name = "frame_constants",
    });
    if (!color_tex || !depth_tex || !frame_ubo) {
        return make_error(ErrorCode::RhiError, "Failed to allocate headless render targets/UBO.");
    }

    const std::vector<rhi::VertexAttribute> vertex_attrs = {
        {.semantic_name = "POSITION",
         .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position))},
        {.semantic_name = "NORMAL",
         .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, normal))},
        {.semantic_name = "TANGENT",
         .format = rhi::Format::RGBA32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, tangent))},
        {.semantic_name = "TEXCOORD",
         .format = rhi::Format::RG32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, uv0))},
    };
    const std::vector<rhi::ResourceBindingDesc> bindings = {
        {.set = 0, .binding = 0, .is_texture = false},
        {.set = 0, .binding = 1, .is_texture = false},
    };

    auto solid_pso = device->create_graphics_pipeline({
        .vertex_shader = *vs_handle,
        .fragment_shader = *fs_handle,
        .vertex_attributes = vertex_attrs,
        .bindings = bindings,
        .vertex_stride_bytes = sizeof(asset::Vertex),
        .color_formats = {rhi::Format::RGBA8_UNORM},
        .depth_format = rhi::Format::D32_FLOAT,
        .wireframe = false,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = "pbr_solid_pso",
    });
    auto wire_pso = device->create_graphics_pipeline({
        .vertex_shader = *vs_handle,
        .fragment_shader = *fs_handle,
        .vertex_attributes = vertex_attrs,
        .bindings = bindings,
        .vertex_stride_bytes = sizeof(asset::Vertex),
        .color_formats = {rhi::Format::RGBA8_UNORM},
        .depth_format = rhi::Format::D32_FLOAT,
        .wireframe = true,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = "pbr_wire_pso",
    });
    if (!solid_pso || !wire_pso) {
        return make_error(ErrorCode::RhiError, "Failed to create solid/wireframe PBR pipelines.");
    }

    for (auto& obj : objects) {
        const auto vb_bytes = std::span<const u8>(
            reinterpret_cast<const u8*>(obj.mesh.vertices.data()),
            obj.mesh.vertices.size() * sizeof(asset::Vertex));
        const auto ib_bytes = std::span<const u8>(
            reinterpret_cast<const u8*>(obj.mesh.indices.data()),
            obj.mesh.indices.size() * sizeof(u32));

        auto vb = device->create_buffer({.size_bytes = vb_bytes.size(), .vertex_buffer = true});
        auto ib = device->create_buffer({.size_bytes = ib_bytes.size(), .index_buffer = true});
        auto ubo = device->create_buffer({.size_bytes = sizeof(MaterialConstants), .uniform_buffer = true});
        if (!vb || !ib || !ubo) {
            return make_error(ErrorCode::RhiError, "Failed to create mesh GPU buffers.");
        }
        obj.vb = *vb;
        obj.ib = *ib;
        obj.ubo = *ubo;
        if (auto r = device->upload_buffer(obj.vb, vb_bytes); !r) return std::unexpected(r.error());
        if (auto r = device->upload_buffer(obj.ib, ib_bytes); !r) return std::unexpected(r.error());
        if (auto r = device->upload_buffer(obj.ubo, as_bytes(obj.material)); !r) return std::unexpected(r.error());
    }

    const Vec3 cam_pos(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]);
    const Mat4 cam_rot = make_euler_yxz_matrix(cam_tr.rotation_euler_deg);
    const Vec3 cam_fwd = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 cam_up = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(cam_pos, cam_pos + cam_fwd, cam_up);
    Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(cam_cfg.fov_deg),
        static_cast<f32>(width) / static_cast<f32>(height),
        cam_cfg.near_plane,
        cam_cfg.far_plane);
    proj[1][1] *= -1.0f;

    std::vector<std::string> aovs = req.aovs;
    if (aovs.empty()) {
        aovs = {"lit"};
    }

    std::filesystem::create_directories(req.output_dir);
    std::vector<std::string> written_paths;
    std::vector<ai_bridge::PassTimingReport> pass_reports;

    for (const auto& aov_name : aovs) {
        const u32 mode = aov_name_to_mode(aov_name);
        FrameConstants frame_const{
            .view_proj = proj * view,
            .camera_pos = cam_pos,
            .near_plane = cam_cfg.near_plane,
            .sun_dir = sun_dir,
            .far_plane = cam_cfg.far_plane,
            .sun_color = sun_color,
            .aov_mode = mode,
        };
        if (auto r = device->upload_buffer(*frame_ubo, as_bytes(frame_const)); !r) {
            return std::unexpected(r.error());
        }

        auto cmd_res = device->create_command_list();
        if (!cmd_res) {
            return std::unexpected(cmd_res.error());
        }
        auto& cmd = **cmd_res;
        cmd.begin();
        const std::array<f32, 4> clear_rgba =
            (mode == 0 || mode == 5) ? std::array<f32, 4>{0.04f, 0.05f, 0.07f, 1.0f}
                                     : std::array<f32, 4>{0.0f, 0.0f, 0.0f, 1.0f};
        cmd.begin_render_pass({
            .color_targets = {*color_tex},
            .clear_colors = {{.rgba = clear_rgba, .should_clear = true}},
            .depth_target = *depth_tex,
            .clear_depth = true,
            .depth_clear_value = 1.0f,
            .width = width,
            .height = height,
            .debug_name = "aov_" + aov_name,
        });
        cmd.set_pipeline(mode == 5 ? *wire_pso : *solid_pso);
        cmd.set_uniform_buffer(0, 0, *frame_ubo);

        for (const auto& obj : objects) {
            cmd.set_vertex_buffer(0, obj.vb);
            cmd.set_index_buffer(obj.ib, 0, true);
            cmd.set_uniform_buffer(0, 1, obj.ubo);
            cmd.draw_indexed({.index_count = static_cast<u32>(obj.mesh.indices.size())});
        }
        cmd.end_render_pass();
        cmd.end();

        if (auto r = device->submit(cmd); !r) {
            return std::unexpected(r.error());
        }

        auto pixels_res = device->readback_texture(*color_tex);
        if (!pixels_res) {
            return std::unexpected(pixels_res.error());
        }

        const auto out_png = (std::filesystem::path(req.output_dir) / (aov_name + ".png")).string();
        if (auto r = asset::write_png_rgba8(out_png, {.width = width, .height = height, .pixels = std::move(*pixels_res)}); !r) {
            return std::unexpected(r.error());
        }
        written_paths.push_back(out_png);

        for (const auto& t : device->last_pass_timings()) {
            pass_reports.push_back({
                .pass_name = t.pass_name,
                .gpu_time_ms = t.gpu_time_ms,
                .draw_calls = t.draw_calls,
                .triangles = t.triangles,
            });
        }
    }

    const auto cpu_end = std::chrono::steady_clock::now();
    const f64 cpu_ms = std::chrono::duration<f64, std::milli>(cpu_end - cpu_start).count();

    ai_bridge::FrameReport report;
    report.frame_index = 1;
    report.width = width;
    report.height = height;
    report.total_cpu_ms = cpu_ms;
    report.vram_used_mb = static_cast<f64>(device->capabilities().dedicated_vram_bytes) / (1024.0 * 1024.0);
    report.validation_errors = device->validation_error_count();
    report.passes = std::move(pass_reports);
    for (const auto& p : report.passes) {
        report.total_gpu_ms += p.gpu_time_ms;
    }

    if (auto report_json = ai_bridge::frame_report_to_json(report); report_json) {
        std::ofstream ofs(std::filesystem::path(req.output_dir) / "frame_report.json");
        ofs << *report_json << '\n';
    }
    if (out_report) {
        *out_report = std::move(report);
    }

    for (const auto& obj : objects) {
        device->destroy_buffer(obj.ubo);
        device->destroy_buffer(obj.ib);
        device->destroy_buffer(obj.vb);
    }
    device->destroy_pipeline(*wire_pso);
    device->destroy_pipeline(*solid_pso);
    device->destroy_buffer(*frame_ubo);
    device->destroy_texture(*depth_tex);
    device->destroy_texture(*color_tex);
    device->destroy_shader(*fs_handle);
    device->destroy_shader(*vs_handle);
    device->wait_idle();

    return written_paths;
}

} // namespace yr::cli
