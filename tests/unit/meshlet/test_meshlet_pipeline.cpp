#include "yunreal/render/meshlet_pipeline.hpp"

#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cstring>
#include <set>

namespace {

using namespace yr;
using render::MeshletCullStats;
using render::MeshletPipeline;
using render::MeshletSourceMesh;

std::array<f32, 16> to_array(const Mat4& m) {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(f32) * 16);
    return out;
}

render::PbrCameraData make_camera(const Vec3& eye, const Vec3& target, u32 size) {
    const Mat4 view = glm::lookAtRH(eye, target, Vec3(0.0f, 1.0f, 0.0f));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 200.0f);
    return {
        .view_proj = to_array(proj * view),
        .view = to_array(view),
        .proj = to_array(proj),
        .position = {eye.x, eye.y, eye.z},
        .near_plane = 0.1f,
        .far_plane = 200.0f,
        .width = size,
        .height = size,
    };
}

/// Planar grid facing +Z, `cells` x `cells` quads spanning [-half, half].
asset::MeshAsset make_wall(f32 half, u32 cells) {
    asset::MeshAsset mesh;
    for (u32 y = 0; y <= cells; ++y) {
        for (u32 x = 0; x <= cells; ++x) {
            asset::Vertex v;
            v.position = {-half + 2.0f * half * static_cast<f32>(x) / static_cast<f32>(cells),
                          -half + 2.0f * half * static_cast<f32>(y) / static_cast<f32>(cells), 0.0f};
            v.normal = {0.0f, 0.0f, 1.0f};
            mesh.vertices.push_back(v);
        }
    }
    for (u32 y = 0; y < cells; ++y) {
        for (u32 x = 0; x < cells; ++x) {
            const u32 i = y * (cells + 1) + x;
            for (u32 idx : {i, i + 1, i + cells + 2, i, i + cells + 2, i + cells + 1}) {
                mesh.indices.push_back(idx);
            }
        }
    }
    return mesh;
}

MeshletSourceMesh source_of(const asset::MeshAsset& mesh, const Mat4& model, u32 id) {
    return {.vertices = mesh.vertices, .indices = mesh.indices, .model_matrix = to_array(model), .mesh_id = id};
}

struct FrameResult {
    MeshletCullStats stats;
    std::vector<u8> meshlet_id;
    std::vector<u8> overdraw;
    u32 active_passes = 0;
    bool ok = false;
};

FrameResult run_frame(rhi::IRhiDevice& device, MeshletPipeline& pipeline, const render::PbrCameraData& camera) {
    FrameResult out;
    render::RenderGraph graph;
    REQUIRE(pipeline.register_with_rdg(graph, camera, {}).has_value());
    REQUIRE(graph.compile(device, camera.width, camera.height).has_value());
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(graph.execute(device, cmd).has_value());
    cmd.end();
    const auto submit = device.submit(cmd);
    if (!submit) {
        FAIL(submit.error().message);
    }
    out.stats = pipeline.last_cull_stats();
    out.active_passes = graph.last_stats().active_passes;
    auto id = device.readback_texture(graph.get_texture("meshlet_id"));
    auto od = device.readback_texture(graph.get_texture("overdraw"));
    REQUIRE(id.has_value());
    REQUIRE(od.has_value());
    out.meshlet_id = std::move(*id);
    out.overdraw = std::move(*od);
    graph.release_gpu_resources(device);
    out.ok = true;
    return out;
}

std::unique_ptr<rhi::IRhiDevice> make_device() {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        WARN("Skipping meshlet GPU test, Vulkan device creation failed: " << dev.error().message);
        return nullptr;
    }
    return std::move(*dev);
}

struct PixelSummary {
    u32 non_black = 0;
    std::set<u32> colors;
};

PixelSummary summarize(const std::vector<u8>& px) {
    PixelSummary s;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        const u32 rgb = u32{px[i]} | (u32{px[i + 1]} << 8) | (u32{px[i + 2]} << 16);
        if (rgb != 0) {
            ++s.non_black;
            s.colors.insert(rgb);
        }
    }
    return s;
}

constexpr u32 kSize = 128;

} // namespace

TEST_CASE("Meshlet builder splits UV sphere and multi-mesh input within meshopt limits", "[meshlet][builder]") {
    auto device = make_device();
    if (!device) {
        return;
    }
    MeshletPipeline pipeline;
    REQUIRE(pipeline.initialize(*device).has_value());

    const auto sphere = asset::create_procedural_uv_sphere(1.0f, 24, 32);
    const auto cube = asset::create_procedural_cube(2.0f);
    const MeshletSourceMesh meshes[] = {source_of(sphere, Mat4(1.0f), 1),
                                        source_of(cube, glm::translate(Mat4(1.0f), Vec3(4.0f, 0.0f, 0.0f)), 2)};
    auto built = pipeline.build_meshlets(*device, meshes);
    REQUIRE(built.has_value());
    CHECK(built->meshlet_count > 8);
    CHECK(built->total_triangles == (sphere.indices.size() + cube.indices.size()) / 3);

    const auto cpu = pipeline.cpu_meshlets();
    REQUIRE(cpu.size() == built->meshlet_count);
    u32 triangles = 0;
    for (const auto& m : cpu) {
        CHECK(m.vertex_count >= 3);
        CHECK(m.vertex_count <= 64);
        CHECK(m.triangle_count >= 1);
        CHECK(m.triangle_count <= 124);
        CHECK(m.bounding_sphere[3] > 0.0f);
        triangles += m.triangle_count;
    }
    CHECK(triangles == built->total_triangles);

    // Invalid inputs are rejected with clean errors.
    CHECK_FALSE(pipeline.build_meshlets(*device, std::span<const MeshletSourceMesh>{}).has_value());
    const std::vector<u32> bad_indices{0, 1, 9999};
    const MeshletSourceMesh bad[] = {{.vertices = cube.vertices, .indices = bad_indices}};
    CHECK_FALSE(pipeline.build_meshlets(*device, bad).has_value());
    CHECK_FALSE(pipeline.build_meshlets(*device, std::span<const render::PbrDrawItem>{}).has_value());

    pipeline.destroy(*device);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("Meshlet mesh shader path renders MeshletId and Overdraw AOVs", "[meshlet][gpu][mesh]") {
    auto device = make_device();
    if (!device) {
        return;
    }
    if (!device->capabilities().mesh_shaders_supported) {
        WARN("VK_EXT_mesh_shader unavailable; skipping mesh shader test.");
        return;
    }
    MeshletPipeline pipeline;
    REQUIRE(pipeline.initialize(*device, {.two_pass_occlusion = true, .allow_mesh_shader = true}).has_value());
    const auto sphere = asset::create_procedural_uv_sphere(1.5f, 24, 32);
    const MeshletSourceMesh meshes[] = {source_of(sphere, Mat4(1.0f), 1)};
    REQUIRE(pipeline.build_meshlets(*device, meshes).has_value());

    const auto frame = run_frame(*device, pipeline, make_camera({0, 0, 6}, {0, 0, 0}, kSize));
    CHECK(frame.stats.used_mesh_shader);
    CHECK(frame.stats.meshlets_visible > 0);
    CHECK(frame.stats.meshlets_visible <= frame.stats.meshlets_total);
    CHECK(frame.active_passes == 3);

    const auto id = summarize(frame.meshlet_id);
    CHECK(id.non_black > 500);
    CHECK(id.colors.size() >= 4);
    CHECK(summarize(frame.overdraw).non_black > 500);

    pipeline.destroy(*device);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("Meshlet fallback path matches the mesh shader outputs", "[meshlet][gpu][fallback]") {
    auto device = make_device();
    if (!device) {
        return;
    }
    MeshletPipeline pipeline;
    REQUIRE(pipeline.initialize(*device, {.two_pass_occlusion = false, .allow_mesh_shader = false}).has_value());
    const auto sphere = asset::create_procedural_uv_sphere(1.5f, 24, 32);
    const MeshletSourceMesh meshes[] = {source_of(sphere, Mat4(1.0f), 1)};
    REQUIRE(pipeline.build_meshlets(*device, meshes).has_value());

    const auto camera = make_camera({0, 0, 6}, {0, 0, 0}, kSize);
    const auto frame = run_frame(*device, pipeline, camera);
    CHECK_FALSE(frame.stats.used_mesh_shader);
    CHECK(frame.stats.meshlets_visible > 0);
    CHECK(frame.active_passes == 1);
    const auto id = summarize(frame.meshlet_id);
    CHECK(id.non_black > 500);
    CHECK(id.colors.size() >= 4);
    CHECK(summarize(frame.overdraw).non_black > 500);

    if (device->capabilities().mesh_shaders_supported) {
        MeshletPipeline mesh_pipeline;
        REQUIRE(mesh_pipeline.initialize(*device, {.two_pass_occlusion = false, .allow_mesh_shader = true}).has_value());
        REQUIRE(mesh_pipeline.build_meshlets(*device, meshes).has_value());
        const auto mesh_frame = run_frame(*device, mesh_pipeline, camera);
        CHECK(mesh_frame.stats.used_mesh_shader);
        CHECK(mesh_frame.stats.meshlets_visible == frame.stats.meshlets_visible);
        CHECK(mesh_frame.meshlet_id == frame.meshlet_id);
        mesh_pipeline.destroy(*device);
    }

    pipeline.destroy(*device);
    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("Meshlet Two-Pass Hi-Z culls occluded and out-of-frustum meshlets", "[meshlet][gpu][hiz]") {
    auto device = make_device();
    if (!device) {
        return;
    }
    const auto wall = make_wall(15.0f, 16);
    const auto sphere = asset::create_procedural_uv_sphere(1.0f, 16, 24);
    const MeshletSourceMesh meshes[] = {
        source_of(wall, Mat4(1.0f), 1),                                              // occluder wall at z = 0
        source_of(sphere, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.0f, -10.0f)), 2),  // hidden behind the wall
        source_of(sphere, glm::translate(Mat4(1.0f), Vec3(60.0f, 0.0f, 0.0f)), 3),   // outside the frustum
        source_of(sphere, glm::translate(Mat4(1.0f), Vec3(2.5f, 0.0f, 4.0f)), 4),    // visible, in front of the wall
    };
    const auto camera = make_camera({0, 0, 10}, {0, 0, 0}, kSize);

    auto run = [&](bool two_pass) {
        MeshletPipeline pipeline;
        REQUIRE(pipeline.initialize(*device, {.two_pass_occlusion = two_pass}).has_value());
        REQUIRE(pipeline.build_meshlets(*device, meshes).has_value());
        auto frame = run_frame(*device, pipeline, camera);
        pipeline.destroy(*device);
        return frame;
    };
    const auto single = run(false);
    const auto two = run(true);

    CHECK(single.stats.meshlets_total > 0);
    CHECK(single.stats.meshlets_total == two.stats.meshlets_total);
    // Frustum + backface cone culling alone already drops meshlets (off-screen sphere, back faces).
    CHECK(single.stats.meshlets_visible < single.stats.meshlets_total);
    // The Hi-Z pass removes the sphere hidden behind the wall on top of that.
    CHECK(two.stats.meshlets_visible < single.stats.meshlets_visible);
    CHECK(two.stats.meshlets_visible < two.stats.meshlets_total);
    CHECK(two.stats.meshlets_visible > 0);
    CHECK(summarize(two.meshlet_id).non_black > 1000);

    CHECK(device->validation_error_count() == 0);
}

TEST_CASE("Meshlet pipeline reports clean errors before setup", "[meshlet][edge]") {
    auto device = make_device();
    if (!device) {
        return;
    }
    MeshletPipeline pipeline;
    render::RenderGraph graph;
    CHECK_FALSE(pipeline.register_with_rdg(graph, {}, {}).has_value());
    const auto sphere = asset::create_procedural_uv_sphere(1.0f, 8, 8);
    const MeshletSourceMesh meshes[] = {source_of(sphere, Mat4(1.0f), 1)};
    CHECK_FALSE(pipeline.build_meshlets(*device, meshes).has_value());
    CHECK(pipeline.last_cull_stats().meshlets_total == 0);
    CHECK(device->validation_error_count() == 0);
}
