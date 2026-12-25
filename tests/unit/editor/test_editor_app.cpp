#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/core/source_path.hpp"

#include <imgui_internal.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_editor_test_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

[[nodiscard]] std::filesystem::path find_arena_scene_path() {
    const std::filesystem::path rel =
        std::filesystem::path("samples") / "03_vertical_slice" / "scenes" / "arena.yun.scene.json";
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        std::error_code ec;
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / rel;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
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

    std::error_code ec;
    if (auto hit = search_up(std::filesystem::current_path(ec)); !hit.empty()) {
        return hit;
    }
    return search_up(yr::source_path(__FILE__).parent_path());
}

[[nodiscard]] std::size_t count_non_black_pixels(const std::vector<yr::u8>& rgba) {
    std::size_t non_black = 0;
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (rgba[i] > 12u || rgba[i + 1] > 12u || rgba[i + 2] > 12u) {
            ++non_black;
        }
    }
    return non_black;
}

[[nodiscard]] std::size_t count_distinct_luma_buckets(const std::vector<yr::u8>& rgba) {
    std::array<bool, 16> buckets{};
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const yr::u32 luma = (static_cast<yr::u32>(rgba[i]) +
                              static_cast<yr::u32>(rgba[i + 1]) +
                              static_cast<yr::u32>(rgba[i + 2])) /
                             3u;
        buckets[luma / 16u] = true;
    }
    std::size_t count = 0;
    for (bool b : buckets) {
        if (b) {
            ++count;
        }
    }
    return count;
}

} // namespace

TEST_CASE("Editor: ImGuiRhiRenderer texture handle packing round-trips losslessly",
          "[editor][unit]") {
    using yr::editor::ImGuiRhiRenderer;

    const yr::rhi::TextureHandle invalid{};
    CHECK(ImGuiRhiRenderer::encode_texture_id(invalid) == static_cast<ImTextureID>(0));
    CHECK_FALSE(ImGuiRhiRenderer::decode_texture_id(0).is_valid());

    // Index 0, generation 0 must still produce a non-zero ImTextureID.
    const yr::rhi::TextureHandle zero_handle{.index = 0u, .generation = 0u};
    const ImTextureID zero_id = ImGuiRhiRenderer::encode_texture_id(zero_handle);
    REQUIRE(zero_id != static_cast<ImTextureID>(0));
    CHECK(ImGuiRhiRenderer::decode_texture_id(zero_id) == zero_handle);

    const yr::rhi::TextureHandle sample{.index = 42u, .generation = 777u};
    const ImTextureID sample_id = ImGuiRhiRenderer::encode_texture_id(sample);
    CHECK(ImGuiRhiRenderer::decode_texture_id(sample_id) == sample);
}

TEST_CASE("Editor: headless Vulkan rendering of 6 panels, 3D viewport, ImGuizmo, and PNG export",
          "[editor][vulkan][gpu]") {
    const auto arena_path = find_arena_scene_path();
    REQUIRE_FALSE(arena_path.empty());

    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 640;
    cfg.height = 360;
    cfg.initial_scene = arena_path;

    auto init_res = editor.initialize(cfg);
    if (!init_res) {
        SKIP("Headless Vulkan editor unavailable: " << init_res.error().message);
    }

    REQUIRE(editor.is_initialized());
    REQUIRE(editor.runtime().rhi_device() != nullptr);
    REQUIRE(editor.renderer().is_initialized());

    // Select a visible hero entity so ImGuizmo::Manipulate renders on the 3D viewport.
    editor.select_entity("hero_drone");
    CHECK(editor.selected_entity_id() == "hero_drone");

    // Render 3 frames across AOV/Gizmo modes to exercise epoch-safe ring buffers & ImGuizmo.
    const std::array<yr::editor::AovChannel, 3> frame_aovs = {
        yr::editor::AovChannel::Lit,
        yr::editor::AovChannel::Albedo,
        yr::editor::AovChannel::PhysicsColliders,
    };

    for (yr::u32 i = 0; i < 3u; ++i) {
        editor.set_active_aov(frame_aovs[i]);
        auto metrics = editor.tick_and_render_frame();
        REQUIRE(metrics.has_value());
        CHECK(metrics->frame_index == static_cast<yr::u64>(i + 1u));
        CHECK(metrics->width == 640u);
        CHECK(metrics->height == 360u);
        // Dear ImGui Docking uses frame 0 to finalize newly built DockBuilder nodes;
        // all 6 docked panels emit full geometry from frame 1 onward.
        if (i == 0u) {
            CHECK(metrics->imgui_vertices >= 4u);
            CHECK(metrics->imgui_indices >= 6u);
            CHECK(metrics->imgui_draw_calls >= 1u);
        } else {
            CHECK(metrics->imgui_vertices > 100u);
            CHECK(metrics->imgui_indices > 150u);
            CHECK(metrics->imgui_draw_calls > 2u);
        }
        CHECK(metrics->gizmo_drawn);
        CHECK(metrics->validation_errors == 0u);
    }

    // Readback offscreen composite texture and verify non-black, multi-tone UI + 3D content.
    auto rgba = editor.readback_composite_rgba8();
    REQUIRE(rgba.has_value());
    REQUIRE(rgba->size() == static_cast<std::size_t>(640u) * 360u * 4u);
    CHECK(count_non_black_pixels(*rgba) > 10000u);
    CHECK(count_distinct_luma_buckets(*rgba) >= 4u);

    // Export composite frame to PNG in a temporary directory and clean up automatically.
    TempDirGuard tmp("png");
    const auto out_png = tmp.dir / "editor_frame.png";
    REQUIRE(editor.export_composite_png(out_png).has_value());
    REQUIRE(std::filesystem::is_regular_file(out_png));
    CHECK(std::filesystem::file_size(out_png) > 1024u);

    REQUIRE(editor.runtime().rhi_device()->validation_error_count() == 0u);
    editor.shutdown();
}

TEST_CASE("Editor: live-sync Transform patch and MCP tools (scene.patch, sim.step, profile, script)",
          "[editor][mcp][livesync][gpu]") {
    const auto arena_path = find_arena_scene_path();
    REQUIRE_FALSE(arena_path.empty());

    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.initial_scene = arena_path;

    auto init_res = editor.initialize(cfg);
    if (!init_res) {
        SKIP("Headless Vulkan editor unavailable: " << init_res.error().message);
    }

    // 1. Editor Transform patch API immediately updates ECS World and scene.inspect JSON.
    const yr::u64 sync_before = editor.live_sync_count();
    yr::ecs::Transform moved_crate{};
    moved_crate.position = {2.75f, 1.25f, -0.5f};
    moved_crate.rotation_euler_deg = {0.0f, 45.0f, 0.0f};
    moved_crate.scale = {1.2f, 1.2f, 1.2f};

    auto patch_res = editor.patch_entity_transform("crate_dynamic_a", moved_crate);
    REQUIRE(patch_res.has_value());
    CHECK(editor.live_sync_count() > sync_before);

    const flecs::entity crate = editor.runtime().world().raw().lookup("crate_dynamic_a");
    REQUIRE(crate.is_valid());
    REQUIRE(crate.has<yr::ecs::Transform>());
    const auto& crate_tr = crate.get<yr::ecs::Transform>();
    CHECK(crate_tr.position[0] == Catch::Approx(2.75f).margin(1e-3f));
    CHECK(crate_tr.position[1] == Catch::Approx(1.25f).margin(1e-3f));
    CHECK(crate_tr.position[2] == Catch::Approx(-0.5f).margin(1e-3f));

    // Verify scene.inspect JSON via MCP console reflects the patched position.
    const std::string inspect_resp = editor.execute_mcp_json_rpc(
        R"({"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"scene.inspect","arguments":{"query":"crate_dynamic_a"}}})");
    REQUIRE(inspect_resp.find(R"("isError":false)") != std::string::npos);
    CHECK(inspect_resp.find("2.75") != std::string::npos);
    CHECK(inspect_resp.find("1.25") != std::string::npos);

    // 2. External MCP JSON-RPC `scene.patch` triggers on_live_sync and updates ECS World.
    const yr::u64 sync_before_rpc = editor.live_sync_count();
    const std::string rpc_patch_resp = editor.execute_mcp_json_rpc(
        R"({"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"scene.patch","arguments":{"atomic":true,"patch":[{"op":"add","path":"/entities/-","value":{"id":"mcp_live_beacon","components":{"Transform":{"position":[4.25,2.0,1.5]}}}}]}}})");
    REQUIRE(rpc_patch_resp.find(R"("isError":false)") != std::string::npos);
    CHECK(editor.live_sync_count() > sync_before_rpc);

    const flecs::entity beacon = editor.runtime().world().raw().lookup("mcp_live_beacon");
    REQUIRE(beacon.is_valid());
    REQUIRE(beacon.has<yr::ecs::Transform>());
    CHECK(beacon.get<yr::ecs::Transform>().position[0] == Catch::Approx(4.25f).margin(1e-3f));

    // 3. Built-in MCP tools: sim.step, render.profile_frame, script.reload.
    auto step_res = editor.step_simulation_once();
    REQUIRE(step_res.has_value());
    CHECK(step_res->steps == 1u);
    CHECK(step_res->physics_state_hash != 0u);
    CHECK(editor.last_physics_state_hash() == step_res->physics_state_hash);

    auto prof_res = editor.refresh_profiler(1);
    REQUIRE(prof_res.has_value());
    CHECK(prof_res->width == 320u);
    CHECK(prof_res->height == 180u);
    CHECK(prof_res->validation_errors == 0u);
    CHECK_FALSE(prof_res->passes.empty());

    // Invoke script.reload through the editor's MCP registry (succeeds when ts_sdk_dir is detected).
    if (editor.runtime().script_engine() != nullptr) {
        auto reload_res = editor.reload_scripts();
        REQUIRE(reload_res.has_value());
        CHECK(reload_res->ok);
        CHECK(reload_res->reloaded_count >= 1u);
    }

    // Regression: UI actions that re-render the runtime (profile/MCP) are deferred until after
    // the ImGui frame is submitted; running them mid-frame destroyed the viewport texture
    // already recorded in the draw list and killed the editor.
    bool deferred_ran = false;
    editor.defer_ui_action([&] {
        deferred_ran = true;
        REQUIRE(editor.refresh_profiler(1).has_value());
    });
    CHECK_FALSE(deferred_ran);

    // Render one final frame to confirm console/profiler/inspector draw cleanly after MCP updates.
    auto frame_res = editor.tick_and_render_frame();
    REQUIRE(frame_res.has_value());
    CHECK(deferred_ran);
    REQUIRE(editor.tick_and_render_frame().has_value());

    // Regression: saving must keep the loaded scene settings (render_graph, gravity, ...).
    {
        TempDirGuard save_tmp("save");
        const auto saved_path = save_tmp.dir / "saved.yun.scene.json";
        REQUIRE(editor.save_active_scene(saved_path).has_value());
        std::ifstream saved_in(saved_path, std::ios::binary);
        std::stringstream saved_text;
        saved_text << saved_in.rdbuf();
        std::ifstream orig_in(arena_path, std::ios::binary);
        std::stringstream orig_text;
        orig_text << orig_in.rdbuf();
        if (orig_text.str().find("default_pbr.yun.rdg.json") != std::string::npos) {
            CHECK(saved_text.str().find("default_pbr.yun.rdg.json") != std::string::npos);
        }
    }
    CHECK(frame_res->validation_errors == 0u);
    CHECK(editor.mcp_console_log().size() >= 4u);

    REQUIRE(editor.runtime().rhi_device()->validation_error_count() == 0u);
    editor.shutdown();
}

TEST_CASE("Editor: gizmo decompose round-trips the renderer's YXZ Euler convention",
          "[editor][math][regression]") {
    using yr::ecs::decompose_matrix;
    using yr::ecs::local_matrix;
    const std::array<std::array<yr::f32, 3>, 4> rotations{{
        {30.0f, 45.0f, 0.0f},
        {-20.0f, 120.0f, 35.0f},
        {10.0f, -75.0f, -60.0f},
        {0.0f, 0.0f, 90.0f},
    }};
    for (const auto& rot : rotations) {
        yr::ecs::Transform in{};
        in.position = {1.5f, -2.0f, 3.25f};
        in.rotation_euler_deg = rot;
        in.scale = {2.0f, 0.5f, 1.25f};
        const yr::ecs::Transform out = decompose_matrix(local_matrix(in));
        for (int i = 0; i < 3; ++i) {
            CHECK(out.position[i] == Catch::Approx(in.position[i]).margin(1e-4f));
            CHECK(out.rotation_euler_deg[i] == Catch::Approx(rot[i]).margin(1e-2f));
            CHECK(out.scale[i] == Catch::Approx(in.scale[i]).margin(1e-4f));
        }
    }
}

TEST_CASE("Editor: injected background input drives ImGui mouse and keys without a real device",
          "[editor][input][gpu]") {
    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.initial_scene = find_arena_scene_path();
    auto init = editor.initialize(cfg);
    if (!init) {
        SKIP("Headless Vulkan editor unavailable: " << init.error().message);
    }
    REQUIRE(editor.tick_and_render_frame().has_value());

    auto inject = [&](bool active, float x, float y, yr::u32 buttons,
                      std::vector<yr::platform::InjectedKey> keys = {}) {
        yr::platform::InjectedInput in;
        in.mouse_active = active;
        if (active) in.mouse_samples.push_back({x, y, buttons});
        in.keys = std::move(keys);
        editor.set_injected_input(std::move(in));
        REQUIRE(editor.tick_and_render_frame().has_value());
    };

    // Hover, then press: ImGui sees the injected position and the held button.
    inject(true, 120.0f, 60.0f, 0u);
    CHECK(ImGui::GetIO().MousePos.x == Catch::Approx(120.0f));
    CHECK(ImGui::GetIO().MousePos.y == Catch::Approx(60.0f));
    inject(true, 120.0f, 60.0f, 1u);
    inject(true, 120.0f, 60.0f, 1u);
    CHECK(ImGui::GetIO().MouseDown[0]);
    inject(true, 120.0f, 60.0f, 0u);
    inject(true, 120.0f, 60.0f, 0u);
    CHECK_FALSE(ImGui::GetIO().MouseDown[0]);

    // A slow frame delivers move, press and release in ONE poll. They must be played back one
    // per frame so the press is still seen (regression: only the last state survived).
    {
        yr::platform::InjectedInput burst;
        burst.mouse_active = true;
        burst.mouse_samples = {{30.0f, 30.0f, 0u}, {30.0f, 30.0f, 1u}, {30.0f, 30.0f, 0u}};
        editor.set_injected_input(std::move(burst));
        bool saw_press = false;
        for (int frame = 0; frame < 5; ++frame) {
            REQUIRE(editor.tick_and_render_frame().has_value());
            saw_press = saw_press || ImGui::GetIO().MouseDown[0];
        }
        CHECK(saw_press);
        CHECK_FALSE(ImGui::GetIO().MouseDown[0]);
    }

    // A gesture that ends while the button is held must not leave ImGui mid-drag.
    inject(true, 40.0f, 40.0f, 1u);
    inject(true, 40.0f, 40.0f, 1u);
    CHECK(ImGui::GetIO().MouseDown[0]);
    for (int i = 0; i < 4; ++i) {
        // Past the 1.5 s activity window: the platform reports the mouse as inactive again.
        yr::platform::InjectedInput idle;
        idle.mouse_active = false;
        editor.set_injected_input(std::move(idle));
        REQUIRE(editor.tick_and_render_frame().has_value());
    }
    CHECK_FALSE(ImGui::GetIO().MouseDown[0]);

    // Keys reach ImGui as key events.
    inject(false, 0, 0, 0u, {{.vk = 0x25, .down = true}});
    inject(false, 0, 0, 0u);
    CHECK(ImGui::IsKeyDown(ImGuiKey_LeftArrow));
    inject(false, 0, 0, 0u, {{.vk = 0x25, .down = false}});
    inject(false, 0, 0, 0u);
    CHECK_FALSE(ImGui::IsKeyDown(ImGuiKey_LeftArrow));

    editor.shutdown();
}

TEST_CASE("Editor: injected text is queued in order as ImGui text events", "[editor][input][gpu]") {
    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.initial_scene = find_arena_scene_path();
    auto init = editor.initialize(cfg);
    if (!init) {
        SKIP("Headless Vulkan editor unavailable: " << init.error().message);
    }
    REQUIRE(editor.tick_and_render_frame().has_value());

    // Two polls (a slow-frame burst) must concatenate, not overwrite.
    yr::platform::InjectedInput a;
    a.text = U"한a";
    editor.set_injected_input(std::move(a));
    yr::platform::InjectedInput b;
    b.text = U"글\U0001F600";
    editor.set_injected_input(std::move(b));
    REQUIRE(editor.tick_and_render_frame().has_value());

    // apply_injected_input runs before NewFrame, so the whole text burst is consumed within the
    // same tick (order/content is verified end to end by the InputText test below).
    CHECK(ImGui::GetCurrentContext()->InputEventsQueue.Size == 0);

    // The font actually has Hangul glyphs when the system font is installed.
    if (std::filesystem::exists("C:/Windows/Fonts/malgun.ttf")) {
        ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
        ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
        REQUIRE(baked != nullptr);
        CHECK(baked->FindGlyphNoFallback(0xD55C) != nullptr); // 한
        CHECK(baked->FindGlyphNoFallback(0xAE00) != nullptr); // 글
    }
    editor.shutdown();
}

TEST_CASE("Editor: InputText receives injected Hangul, ASCII and astral text", "[editor][input]") {
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(320, 180);
    REQUIRE(yr::editor::load_korean_font(io, "C:/Windows/Fonts/malgun.ttf") ==
            std::filesystem::exists("C:/Windows/Fonts/malgun.ttf"));
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);

    char buf[64] = "";
    int frame_no = 0;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::Begin("t");
        if (frame_no++ < 3) ImGui::SetKeyboardFocusHere(); // window is skipped while appearing
        ImGui::InputText("##in", buf, sizeof(buf));
        ImGui::End();
        ImGui::Render();
    };
    frame();
    frame();
    frame();
    for (const char32_t cp : std::u32string_view(U"드론 abc\U0001F600")) {
        io.AddInputCharacter(static_cast<unsigned int>(cp));
    }
    frame();
    // IMGUI_USE_WCHAR32 is on: the astral emoji (U+1F600) is kept as 4-byte UTF-8, not U+FFFD.
    CHECK(sizeof(ImWchar) == 4);
    CHECK(std::string(buf) == "드론 abc😀");
    ImGui::DestroyContext(ctx);
}

TEST_CASE("Editor: Korean font loading falls back cleanly when the file is missing", "[editor][input]") {
    ImGuiContext* ctx = ImGui::CreateContext();
    CHECK_FALSE(yr::editor::load_korean_font(ImGui::GetIO(), "C:/no/such/font.ttf"));
    CHECK(ImGui::GetIO().Fonts->Fonts.Size == 0); // caller then adds the default font
    ImGui::DestroyContext(ctx);
}

TEST_CASE("Editor: injected wheel, modifiers and drag samples reach ImGui (slow-frame safe)",
          "[editor][input][gpu]") {
    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.initial_scene = find_arena_scene_path();
    auto init = editor.initialize(cfg);
    if (!init) {
        SKIP("Headless Vulkan editor unavailable: " << init.error().message);
    }
    editor.select_entity("hero_drone");
    for (int i = 0; i < 3; ++i) REQUIRE(editor.tick_and_render_frame().has_value());

    auto send = [&](std::vector<yr::platform::InjectedMouseSample> samples,
                    std::vector<yr::platform::InjectedKey> keys = {}) {
        yr::platform::InjectedInput in;
        in.mouse_active = true;
        in.mouse_samples = std::move(samples);
        in.keys = std::move(keys);
        editor.set_injected_input(std::move(in));
    };
    auto tick = [&](int n) {
        for (int i = 0; i < n; ++i) REQUIRE(editor.tick_and_render_frame().has_value());
    };

    // (a) wheel: lands in io.MouseWheel on the frame its sample is replayed.
    send({{100.0f, 100.0f, 0u, 2.0f, 0.0f}});
    // EndFrame clears io.MouseWheel, so sample it right after NewFrame with a context hook.
    static float wheel_sum;
    wheel_sum = 0.0f;
    ImGuiContextHook hook{};
    hook.Type = ImGuiContextHookType_NewFramePost;
    hook.Callback = [](ImGuiContext* ctx, ImGuiContextHook*) { wheel_sum += ctx->IO.MouseWheel; };
    const ImGuiID hook_id = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    for (int i = 0; i < 4; ++i) { // ImGui may trickle the wheel one frame after the position
        tick(1);
    }
    ImGui::RemoveContextHook(ImGui::GetCurrentContext(), hook_id);
    CHECK(wheel_sum == Catch::Approx(2.0f)); // exactly once, not re-applied

    // (b) Ctrl modifier reaches io.KeyCtrl; Shift too; released again afterwards.
    send({}, {{.vk = 0x11, .down = true}, {.vk = 0x10, .down = true}});
    tick(2);
    CHECK(ImGui::GetIO().KeyCtrl);
    CHECK(ImGui::GetIO().KeyShift);
    send({}, {{.vk = 0x11, .down = false}, {.vk = 0x10, .down = false}});
    tick(2);
    CHECK_FALSE(ImGui::GetIO().KeyCtrl);

    // (c)+(d) drag: find a drag widget in the inspector by hovering, then press, move in steps and
    // release. ALL samples are delivered in one poll (a slow frame) and must still drag the value.
    ImGuiWindow* insp = ImGui::FindWindowByName("Component Inspector");
    REQUIRE(insp != nullptr);
    const flecs::entity hero = editor.runtime().world().raw().lookup("hero_drone");
    REQUIRE(hero.is_valid());
    const auto before = hero.get<yr::ecs::Transform>().position;
    bool saw_dragging = false;
    // The first control below the "Transform" header is Position.x (a DragFloat). Hover-scan for it.
    const ImGuiID header_id = insp->GetID("Transform");
    // The value column starts right of the fixed label column.
    const float x = insp->Pos.x + yr::editor_overlay::tool_style::kPanelPadding +
                    yr::editor_overlay::tool_style::kLabelColumn + 24.0f;
    for (float y = insp->Pos.y + 30.0f; y < insp->Pos.y + 200.0f; y += 3.0f) {
        send({{x, y, 0u}});
        tick(2);
        const ImGuiID hovered = ImGui::GetCurrentContext()->HoveredId;
        if (hovered == 0 || hovered == header_id) continue;
        // All samples in ONE poll (a slow frame): press, 10 steps of 4 px, release.
        std::vector<yr::platform::InjectedMouseSample> seq{{x, y, 0u}, {x, y, 1u}};
        for (int i = 1; i <= 10; ++i) seq.push_back({x + 4.0f * static_cast<float>(i), y, 1u});
        seq.push_back({x + 40.0f, y, 0u});
        send(std::move(seq));
        for (int f = 0; f < 20; ++f) {
            tick(1);
            saw_dragging = saw_dragging || ImGui::IsMouseDragging(0);
        }
        break;
    }
    // A committed edit rebuilds the entity: look it up again instead of using the old handle.
    const auto after =
        editor.runtime().world().raw().lookup("hero_drone").get<yr::ecs::Transform>().position;
    CHECK(saw_dragging);
    // 40 px at 0.05 units/px: every step must count, not just the first one.
    CHECK(after[0] - before[0] == Catch::Approx(2.0f).margin(0.15f));
    editor.shutdown();
}

TEST_CASE("Editor: color emoji font merges via FreeType, falls back when absent", "[editor][font]") {
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(320, 180);
    yr::editor::load_korean_font(io, "C:/Windows/Fonts/malgun.ttf");
    if (io.Fonts->Fonts.Size == 0) {
        io.Fonts->AddFontDefault();
    }
    // A missing file is a silent no-op, never a crash.
    CHECK_FALSE(yr::editor::merge_emoji_font(io, "C:/no/such/seguiemj.ttf"));
    const bool has_emoji_font = std::filesystem::exists("C:/Windows/Fonts/seguiemj.ttf");
    CHECK(yr::editor::merge_emoji_font(io, "C:/Windows/Fonts/seguiemj.ttf") == has_emoji_font);
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    REQUIRE(px != nullptr);
    if (has_emoji_font) {
        ImFont* font = io.Fonts->Fonts[0];
        ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
        REQUIRE(baked != nullptr);
        CHECK(baked->FindGlyphNoFallback(0x1F600) != nullptr);
        CHECK(baked->FindGlyphNoFallback(0x1F3AE) != nullptr);
        CHECK(baked->FindGlyphNoFallback(0x1F680) != nullptr);
        if (std::filesystem::exists("C:/Windows/Fonts/malgun.ttf")) {
            CHECK(baked->FindGlyphNoFallback(0xD55C) != nullptr); // Hangul still present
        }
    }
    ImGui::DestroyContext(ctx);
}

TEST_CASE("Editor: Ctrl down, click, Ctrl up arriving in one poll keeps Ctrl held during the click",
          "[editor][input][gpu]") {
    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.initial_scene = find_arena_scene_path();
    auto init = editor.initialize(cfg);
    if (!init) {
        SKIP("Headless Vulkan editor unavailable: " << init.error().message);
    }
    REQUIRE(editor.tick_and_render_frame().has_value());

    // Sample (Ctrl, left button) right after NewFrame, i.e. what widgets see that frame.
    struct Seen { bool ctrl; bool down; };
    static std::vector<Seen> seen;
    seen.clear();
    ImGuiContextHook hook{};
    hook.Type = ImGuiContextHookType_NewFramePost;
    hook.Callback = [](ImGuiContext* c, ImGuiContextHook*) {
        seen.push_back({c->IO.KeyCtrl, c->IO.MouseDown[0]});
    };
    const ImGuiID hook_id = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);

    using namespace yr::platform;
    InjectedInput in;
    in.mouse_active = true;
    auto key = [](int vk, bool down) {
        return InjectedEvent{.kind = InjectedEvent::Kind::Key, .key = {.vk = vk, .down = down}};
    };
    auto mouse = [](yr::u32 buttons) {
        return InjectedEvent{.kind = InjectedEvent::Kind::Mouse, .mouse = {50.0f, 50.0f, buttons}};
    };
    in.events = {key(0x11, true), mouse(0), mouse(1), mouse(0), key(0x11, false)};
    editor.set_injected_input(std::move(in));
    for (int i = 0; i < 8; ++i) REQUIRE(editor.tick_and_render_frame().has_value());
    ImGui::RemoveContextHook(ImGui::GetCurrentContext(), hook_id);

    bool saw_click_with_ctrl = false;
    bool saw_click_without_ctrl = false;
    bool ctrl_released_after_click = false;
    bool click_seen = false;
    for (const Seen& s : seen) {
        if (s.down) {
            click_seen = true;
            (s.ctrl ? saw_click_with_ctrl : saw_click_without_ctrl) = true;
        } else if (click_seen && !s.ctrl) {
            ctrl_released_after_click = true; // Ctrl up came only after the press
        }
    }
    CHECK(saw_click_with_ctrl);
    CHECK_FALSE(saw_click_without_ctrl);
    CHECK(ctrl_released_after_click);
    editor.shutdown();
}
