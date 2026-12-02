#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/handle.hpp"
#include "yunreal/core/jobs.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <atomic>
#include <glaze/glaze.hpp>
#include <taskflow/taskflow.hpp>

namespace {

struct TestResourceTag {};

yr::Result<int> divide_checked(int a, int b) {
    if (b == 0) {
        return yr::make_error(yr::ErrorCode::InvalidArgument, "Division by zero");
    }
    return a / b;
}

} // namespace

TEST_CASE("Core Result and generational Handle contracts", "[core]") {
    yr::init_logging("YunRealTests", yr::LogLevel::Info);

    auto ok = divide_checked(12, 3);
    REQUIRE(ok.has_value());
    REQUIRE(*ok == 4);

    auto err = divide_checked(12, 0);
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().code == yr::ErrorCode::InvalidArgument);

    yr::Handle<TestResourceTag> empty{};
    REQUIRE_FALSE(empty.is_valid());

    yr::Handle<TestResourceTag> valid{.index = 7, .generation = 2};
    REQUIRE(valid.is_valid());
    REQUIRE(valid.index == 7);
    REQUIRE(valid.generation == 2);
}

TEST_CASE("JobSystem executes Taskflow DAG cleanly", "[core][jobs]") {
    yr::JobSystem jobs(2);
    REQUIRE(jobs.worker_count() == 2);

    tf::Taskflow flow;
    std::atomic<int> sum{0};
    auto a = flow.emplace([&] { sum.fetch_add(10); });
    auto b = flow.emplace([&] { sum.fetch_add(20); });
    auto c = flow.emplace([&] { sum.fetch_add(5); });
    a.precede(c);
    b.precede(c);

    jobs.run_and_wait(flow);
    REQUIRE(sum.load() == 35);
    REQUIRE(yr::JobSystem::dump_dot(flow).find("digraph") != std::string::npos);
}

TEST_CASE("ECS World supports Flecs ChildOf, IsA prefabs, and JSON export", "[ecs]") {
    yr::ecs::World world;

    auto helmet_prefab = world.create_prefab("DamagedHelmetPrefab");
    helmet_prefab.set<yr::ecs::Transform>({
        .position = {0.0f, 1.0f, 0.0f},
        .rotation_euler_deg = {0.0f, 0.0f, 0.0f},
        .scale = {1.0f, 1.0f, 1.0f},
    });
    helmet_prefab.set<yr::ecs::MeshRenderer>({
        .mesh = "assets/helmet.glb",
        .material = "materials/helmet.yun.mat.json",
        .cast_shadows = true,
        .visible = true,
    });

    auto root = world.create_entity("SceneRoot");
    auto hero = world.instantiate_prefab(helmet_prefab, "HeroHelmet");
    hero.child_of(root);
    hero.set<yr::ecs::Transform>({
        .position = {0.0f, 1.2f, 0.0f},
        .rotation_euler_deg = {0.0f, 45.0f, 0.0f},
        .scale = {1.5f, 1.5f, 1.5f},
    });

    REQUIRE(hero.has<yr::ecs::MeshRenderer>());
    REQUIRE(hero.parent() == root);
    const auto& tr = hero.get<yr::ecs::Transform>();
    REQUIRE(tr.position[1] == 1.2f);
    REQUIRE(tr.scale[0] == 1.5f);

    world.step(0.016f);

    auto world_json = world.export_world_json();
    REQUIRE(world_json.has_value());
    REQUIRE(world_json->find("HeroHelmet") != std::string::npos);
}

TEST_CASE("Glaze C++23 reflection produces valid JSON and JSON Schemas", "[ecs][ai_bridge][glaze]") {
    yr::ecs::Transform src{
        .position = {1.0f, 2.0f, 3.0f},
        .rotation_euler_deg = {0.0f, 90.0f, 0.0f},
        .scale = {2.0f, 2.0f, 2.0f},
    };

    std::string json;
    REQUIRE_FALSE(glz::write_json(src, json));

    yr::ecs::Transform dst{};
    REQUIRE_FALSE(glz::read_json(dst, json));
    REQUIRE(dst.position == src.position);
    REQUIRE(dst.rotation_euler_deg == src.rotation_euler_deg);
    REQUIRE(dst.scale == src.scale);

    auto transform_schema = yr::ecs::World::json_schema_for<yr::ecs::Transform>();
    REQUIRE(transform_schema.has_value());
    REQUIRE(transform_schema->find("position") != std::string::npos);

    yr::ai_bridge::FrameReport report{
        .frame_index = 10,
        .width = 1920,
        .height = 1080,
        .total_cpu_ms = 2.1,
        .total_gpu_ms = 6.4,
        .vram_used_mb = 512.0,
        .validation_errors = 0,
        .passes = {
            {.pass_name = "gbuffer", .gpu_time_ms = 1.8, .draw_calls = 120, .triangles = 250000},
            {.pass_name = "lighting", .gpu_time_ms = 3.2, .draw_calls = 1, .triangles = 2},
        },
    };

    auto report_json = yr::ai_bridge::frame_report_to_json(report);
    REQUIRE(report_json.has_value());
    REQUIRE(report_json->find("\"gbuffer\"") != std::string::npos);

    auto report_schema = yr::ai_bridge::frame_report_schema_json();
    REQUIRE(report_schema.has_value());
    REQUIRE(report_schema->find("validation_errors") != std::string::npos);
}

TEST_CASE("Phase 0 contract stubs behave predictably", "[platform][rhi][asset]") {
    auto headless_win = yr::platform::create_window({.width = 640, .height = 360, .headless = true});
    REQUIRE(headless_win.has_value());
    REQUIRE((*headless_win)->is_headless());
    REQUIRE((*headless_win)->framebuffer_size().x == 640);

    auto rhi_res = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    REQUIRE(rhi_res.has_value());
    REQUIRE((*rhi_res)->validation_error_count() == 0);

    auto gltf_res = yr::asset::load_gltf_scene("samples/01_pbr_gallery/helmet.glb");
    REQUIRE_FALSE(gltf_res.has_value());
    REQUIRE(gltf_res.error().code == yr::ErrorCode::NotFound);
}

TEST_CASE("Injected input: virtual keys map to the names scripts and the player use",
          "[platform][input]") {
    using yr::platform::injected_key_name;
    CHECK(injected_key_name('W') == "w");
    CHECK(injected_key_name('A') == "a");
    CHECK(injected_key_name('7') == "7");
    CHECK(injected_key_name(0x25) == "left");
    CHECK(injected_key_name(0x28) == "down");
    CHECK(injected_key_name(0x20) == "space");
    CHECK(injected_key_name(0x1B) == "escape");
    CHECK(injected_key_name(0xFF).empty()); // unmapped keys are ignored, not guessed

    // The injected message ids are a stable contract with scripts/bg_input.ps1 (WM_APP + n).
    CHECK(yr::platform::kInjectedMouseMessage == 0x8011u);
    CHECK(yr::platform::kInjectedKeyMessage == 0x8012u);

    CHECK(yr::platform::kInjectedWheelMessage == 0x8013u);

    // Message buffer: order is preserved, wheel becomes a sample at the last mouse position and
    // modifier state follows the key messages.
    {
        using namespace yr::platform;
        InjectedInputBuffer buf;
        CHECK_FALSE(buf.push_message(0x0200u, 0, 0, 1000)); // WM_MOUSEMOVE is not ours
        CHECK(buf.push_message(kInjectedKeyMessage, 0x11, 1, 1000)); // Ctrl down
        CHECK(buf.push_message(kInjectedMouseMessage, 1, 30 | (40 << 16), 1001));
        CHECK(buf.push_message(kInjectedWheelMessage, static_cast<yr::u64>(-240 & 0xFFFF), 0, 1002));
        CHECK(buf.push_message(kInjectedWheelMessage, 120, 1, 1003)); // horizontal
        CHECK(buf.push_message(kInjectedMouseMessage, 0, 31 | (40 << 16), 1004));
        CHECK(buf.push_message(kInjectedKeyMessage, 0x41, 1, 1004));
        InjectedInput out;
        buf.poll(out, 1100);
        REQUIRE(out.mouse_samples.size() == 4);
        CHECK(out.mouse_samples[0].x == 30.0f);
        CHECK(out.mouse_samples[1].wheel_y == -2.0f); // two notches towards the user
        CHECK(out.mouse_samples[1].y == 40.0f);
        CHECK(out.mouse_samples[1].buttons == 1u);    // button state carried through the wheel
        CHECK(out.mouse_samples[2].wheel_x == 1.0f);
        CHECK(out.mouse_samples[3].x == 31.0f);
        CHECK(out.mouse_samples[3].wheel_y == 0.0f);
        REQUIRE(out.keys.size() == 2);
        CHECK(out.keys[0].vk == 0x11);
        CHECK(out.modifiers == kInjectedModCtrl);
        CHECK(out.mouse_active);
        // Regression: a message stamped on an even millisecond and polled in the same millisecond
        // must still count as an active gesture (an unsigned wrap released held buttons mid-drag).
        buf.push_message(kInjectedMouseMessage, 1, 5 | (5 << 16), 5000);
        buf.poll(out, 5000);
        CHECK(out.mouse_active);
        buf.push_message(kInjectedKeyMessage, 0x11, 0, 1200);
        buf.poll(out, 9000);
        CHECK(out.modifiers == 0u);
        CHECK_FALSE(out.mouse_active);
        CHECK(out.mouse_samples.empty());
    }

    // Headless windows never produce injected input.
    auto headless = yr::platform::create_window({.headless = true});
    REQUIRE(headless.has_value());
    yr::platform::InjectedInput in;
    in.mouse_active = true;
    (*headless)->poll_injected_input(in);
    CHECK_FALSE(in.mouse_active);
    CHECK(in.keys.empty());
}

TEST_CASE("Injected input: one ordered stream keeps keys, text, clicks and wheel in arrival order",
          "[platform][input]") {
    using namespace yr::platform;
    InjectedInputBuffer buf;
    // "Ctrl down -> click (press, release) -> wheel -> text -> Ctrl up", all before one poll.
    buf.push_message(kInjectedKeyMessage, 0x11, 1, 1000);
    buf.push_message(kInjectedMouseMessage, 0, 10 | (20 << 16), 1001);
    buf.push_message(kInjectedMouseMessage, 1, 10 | (20 << 16), 1002);
    buf.push_message(kInjectedMouseMessage, 0, 10 | (20 << 16), 1003);
    buf.push_message(kInjectedWheelMessage, 120, 0, 1004);
    buf.push_message(kInjectedTextMessage, 0xD55C, 0, 1005);
    buf.push_message(kInjectedTextMessage, 0xD800, 0, 1005); // lone surrogate: dropped
    buf.push_message(kInjectedKeyMessage, 0x11, 0, 1006);
    InjectedInput in;
    buf.poll(in, 1010);
    using K = InjectedEvent::Kind;
    const std::vector<K> kinds = {K::Key, K::Mouse, K::Mouse, K::Mouse, K::Mouse, K::Text, K::Key};
    REQUIRE(in.events.size() == kinds.size());
    for (std::size_t i = 0; i < kinds.size(); ++i) CHECK(in.events[i].kind == kinds[i]);
    CHECK(in.events[4].mouse.wheel_y == 1.0f);
    CHECK(in.text == U"\xD55C");

    // Replay: events apply in order, at most one mouse state change per frame.
    InjectedReplayer replay;
    replay.push(std::move(in));
    std::vector<InjectedEvent> f;
    replay.step(f); // Ctrl down + hover
    REQUIRE(f.size() == 2);
    CHECK((f[0].kind == K::Key && f[0].key.down));
    CHECK(replay.mouse().buttons == 0u);
    replay.step(f); // press, never merged with the hover or the release
    REQUIRE(f.size() == 1);
    CHECK(replay.mouse().buttons == 1u);
    replay.step(f); // release
    CHECK(replay.mouse().buttons == 0u);
    replay.step(f); // wheel sample (delivered once; the held state carries no wheel)
    REQUIRE(f.size() == 1);
    CHECK(f[0].mouse.wheel_y == 1.0f);
    CHECK(replay.mouse().wheel_y == 0.0f);
    replay.step(f); // trailing text + Ctrl up drain together, after every mouse event
    REQUIRE(f.size() == 2);
    CHECK(f[0].kind == K::Text);
    CHECK((f[1].kind == K::Key && !f[1].key.down));
    replay.step(f);
    CHECK(f.empty());

    // Activity rule boundaries: stamped later than the poll clock, and exactly at the 1.5 s edge.
    InjectedInputBuffer b2;
    b2.push_message(kInjectedMouseMessage, 1, 5 | (5 << 16), 2001);
    b2.poll(in, 2000);
    CHECK(in.mouse_active); // now < ticks must not wrap into "ended"
    b2.poll(in, 2001 + 1499);
    CHECK(in.mouse_active);
    b2.poll(in, 2001 + 1500);
    CHECK_FALSE(in.mouse_active);
}
