// Item 213 (Phase E3) runtime acceptance: a VoxelVolume streams its Transvoxel chunks into the
// G-Buffer, gives the shown LOD0 chunks static mesh colliders, and an MCP voxel.edit sphere carves
// both (render + physics); disabling the volume releases everything.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace voxel_test {

struct Timing {
    double p50 = 0.0;
    double p95 = 0.0;
    double max = 0.0;
    yr::u64 count = 0;
};

struct Seams {
    bool ran = false;
    yr::u64 triangles = 0;
    yr::u64 open_edges = 0;
    yr::u64 nonmanifold_edges = 0;
    yr::u64 orientation_mismatches = 0;
};

struct Status {
    bool active = false;
    yr::u64 entity = 0;
    bool busy = false;
    yr::u32 shown_chunks = 0;
    std::array<yr::u32, 4> shown_per_lod{};
    yr::u32 drawn = 0;
    yr::u64 triangles = 0;
    yr::u64 gpu_bytes = 0;
    yr::u32 edits_committed = 0;
    yr::u32 last_edit_chunks = 0;
    double last_edit_worker_ms = 0.0;
    yr::u32 bodies = 0;
    yr::u32 body_failures = 0;
    yr::u32 hitches = 0;
    Timing mesh_ms, collider_ms, edit_chunk_ms, edit_total_ms, update_ms, main_ms, upload_ms, body_ms;
    double edit_wait_ms = 0.0;
    Seams seams;
};

} // namespace voxel_test

namespace {

using voxel_test::Status;

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_voxel_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr std::string_view kScene = R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 40, 40], "rotation_euler_deg": [-40, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 2000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true } } },
    { "id": "Caves", "components": { "VoxelVolume": { "view_distance_m": 64, "lod_count": 3, "workers": 2 } } }
  ]
})";

Status parse(const std::string& s) {
    Status st;
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(st, s));
    return st;
}

} // namespace

TEST_CASE("Runtime: VoxelVolume streams, collides and carves through voxel.edit", "[runtime][voxel][gpu][physics]") {
    TempDirGuard tmp;
    const auto scene = tmp.dir / "voxel.yun.scene.json";
    {
        std::ofstream out(scene, std::ios::binary);
        out << kScene;
    }
    constexpr yr::u32 kW = 160, kH = 96;
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = true,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .enable_particles = false,
                                   .enable_hot_reload = false,
                                   .width = kW,
                                   .height = kH});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto mcp = [&](std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        REQUIRE(r.has_value());
        return parse(*r);
    };
    // Stream in: frames until the workers settle (bounded).
    Status st;
    for (int i = 0; i < 600; ++i) {
        REQUIRE(rt.render_frame().has_value());
        st = mcp("voxel.status", "{}");
        if (st.active && !st.busy && st.shown_chunks > 0u && st.drawn == st.shown_chunks) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(st.active);
    CHECK_FALSE(st.busy);
    CHECK(st.shown_chunks > 0u);
    CHECK(st.drawn == st.shown_chunks);
    CHECK(st.shown_per_lod[0] > 0u);
    CHECK(st.shown_per_lod[1] > 0u);
    CHECK(st.triangles > 0u);
    CHECK(st.bodies > 0u);
    CHECK(st.body_failures == 0u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);

    // The lower half of the view is voxel ground in the G-Buffer.
    REQUIRE(rt.render_frame().has_value());
    rt.rhi_device()->wait_idle();
    auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
    REQUIRE(albedo.has_value());
    std::size_t covered = 0, total = 0;
    for (std::size_t y = kH * 3u / 4u; y < kH; ++y) {
        for (std::size_t x = 0; x < kW; ++x) {
            ++total;
            covered += (*albedo)[(y * kW + x) * 4u + 3u] > 0u ? 1u : 0u;
        }
    }
    INFO("covered " << covered << " of " << total);
    CHECK(covered == total);

    // Physics: a ray down hits the LOD0 chunk collider (resolved to the volume entity).
    yr::physics::PhysicsWorld* pw = rt.physics_world();
    REQUIRE(pw != nullptr);
    const flecs::entity caves = rt.world().raw().lookup("Caves");
    const auto ray = [&] { return pw->raycast(yr::Vec3(3.3f, 90.0f, 2.7f), yr::Vec3(0.0f, -1.0f, 0.0f), 200.0f); };
    const auto hit = ray();
    REQUIRE(hit.has_value());
    CHECK(hit->user_data == caves.id());

    // Steady state, then an asynchronous edit while frames render: main-thread cost per frame.
    (void)mcp("voxel.status", R"({"reset_timings":true})");
    for (int i = 0; i < 30; ++i) REQUIRE(rt.render_frame().has_value());
    const Status steady = mcp("voxel.status", R"({"reset_timings":true})");
    const std::string async_edit = "{\"op\":\"remove\",\"radius_m\":2,\"center\":[" + std::to_string(hit->point.x + 6.0f) +
                                   "," + std::to_string(hit->point.y) + "," + std::to_string(hit->point.z - 5.0f) + "]}";
    (void)mcp("voxel.edit", async_edit);
    Status during;
    for (int i = 0; i < 400; ++i) {
        REQUIRE(rt.render_frame().has_value());
        during = mcp("voxel.status", "{}");
        if (during.edits_committed == 1u && !during.busy) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(during.edits_committed == 1u);
    WARN("voxel main thread: steady p50 " << steady.main_ms.p50 << " max " << steady.main_ms.max << " ms (update max "
                                          << steady.update_ms.max << "); edit frames max " << during.main_ms.max
                                          << " ms (update max " << during.update_ms.max << ", upload max "
                                          << during.upload_ms.max << ", body swap max " << during.body_ms.max
                                          << "), hitches " << during.hitches << ", edit " << during.last_edit_chunks
                                          << " chunks committed after " << during.edit_total_ms.max << " ms");

    // Carve a 2 m sphere at the hit point: the next frame's collider is >= 1.5 m lower there.
    const std::string params = "{\"op\":\"remove\",\"radius_m\":2,\"wait\":true,\"center\":[" +
                               std::to_string(hit->point.x) + "," + std::to_string(hit->point.y) + "," +
                               std::to_string(hit->point.z) + "]}";
    const Status edited = mcp("voxel.edit", params);
    CHECK(edited.edits_committed == 2u);
    CHECK(edited.last_edit_chunks >= 1u);
    REQUIRE(rt.render_frame().has_value());
    const auto after = ray();
    REQUIRE(after.has_value());
    CHECK(after->point.y < hit->point.y - 1.5f);
    st = mcp("voxel.status", R"({"seam_audit":true})");
    CHECK(st.drawn == st.shown_chunks);
    // The carved, re-meshed chunks still close against their neighbours (LOD seams included).
    CHECK(st.seams.ran);
    CHECK(st.seams.triangles == st.triangles);
    CHECK(st.seams.open_edges == 0u);
    CHECK(st.seams.nonmanifold_edges == 0u);
    CHECK(st.seams.orientation_mismatches == 0u);
    WARN("voxel runtime: " << st.shown_chunks << " chunks (" << st.shown_per_lod[0] << "/" << st.shown_per_lod[1] << "/"
                           << st.shown_per_lod[2] << "), " << st.triangles << " triangles, " << st.bodies
                           << " bodies; edit " << edited.last_edit_chunks << " chunks, worker "
                           << edited.last_edit_worker_ms << " ms, edit chunk max " << st.edit_chunk_ms.max
                           << " ms, collider p50 " << st.collider_ms.p50 << " ms, wait " << edited.edit_wait_ms
                           << " ms; main p50 " << st.main_ms.p50 << " max " << st.main_ms.max << " ms, body swap max "
                           << st.body_ms.max << " ms");

    // Disabling the volume releases the chunks, bodies and workers.
    caves.get_mut<yr::ecs::VoxelVolume>().enabled = false;
    REQUIRE(rt.render_frame().has_value());
    CHECK_FALSE(mcp("voxel.status", "{}").active);
    CHECK_FALSE(ray().has_value());
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}
