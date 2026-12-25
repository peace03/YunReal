#include "headless_renderer.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <optional>
#include <string>
#include <system_error>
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
static_assert(sizeof(FrameConstants) == 112);

struct alignas(16) MaterialConstants {
    yr::Mat4 model{1.0f};
    yr::Mat4 normal_matrix{1.0f};
    yr::Vec4 base_color{0.8f, 0.8f, 0.8f, 1.0f};
    yr::f32 metallic = 0.0f;
    yr::f32 roughness = 0.5f;
    yr::f32 pad0 = 0.0f;
    yr::f32 pad1 = 0.0f;
};
static_assert(sizeof(MaterialConstants) == 160);

struct RenderObject {
    yr::Mat4 model{1.0f};
    yr::asset::MeshAsset mesh;
    MaterialConstants material{};
    yr::rhi::BufferHandle vb{};
    yr::rhi::BufferHandle ib{};
    yr::rhi::BufferHandle ubo{};
};

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

yr::Mat4 compute_normal_matrix(const yr::Mat4& model) {
    const glm::mat3 upper(model);
    const float det = glm::determinant(upper);
    if (!std::isfinite(det) || std::abs(det) <= 1e-6f) {
        return yr::Mat4(1.0f);
    }
    return yr::Mat4(glm::transpose(glm::inverse(upper)));
}

std::string find_repo_file(const std::string& rel_path) {
    const std::filesystem::path rel_fs = path_from_utf8(rel_path);
    std::error_code ec;
    if (std::filesystem::exists(rel_fs, ec) && !ec) {
        return path_to_utf8(rel_fs.lexically_normal());
    }
    auto cur = std::filesystem::current_path(ec);
    if (ec) {
        return rel_path;
    }
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::exists(cur / rel_fs, ec) && !ec) {
            return path_to_utf8((cur / rel_fs).lexically_normal());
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
    std::filesystem::path mat_path = path_from_utf8(mat_rel_path);
    if (mat_path.is_relative()) {
        mat_path = scene_dir / mat_path;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(mat_path, ec) || ec) {
        return;
    }
    std::ifstream ifs(mat_path, std::ios::in | std::ios::binary);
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

std::optional<yr::u32> aov_name_to_mode(const std::string& name) {
    if (name == "lit") {
        return 0;
    }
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
    return std::nullopt;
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

    std::vector<std::string> aovs = req.aovs;
    if (aovs.empty()) {
        aovs = {"lit"};
    }
    std::vector<u32> aov_modes;
    aov_modes.reserve(aovs.size());
    for (const auto& aov_name : aovs) {
        const auto mode = aov_name_to_mode(aov_name);
        if (!mode.has_value()) {
            return make_error(ErrorCode::InvalidArgument,
                              "Unsupported AOV name: " + aov_name);
        }
        aov_modes.push_back(*mode);
    }

    const u32 width = (std::max)(req.width, 64u);
    const u32 height = (std::max)(req.height, 64u);
    const auto cpu_start = std::chrono::steady_clock::now();

    ecs::World world;
    const std::filesystem::path scene_fs_path = path_from_utf8(req.scene_path);
    auto scene_res = ecs::load_scene_file(world, scene_fs_path);
    if (!scene_res) {
        return std::unexpected(scene_res.error());
    }

    const std::filesystem::path scene_dir = scene_fs_path.parent_path();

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
        const Mat4 rot = yr::ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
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
        // A MeshRenderer expands to one object per glTF node placement (instances of the same
        // mesh are copies here; the CLI renderer is a simple offline path).
        struct Placed {
            asset::MeshAsset mesh;
            Mat4 node_world{1.0f};
        };
        std::vector<Placed> placed;
        if (mr.mesh == "procedural://cube") {
            placed.push_back({asset::create_procedural_cube(1.0f), Mat4(1.0f)});
        } else if (mr.mesh == "procedural://uv_sphere" || mr.mesh.empty()) {
            placed.push_back({asset::create_procedural_uv_sphere(0.55f, 32, 48), Mat4(1.0f)});
        } else {
            const std::filesystem::path mesh_path = path_from_utf8(mr.mesh);
            const std::filesystem::path full_mesh_path =
                mesh_path.is_relative() ? (scene_dir / mesh_path) : mesh_path;
            auto gltf = asset::load_gltf_scene(path_to_utf8(full_mesh_path));
            if (gltf && !gltf->meshes.empty()) {
                for (const auto& inst : gltf->instances) {
                    if (inst.mesh_index >= gltf->meshes.size()) continue;
                    Mat4 w(1.0f);
                    std::memcpy(&w, inst.world.data(), sizeof(w));
                    placed.push_back({gltf->meshes[inst.mesh_index], w});
                }
            } else {
                placed.push_back({asset::create_procedural_uv_sphere(0.55f, 32, 48), Mat4(1.0f)});
            }
        }
        for (auto& p : placed) {
            RenderObject obj;
            obj.model = yr::ecs::local_matrix(tr) * p.node_world;
            obj.mesh = std::move(p.mesh);
            obj.material.model = obj.model;
            obj.material.normal_matrix = compute_normal_matrix(obj.model);
            load_material_file(scene_dir, mr.material, obj.material);
            objects.push_back(std::move(obj));
        }
    });

    const std::filesystem::path out_dir_path = path_from_utf8(req.output_dir);
    std::error_code dir_ec;
    std::filesystem::create_directories(out_dir_path, dir_ec);
    if (dir_ec) {
        return make_error(ErrorCode::IoError,
                          "Failed to create output directory: " + req.output_dir,
                          dir_ec.message());
    }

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
    // Reversed-Z like the runtime: ecs::perspective_reversed_z, depth clear 0, GreaterOrEqual.
    std::vector<std::string> depth_defines{"YR_REVERSED_Z"};
    if (ecs::is_orthographic(cam_cfg)) depth_defines.emplace_back("YR_ORTHOGRAPHIC");
    auto vs_res = (*compiler_res)->compile({
        .source_path = shader_path,
        .entry_point = "vs_main",
        .target = asset::ShaderTarget::SpirV,
        .defines = depth_defines,
    });
    if (!vs_res) {
        return std::unexpected(vs_res.error());
    }
    auto fs_res = (*compiler_res)->compile({
        .source_path = shader_path,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
        .defines = depth_defines,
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
        .depth_compare = rhi::CompareOp::GreaterOrEqual,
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
        .depth_compare = rhi::CompareOp::GreaterOrEqual,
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

    cam_tr = ecs::camera_pose(cam_cfg, cam_tr, ecs::isometric_target_position(world, cam_cfg));
    const Vec3 cam_pos(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]);
    const Mat4 cam_rot = yr::ecs::euler_yxz_deg_to_mat4(cam_tr.rotation_euler_deg);
    const Vec3 cam_fwd = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 cam_up = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(cam_pos, cam_pos + cam_fwd, cam_up);
    // NVRHI's Vulkan backend already applies VKViewportWithDXCoords; do not pre-flip Y in proj.
    const Mat4 proj = ecs::camera_projection(cam_cfg, static_cast<f32>(width) / static_cast<f32>(height));

    std::vector<std::string> written_paths;
    std::vector<ai_bridge::PassTimingReport> pass_reports;

    for (size_t aov_idx = 0; aov_idx < aovs.size(); ++aov_idx) {
        const std::string& aov_name = aovs[aov_idx];
        const u32 mode = aov_modes[aov_idx];
        FrameConstants frame_const{
            .view_proj = proj * view,
            .camera_pos = cam_pos,
            .near_plane = ecs::is_orthographic(cam_cfg) ? -cam_cfg.near_plane : cam_cfg.near_plane, // sign: PbrCameraData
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
            .depth_clear_value = 0.0f,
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

        const std::string out_png = path_to_utf8(out_dir_path / (aov_name + ".png"));
        if (auto r = asset::write_png_rgba8(
                out_png, {.width = width, .height = height, .pixels = std::move(*pixels_res)});
            !r) {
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
    report.validation_layer_active = device->validation_layer_active();
    report.passes = std::move(pass_reports);
    for (const auto& p : report.passes) {
        report.total_gpu_ms += p.gpu_time_ms;
    }

    auto report_json = ai_bridge::frame_report_to_json(report);
    if (!report_json) {
        return std::unexpected(report_json.error());
    }
    const std::filesystem::path report_path = out_dir_path / "frame_report.json";
    std::ofstream ofs(report_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!ofs.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open frame_report.json for writing: " +
                              path_to_utf8(report_path));
    }
    ofs << *report_json << '\n';
    if (!ofs) {
        return make_error(ErrorCode::IoError,
                          "Failed while writing frame_report.json: " +
                              path_to_utf8(report_path));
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
