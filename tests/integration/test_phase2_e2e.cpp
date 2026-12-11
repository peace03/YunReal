#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/scene/scene_manager.hpp"
#include "yunreal/script/script_engine.hpp"
#include "yunreal/core/source_path.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_p2_e2e_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path,
                     std::string_view content,
                     bool bump_mtime = false) {
    std::filesystem::create_directories(path.parent_path());
    std::error_code ec;
    const bool existed = std::filesystem::exists(path, ec);
    const auto old_time = existed ? std::filesystem::last_write_time(path, ec)
                                  : std::filesystem::file_time_type{};
    {
        std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
        REQUIRE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        REQUIRE(out.good());
    }
    if (bump_mtime && existed) {
        std::filesystem::last_write_time(path, old_time + std::chrono::seconds(2), ec);
    }
}

std::filesystem::path find_repo_path(std::filesystem::path rel_subpath) {
    std::filesystem::path dir = std::filesystem::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / rel_subpath;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        const auto parent = dir.parent_path();
        if (parent == dir) {
            break;
        }
        dir = parent;
    }
    std::filesystem::path src_dir = yr::source_path(__FILE__).parent_path();
    for (int depth = 0; depth < 12 && !src_dir.empty(); ++depth) {
        const auto candidate = src_dir / rel_subpath;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        const auto parent = src_dir.parent_path();
        if (parent == src_dir) {
            break;
        }
        src_dir = parent;
    }
    return {};
}

std::array<yr::f32, 16> to_array(const yr::Mat4& m) noexcept {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

yr::render::PbrCameraData make_e2e_camera(yr::u32 width, yr::u32 height) {
    const yr::Vec3 eye(0.0f, 1.0f, 4.5f);
    const yr::Vec3 target(0.0f, 0.2f, 0.0f);
    const yr::Vec3 up(0.0f, 1.0f, 0.0f);
    const yr::Mat4 view = glm::lookAtRH(eye, target, up);
    const yr::Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(50.0f),
        static_cast<yr::f32>(width) / static_cast<yr::f32>(height),
        0.1f,
        150.0f);
    const yr::Mat4 vp = proj * view;

    return yr::render::PbrCameraData{
        .view_proj = to_array(vp),
        .inv_view_proj = to_array(glm::inverse(vp)),
        .view = to_array(view),
        .proj = to_array(proj),
        .prev_view_proj = to_array(vp),
        .position = {eye.x, eye.y, eye.z},
        .near_plane = 0.1f,
        .far_plane = 150.0f,
        .width = width,
        .height = height,
        .jitter = {0.0f, 0.0f},
    };
}

struct E2eGpuCleanup {
    yr::rhi::IRhiDevice* device = nullptr;
    yr::render::PbrPipeline* pbr = nullptr;
    yr::render::PostFxPipeline* postfx = nullptr;
    yr::render::RenderGraph* graph = nullptr;
    yr::render::IblResources ibl{};
    yr::rhi::BufferHandle vb{};
    yr::rhi::BufferHandle ib{};

    ~E2eGpuCleanup() {
        if (!device) {
            return;
        }
        device->wait_idle();
        if (graph) {
            graph->release_gpu_resources(*device);
        }
        if (postfx) {
            postfx->destroy(*device);
        }
        if (ibl.brdf_lut.is_valid()) device->destroy_texture(ibl.brdf_lut);
        if (ibl.prefilter_cubemap.is_valid()) device->destroy_texture(ibl.prefilter_cubemap);
        if (ibl.irradiance_cubemap.is_valid()) device->destroy_texture(ibl.irradiance_cubemap);
        if (ibl.env_cubemap.is_valid()) device->destroy_texture(ibl.env_cubemap);
        if (pbr) {
            pbr->destroy(*device);
        }
        if (ib.is_valid()) device->destroy_buffer(ib);
        if (vb.is_valid()) device->destroy_buffer(vb);
        device->wait_idle();
    }
};

} // namespace

TEST_CASE("Phase 2 E2E: SceneManager + QuickJS-NG + default_pbr RDG + PBR + PostFX + FLIP",
          "[integration][phase2]") {
    TempDirGuard tmp("loop");
    const auto sdk_dir =
        find_repo_path(std::filesystem::path("sdk") / "ts" / "node_modules" / ".bin" / "esbuild.cmd")
            .parent_path()
            .parent_path()
            .parent_path();
    const auto rdg_json_path =
        find_repo_path(std::filesystem::path("shaders") / "rdg" / "default_pbr.yun.rdg.json");
    REQUIRE(std::filesystem::is_directory(sdk_dir));
    REQUIRE(std::filesystem::is_regular_file(rdg_json_path));

    const auto script_path = tmp.dir / "move_sphere.ts";
    write_text_file(script_path, R"(
export function onInit(ctx: any): void {
    const tr = ctx.getTransform();
    tr.position[0] = -1.2;
    ctx.setTransform(tr);
}
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += 0.25 * dt;
    ctx.setTransform(tr);
}
)");

    const auto prefab_path = tmp.dir / "hero_sphere.yun.prefab.json";
    write_text_file(prefab_path, R"({
        "version": "1.0",
        "name": "HeroSpherePrefab",
        "root": {
            "id": "hero_sphere",
            "components": {
                "Transform": { "position": [0.0, 0.2, 0.0], "scale": [1.0, 1.0, 1.0] },
                "DirectionalLight": { "color": [1.0, 0.96, 0.9], "intensity_lux": 95000.0, "cast_shadows": true },
                "SkyAtmosphere": { "sun_intensity": 22.0, "ozone_density": 1.0 },
                "PostProcessVolume": {
                    "bloom_enabled": true,
                    "bloom_intensity": 0.12,
                    "taa_enabled": true,
                    "exposure_ev": 0.0,
                    "volumetric_fog_enabled": true,
                    "fog_density": 0.015
                },
                "ScriptComponent": { "module_path": "move_sphere.ts", "enabled": true }
            }
        }
    })");

    yr::scene::SceneManager scene_mgr;
    auto prefab_res = scene_mgr.load_prefab(prefab_path);
    REQUIRE(prefab_res.has_value());

    yr::ecs::World world;
    auto hero_res = scene_mgr.instantiate_prefab(world, *prefab_res, "hero_actor");
    REQUIRE(hero_res.has_value());
    flecs::entity hero = *hero_res;
    REQUIRE(hero.has<yr::ecs::Transform>());
    REQUIRE(hero.has<yr::ecs::DirectionalLight>());
    REQUIRE(hero.has<yr::ecs::SkyAtmosphere>());
    REQUIRE(hero.has<yr::ecs::PostProcessVolume>());
    REQUIRE(hero.has<yr::ecs::ScriptComponent>());

    auto script_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{
        .ts_sdk_dir = sdk_dir,
        .enable_hot_reload = true,
    });
    REQUIRE(script_res.has_value());
    auto& script_engine = *script_res;
    REQUIRE(script_engine->bundle_and_load_module(script_path, world).has_value());
    REQUIRE(script_engine->attach_entity_script(world, hero, script_path).has_value());
    REQUIRE(script_engine->step_on_init(world).has_value());
    REQUIRE(hero.get<yr::ecs::Transform>().position[0] == Catch::Approx(-1.2f));

    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    if (!dev_ret) {
        SKIP("No headless Vulkan device available: " << dev_ret.error().message);
    }
    auto& device = *dev_ret.value();

    constexpr yr::u32 kWidth = 128;
    constexpr yr::u32 kHeight = 128;

    const auto sphere_mesh = yr::asset::create_procedural_uv_sphere(0.65f, 20u, 28u);
    const auto vb_bytes = std::span<const yr::u8>(
        reinterpret_cast<const yr::u8*>(sphere_mesh.vertices.data()),
        sphere_mesh.vertices.size() * sizeof(yr::asset::Vertex));
    const auto ib_bytes = std::span<const yr::u8>(
        reinterpret_cast<const yr::u8*>(sphere_mesh.indices.data()),
        sphere_mesh.indices.size() * sizeof(yr::u32));
    auto vb = device.create_buffer({.size_bytes = vb_bytes.size(), .vertex_buffer = true});
    auto ib = device.create_buffer({.size_bytes = ib_bytes.size(), .index_buffer = true});
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device.upload_buffer(*vb, vb_bytes).has_value());
    REQUIRE(device.upload_buffer(*ib, ib_bytes).has_value());

    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 1024, .ibl_env_size = 32}).has_value());

    yr::render::PostFxPipeline postfx;
    REQUIRE(postfx.initialize(device, kWidth, kHeight).has_value());

    yr::render::RenderGraph graph;
    E2eGpuCleanup cleanup{
        .device = &device,
        .pbr = &pbr,
        .postfx = &postfx,
        .graph = &graph,
        .vb = *vb,
        .ib = *ib,
    };

    {
        auto cmd_res = device.create_command_list();
        REQUIRE(cmd_res.has_value());
        cmd_res.value()->begin();
        auto bake_res = pbr.bake_ibl(device, *cmd_res.value(), "procedural_day");
        REQUIRE(bake_res.has_value());
        cleanup.ibl = *bake_res;
        cmd_res.value()->end();
        REQUIRE(device.submit(*cmd_res.value()).has_value());
    }

    auto camera = make_e2e_camera(kWidth, kHeight);
    const yr::render::PbrLightData lights{
        .sun = hero.get<yr::ecs::DirectionalLight>(),
        .sun_direction = {-0.4f, -0.8f, -0.3f},
    };

    auto render_frame = [&](const yr::ecs::Transform& tr,
                            yr::u32 frame_idx,
                            yr::asset::ImageRgba8& out_img) {
        const yr::Mat4 model = glm::translate(
            yr::Mat4(1.0f), yr::Vec3(tr.position[0], tr.position[1], tr.position[2]));
        const yr::render::PbrDrawItem item{
            .model_matrix = to_array(model),
            .prev_model_matrix = to_array(model),
            .vertex_buffer = *vb,
            .index_buffer = *ib,
            .index_count = static_cast<yr::u32>(sphere_mesh.indices.size()),
            .material = yr::render::PbrMaterialData{
                .base_color_factor = {0.95f, 0.3f, 0.15f, 1.0f},
                .metallic_factor = 0.25f,
                .roughness_factor = 0.35f,
            },
        };
        const std::array<yr::render::PbrDrawItem, 1> draws{item};

        const yr::render::PostFxSettings settings{
            .sky = hero.get<yr::ecs::SkyAtmosphere>(),
            .volume = hero.get<yr::ecs::PostProcessVolume>(),
            .sun_direction = {0.4f, 0.8f, 0.3f},
            .time_seconds = static_cast<yr::f32>(frame_idx) * 0.016f,
            .frame_index = frame_idx,
        };

        graph.clear();
        REQUIRE(graph.load_from_file(rdg_json_path).has_value());
        REQUIRE(pbr.register_with_rdg(graph, camera, lights, draws).has_value());
        REQUIRE(postfx.register_with_rdg(graph, settings, camera).has_value());
        REQUIRE(graph.mark_output("final_ldr").has_value());
        REQUIRE(graph.compile(device, kWidth, kHeight).has_value());

        const auto& stats = graph.last_stats();
        REQUIRE(stats.active_passes == 12u); // + ECR-G09 decals
        REQUIRE(stats.culled_passes == 0u);

        auto cmd_res = device.create_command_list();
        REQUIRE(cmd_res.has_value());
        auto& cmd = *cmd_res.value();
        cmd.begin();
        REQUIRE(graph.execute(device, cmd).has_value());
        cmd.end();
        REQUIRE(device.submit(cmd).has_value());

        const auto final_ldr = graph.get_texture("final_ldr");
        REQUIRE(final_ldr.is_valid());
        auto rb = device.readback_texture(final_ldr);
        REQUIRE(rb.has_value());
        out_img = yr::asset::ImageRgba8{
            .width = kWidth,
            .height = kHeight,
            .pixels = std::move(*rb),
        };
    };

    yr::asset::ImageRgba8 frame1_img{};
    render_frame(hero.get<yr::ecs::Transform>(), 0u, frame1_img);

    // Hot-reload TypeScript to shift sphere visibly to the right side (+1.2)
    write_text_file(script_path, R"(
export function onInit(ctx: any): void {
    const tr = ctx.getTransform();
    tr.position[0] = -1.2;
    ctx.setTransform(tr);
}
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] += 2.4 * dt;
    ctx.setTransform(tr);
}
)",
                    true);

    auto reloads = script_engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    REQUIRE(reloads->size() == 1u);
    REQUIRE((*reloads)[0].diagnostics.empty());

    REQUIRE(script_engine->step_update(world, 1.0f).has_value());
    REQUIRE(hero.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.2f));

    yr::asset::ImageRgba8 frame2_img{};
    render_frame(hero.get<yr::ecs::Transform>(), 1u, frame2_img);

    auto self_diff = yr::ai_bridge::compare_images_rgba8(frame1_img, frame1_img, 0.99);
    REQUIRE(self_diff.has_value());
    REQUIRE(self_diff->flip_mean == Catch::Approx(0.0).margin(1e-6));
    REQUIRE(self_diff->flip_max == Catch::Approx(0.0).margin(1e-6));
    REQUIRE(self_diff->ssim == Catch::Approx(1.0).margin(1e-6));
    REQUIRE(self_diff->passed);

    auto motion_diff = yr::ai_bridge::compare_images_rgba8(frame2_img, frame1_img, 0.99);
    REQUIRE(motion_diff.has_value());
    REQUIRE(motion_diff->flip_mean > 0.005);
    REQUIRE(motion_diff->flip_max > 0.1);

    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
