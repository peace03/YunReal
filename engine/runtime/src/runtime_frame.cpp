#include "runtime_internal.hpp"

#include "yunreal/ecs/components.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

namespace frame_detail {

struct MaterialDoc {
    std::string shader = "pbr_deferred";
    std::unordered_map<std::string, f32> scalars;
    std::unordered_map<std::string, std::vector<f32>> vectors;
};

} // namespace frame_detail

namespace {

[[nodiscard]] std::array<f32, 16> mat4_to_array(const Mat4& m) noexcept {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

[[nodiscard]] Mat4 make_euler_yxz(const std::array<f32, 3>& deg) {
    Mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(deg[1]), Vec3(0.0f, 1.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[0]), Vec3(1.0f, 0.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[2]), Vec3(0.0f, 0.0f, 1.0f));
    return r;
}

[[nodiscard]] Mat4 make_transform_mat(const ecs::Transform& tr) {
    const Mat4 t = glm::translate(Mat4(1.0f), Vec3(tr.position[0], tr.position[1], tr.position[2]));
    const Mat4 r = make_euler_yxz(tr.rotation_euler_deg);
    const Mat4 s = glm::scale(Mat4(1.0f), Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
    return t * r * s;
}

/// Local Transform composed with every ChildOf ancestor's Transform.
[[nodiscard]] Mat4 make_world_transform_mat(flecs::entity e, const ecs::Transform& tr) {
    Mat4 m = make_transform_mat(tr);
    for (flecs::entity p = e.target(flecs::ChildOf); p.is_valid(); p = p.target(flecs::ChildOf)) {
        if (p.has<ecs::Transform>()) {
            m = make_transform_mat(p.get<ecs::Transform>()) * m;
        }
    }
    return m;
}

void apply_material_file(const std::filesystem::path& scene_dir,
                         const std::string& mat_rel_path,
                         render::PbrMaterialData& out_mat) {
    const std::filesystem::path mat_path = detail::resolve_scene_asset_path(scene_dir, mat_rel_path);
    if (mat_path.empty()) {
        return;
    }
    std::ifstream ifs(mat_path, std::ios::in | std::ios::binary);
    if (!ifs) {
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    frame_detail::MaterialDoc doc{};
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, text)) {
        return;
    }
    if (auto it = doc.scalars.find("metallic"); it != doc.scalars.end()) {
        out_mat.metallic_factor = it->second;
    }
    if (auto it = doc.scalars.find("roughness"); it != doc.scalars.end()) {
        out_mat.roughness_factor = it->second;
    }
    if (auto it = doc.vectors.find("base_color");
        it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.base_color_factor = {
            it->second[0],
            it->second[1],
            it->second[2],
            it->second.size() >= 4 ? it->second[3] : 1.0f,
        };
    }
    if (auto it = doc.vectors.find("emissive");
        it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.emissive_factor = {it->second[0], it->second[1], it->second[2]};
    }
}

/// Submits one graph and appends its pass timings: the device only keeps the latest submit's
/// timings, so a frame made of several graphs must accumulate them per submit.
[[nodiscard]] Result<void> execute_graph_once(rhi::IRhiDevice& device,
                                              render::RenderGraph& graph,
                                              std::vector<rhi::GpuPassTiming>& frame_timings) {
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = *cmd_res.value();
    cmd.begin();
    if (auto r = graph.execute(device, cmd); !r) {
        return std::unexpected(r.error());
    }
    cmd.end();
    if (auto r = device.submit(cmd); !r) {
        return std::unexpected(r.error());
    }
    device.wait_idle();
    auto timings = device.last_pass_timings();
    frame_timings.insert(frame_timings.end(), timings.begin(), timings.end());
    return {};
}

} // namespace

Result<RuntimeFrameStats> EngineRuntime::Impl::render_frame_internal(
    const std::vector<std::string>& extra_aov_outputs) {
    if (!device || !pbr_initialized || !postfx_initialized) {
        return make_error(ErrorCode::RhiError, "GPU rendering pipelines are not initialized.");
    }

    const auto cpu_start = std::chrono::steady_clock::now();
    const u32 width = config.width;
    const u32 height = config.height;

    // 1. Collect camera, lights, atmosphere, and post-process volume from ECS.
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

    const Vec3 cam_pos(cam_tr.position[0], cam_tr.position[1], cam_tr.position[2]);
    const Mat4 cam_rot = make_euler_yxz(cam_tr.rotation_euler_deg);
    const Vec3 cam_fwd = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 cam_up = glm::normalize(Vec3(cam_rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(cam_pos, cam_pos + cam_fwd, cam_up);
    const Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(cam_cfg.fov_deg),
        static_cast<f32>(width) / static_cast<f32>(height),
        cam_cfg.near_plane,
        cam_cfg.far_plane);
    const Mat4 vp = proj * view;

    const render::PbrCameraData camera{
        .view_proj = mat4_to_array(vp),
        .inv_view_proj = mat4_to_array(glm::inverse(vp)),
        .view = mat4_to_array(view),
        .proj = mat4_to_array(proj),
        .prev_view_proj = has_prev_view_proj ? prev_view_proj : mat4_to_array(vp),
        .position = {cam_pos.x, cam_pos.y, cam_pos.z},
        .near_plane = cam_cfg.near_plane,
        .far_plane = cam_cfg.far_plane,
        .width = width,
        .height = height,
        .jitter = {0.0f, 0.0f},
    };
    prev_view_proj = camera.view_proj;
    has_prev_view_proj = true;

    render::PbrLightData lights{};
    Vec3 sun_to_sky = glm::normalize(Vec3(0.4f, 0.8f, 0.3f));
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::DirectionalLight& dl) {
        lights.sun = dl;
        const Mat4 rot = make_euler_yxz(tr.rotation_euler_deg);
        const Vec3 fwd = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        lights.sun_direction = {fwd.x, fwd.y, fwd.z};
        sun_to_sky = -fwd;
    });
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::PointLight& pl) {
        lights.point_lights.push_back(pl);
        lights.point_light_positions.push_back(tr.position);
    });

    render::PostFxSettings postfx_settings{};
    postfx_settings.sun_direction = {sun_to_sky.x, sun_to_sky.y, sun_to_sky.z};
    postfx_settings.time_seconds = sim_time_seconds;
    postfx_settings.frame_index = static_cast<u32>(frame_index);
    world.raw().each([&](flecs::entity, const ecs::SkyAtmosphere& sky) { postfx_settings.sky = sky; });
    world.raw().each([&](flecs::entity, const ecs::PostProcessVolume& vol) { postfx_settings.volume = vol; });

    // 2. Collect draw items (PBR + optional RT-GI / Meshlets).
    std::vector<render::PbrDrawItem> draws;
#ifdef YR_RUNTIME_HAS_PHASE3
    std::vector<render::RtDrawItem> rt_draws;
    std::vector<render::MeshletSourceMesh> meshlet_sources;
    u32 mesh_id_counter = 1;
#endif
    std::optional<Error> mesh_err;
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::MeshRenderer& mr) {
        if (mesh_err.has_value() || !mr.visible) {
            return;
        }
        auto mesh_res = get_or_upload_mesh(mr.mesh);
        if (!mesh_res) {
            mesh_err = mesh_res.error();
            return;
        }
        const CachedGpuMesh* cached = *mesh_res;
        const auto model_arr = mat4_to_array(make_world_transform_mat(e, tr));
        const u64 eid = static_cast<u64>(e.id());
        const auto prev_it = prev_model_matrices.find(eid);
        const auto prev_arr = (prev_it != prev_model_matrices.end()) ? prev_it->second : model_arr;
        prev_model_matrices[eid] = model_arr;

        render::PbrMaterialData mat{};
        apply_material_file(active_scene_dir, mr.material, mat);

        draws.push_back(render::PbrDrawItem{
            .model_matrix = model_arr,
            .prev_model_matrix = prev_arr,
            .vertex_buffer = cached->vb,
            .index_buffer = cached->ib,
            .index_count = static_cast<u32>(cached->cpu_mesh.indices.size()),
            .material = mat,
        });
#ifdef YR_RUNTIME_HAS_PHASE3
        if (rt_gi_initialized) {
            rt_draws.push_back(render::RtDrawItem{
                .vertex_buffer = cached->vb,
                .index_buffer = cached->ib,
                .vertex_count = static_cast<u32>(cached->cpu_mesh.vertices.size()),
                .vertex_stride_bytes = sizeof(asset::Vertex),
                .index_count = static_cast<u32>(cached->cpu_mesh.indices.size()),
                .model_matrix = model_arr,
                .base_color = mat.base_color_factor,
                .emissive = mat.emissive_factor,
                .roughness = mat.roughness_factor,
                .metallic = mat.metallic_factor,
            });
        }
        if (meshlet_initialized) {
            meshlet_sources.push_back(render::MeshletSourceMesh{
                .vertices = cached->cpu_mesh.vertices,
                .indices = cached->cpu_mesh.indices,
                .model_matrix = model_arr,
                .mesh_id = mesh_id_counter++,
            });
        }
#endif
    });
    if (mesh_err.has_value()) {
        return std::unexpected(*mesh_err);
    }

    // 3. Build, compile, and execute the primary PBR + PostFX (+ optional RT-GI) RenderGraph.
    render_graph.clear();
    if (!rdg_json_path.empty()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(rdg_json_path, ec) && !ec) {
            if (auto r = render_graph.load_from_file(rdg_json_path); !r) {
                return std::unexpected(r.error());
            }
        }
    }
    if (auto r = pbr_pipeline.register_with_rdg(render_graph, camera, lights, draws); !r) {
        return std::unexpected(r.error());
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (rt_gi_initialized && !rt_draws.empty()) {
        if (auto r = rt_gi_pipeline.register_with_rdg(render_graph, camera, lights, rt_draws); !r) {
            return std::unexpected(r.error());
        }
    }
#endif
    if (auto r = postfx_pipeline.register_with_rdg(render_graph, postfx_settings, camera); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = render_graph.mark_output("final_ldr"); !r) {
        return std::unexpected(r.error());
    }
    for (const auto& extra : extra_aov_outputs) {
        const std::string res_name = detail::aov_to_rdg_resource(extra);
        if (res_name != "final_ldr" && res_name != "meshlet_id" && res_name != "overdraw") {
            (void)render_graph.mark_output(res_name);
        }
    }
    if (auto r = render_graph.compile(*device, width, height); !r) {
        return std::unexpected(r.error());
    }
    std::vector<rhi::GpuPassTiming> frame_timings;
    if (auto r = execute_graph_once(*device, render_graph, frame_timings); !r) {
        return std::unexpected(r.error());
    }

    u32 meshlets_visible = 0;
    u32 rt_instances = 0;
    u32 alive_particles = 0;

#ifdef YR_RUNTIME_HAS_PHASE3
    if (rt_gi_initialized) {
        rt_instances = rt_gi_pipeline.stats().tlas_instance_count;
    }
    if (meshlet_initialized && !meshlet_sources.empty()) {
        if (auto built = meshlet_pipeline.build_meshlets(*device, meshlet_sources); !built) {
            return std::unexpected(built.error());
        }
        meshlet_graph.clear();
        if (auto r = meshlet_pipeline.register_with_rdg(meshlet_graph, camera, {}); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = meshlet_graph.compile(*device, width, height); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = execute_graph_once(*device, meshlet_graph, frame_timings); !r) {
            return std::unexpected(r.error());
        }
        meshlets_visible = meshlet_pipeline.last_cull_stats().meshlets_visible;
    }
    if (particles_initialized) {
        std::vector<render::GpuParticleEmitter> emitters;
        world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::ParticleEmitter& pe) {
            if (pe.enabled) {
                emitters.push_back(
                    render::GpuParticleEmitter{.emitter = pe, .world_position = tr.position});
            }
        });
        if (!emitters.empty()) {
            particles_graph.clear();
            if (auto r = gpu_particles.register_with_rdg(
                    particles_graph, camera, emitters, config.fixed_dt);
                !r) {
                return std::unexpected(r.error());
            }
            if (auto r = particles_graph.compile(*device, width, height); !r) {
                return std::unexpected(r.error());
            }
            if (auto r = execute_graph_once(*device, particles_graph, frame_timings); !r) {
                return std::unexpected(r.error());
            }
            alive_particles = gpu_particles.stats().alive_estimate;
        }
    }
#endif

    const auto cpu_end = std::chrono::steady_clock::now();
    const f64 cpu_ms = std::chrono::duration<f64, std::milli>(cpu_end - cpu_start).count();

    f64 gpu_ms = 0.0;
    u32 draw_calls = 0;
    last_pass_reports.clear();
    for (const auto& t : frame_timings) {
        gpu_ms += t.gpu_time_ms;
        draw_calls += static_cast<u32>(t.draw_calls);
        last_pass_reports.push_back(ai_bridge::PassTimingReport{
            .pass_name = t.pass_name,
            .gpu_time_ms = t.gpu_time_ms,
            .draw_calls = t.draw_calls,
            .triangles = t.triangles,
            .meshlets = meshlets_visible,
        });
    }

    frame_index += 1;
    last_stats = RuntimeFrameStats{
        .frame_index = frame_index,
        .width = width,
        .height = height,
        .cpu_ms = cpu_ms,
        .gpu_ms = gpu_ms,
        .active_passes = render_graph.last_stats().active_passes,
        .draw_calls = draw_calls,
        .validation_errors = device->validation_error_count(),
        .meshlets_visible = meshlets_visible,
        .rt_instances = rt_instances,
        .alive_particles = alive_particles,
    };
    return last_stats;
}

} // namespace yr::runtime
