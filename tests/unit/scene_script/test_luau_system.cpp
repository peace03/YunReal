// Item 234: sandboxed Luau system (SoA batch, hot swap state, limits).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/script/luau_system.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <string>

using Catch::Approx;
using namespace yr;

namespace {

constexpr const char* kMover = R"(
return {
  entities = {"a", "b", "missing"},
  init = function(state, yr)
    state.steps = 0
    yr.define("movement", { {name = "go", bindings = {"key:w"}},
                           {name = "h", kind = "Axis2", bindings = {"key:d", "key:w>y"}},
                           {name = "r", bindings = {"key:r"}, trigger = "Hold", trigger_s = 1} })
  end,
  update = function(yr, batch, state, dt)
    state.steps += 1
    if yr.down("go") then
      for i = 0, batch.n - 1 do
        if buffer.readu8(batch.alive, i) == 1 then
          buffer.writef32(batch.pos, i * 12, buffer.readf32(batch.pos, i * 12) + dt)
        end
      end
    end
    yr.hud("n", tostring(state.steps), 1, 2)
  end,
}
)";

std::unique_ptr<script::LuauSystem> make_system(script::LuauHost host = {}, script::LuauDesc desc = {}) {
    auto s = script::LuauSystem::create(desc, std::move(host));
    REQUIRE(s.has_value());
    return std::move(*s);
}

} // namespace

TEST_CASE("Luau: yr.hold reads the fill of a Hold action", "[luau]") { // Phase I-4
    ecs::World world;
    platform::InputActionSystem input;
    input.settings.step_dt = 0.25f;
    auto sys = make_system({.input = &input});
    REQUIRE(sys->load(R"(return {
        init = function(state, yr) yr.define("movement", { {name = "r", bindings = {"key:r"}, trigger = "Hold", trigger_s = 1} }) end,
        update = function(yr, batch, state) state.hold = yr.hold("r") end })", "hold").has_value());
    input.handle_event({.type = platform::EventType::KeyDown, .key_name = "r"});
    input.end_step();
    input.end_step();
    REQUIRE(sys->update(world, 0.25f).has_value());
    CHECK(*sys->state_json() == R"({"hold":0.5})");
}

TEST_CASE("Luau: yr.render calls the style and projection tools", "[luau]") {
    ecs::World world;
    std::vector<std::string> calls;
    script::LuauHost host;
    host.call = [&](std::string_view tool, std::string_view params) -> Result<std::string> {
        calls.push_back(std::string(tool) + " " + std::string(params));
        if (params.find("nope") != std::string_view::npos) return make_error(ErrorCode::InvalidArgument, "unknown preset");
        return std::string(R"({"ok":true})");
    };
    auto sys = make_system(std::move(host));
    REQUIRE(sys->load(R"(return { update = function(yr, batch, state)
        state.ok = yr.render.set_style_preset("cel_shading").ok
        yr.render.set_style_preset("pixel_art", {outline = 0.5})
        yr.render.set_projection("isometric", {target = "Hero"})
        yr.render.get_style_preset()
        local r, message = yr.render.set_style_preset("nope")
        state.message = message
        state.sealed = not pcall(function() yr.render.extra = 1 end)
    end })", "style").has_value());
    REQUIRE(sys->update(world, 0.016f).has_value());
    REQUIRE(calls.size() == 5u);
    CHECK(calls[0] == R"(render.set_style_preset {"preset":"cel_shading"})");
    CHECK(calls[1] == R"(render.set_style_preset {"outline":0.5,"preset":"pixel_art"})");
    CHECK(calls[2] == R"(camera.set_projection {"target":"Hero","mode":"isometric"})");
    CHECK(calls[3] == "render.get_style_preset {}");
    const std::string state = *sys->state_json();
    CHECK(state.find(R"("ok":true)") != std::string::npos);
    CHECK(state.find("unknown preset") != std::string::npos);
    CHECK(state.find(R"("sealed":true)") != std::string::npos);
}

TEST_CASE("Luau: SoA batch writes back to ECS; hot swap keeps state", "[luau]") {
    ecs::World world;
    world.raw().entity("a").set<ecs::Transform>({});
    world.raw().entity("b").set<ecs::Transform>({});
    platform::InputActionSystem input;
    auto sys = make_system({.input = &input});
    REQUIRE(sys->load(kMover, "mover").has_value());
    input.handle_event({.type = platform::EventType::KeyDown, .key_name = "w"});
    REQUIRE(sys->update(world, 0.5f).has_value());
    CHECK(world.raw().lookup("a").get<ecs::Transform>().position[0] == Approx(0.5f));
    CHECK(world.raw().lookup("b").get<ecs::Transform>().position[0] == Approx(0.5f));
    CHECK(sys->take_hud_commands().size() == 1u);

    REQUIRE(sys->load("return { update = function(yr, batch, state) state.steps += 10 end }", "v2").has_value());
    REQUIRE(sys->update(world, 0.5f).has_value());
    CHECK(*sys->state_json() == R"({"steps":11})");

    // A broken edit keeps the running code.
    CHECK_FALSE(sys->load("return {", "bad").has_value());
    CHECK_FALSE(sys->load("return 1", "bad").has_value());
    REQUIRE(sys->update(world, 0.5f).has_value());
    CHECK(*sys->state_json() == R"({"steps":21})");

    // Functions in state are not serializable: the swap is refused.
    REQUIRE(sys->load("return { update = function(yr, b, state) state.f = print end }", "v3").has_value());
    REQUIRE(sys->update(world, 0.5f).has_value());
    CHECK_FALSE(sys->load("return { update = function() end }", "v4").has_value());
}

TEST_CASE("Luau: sandbox denies host access and caps time / memory", "[luau]") {
    ecs::World world;
    auto sys = make_system({}, {.memory_limit_bytes = 4u * 1024u * 1024u, .time_limit_ms = 20.0f});
    for (const char* body : {"assert(os == nil and io == nil and require == nil)", "math.floor = nil"}) {
        const std::string src = std::string("return { update = function() ") + body + " end }";
        REQUIRE(sys->load(src, "s").has_value());
        CHECK(sys->update(world, 0.1f).has_value() == std::string(body).starts_with("assert"));
    }
    auto loop = make_system({}, {.time_limit_ms = 20.0f});
    REQUIRE(loop->load("return { update = function() while true do end end }", "loop").has_value());
    CHECK_FALSE(loop->update(world, 0.1f).has_value());
    auto hog = make_system({}, {.memory_limit_bytes = 4u * 1024u * 1024u, .time_limit_ms = 2000.0f});
    REQUIRE(hog->load("return { update = function() local t = {} while true do t[#t+1] = string.rep('x', 1024) .. #t end end }",
                      "hog").has_value());
    CHECK_FALSE(hog->update(world, 0.1f).has_value());
}

TEST_CASE("Luau: batch boundary cost vs one call per entity (10k entities)", "[luau][bench]") {
    ecs::World world;
    std::string names = "local names = {}\nfor i = 0, 9999 do names[#names+1] = 'e' .. i end\n";
    for (int i = 0; i < 10000; ++i) {
        world.raw().entity(("e" + std::to_string(i)).c_str()).set<ecs::Transform>({});
    }
    auto sys = make_system({}, {.time_limit_ms = 2000.0f});
    REQUIRE(sys->load(names + R"(
return { entities = names, update = function(yr, batch, state, dt)
  local p = batch.pos
  for i = 0, batch.n - 1 do buffer.writef32(p, i * 12, buffer.readf32(p, i * 12) + dt) end
end })", "batch").has_value());
    const auto ms = [&] {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) REQUIRE(sys->update(world, 0.01f).has_value());
        return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20.0;
    }();
    std::printf("[luau] 10k entity batch update: %.3f ms\n", ms);
    CHECK(world.raw().lookup("e9999").get<ecs::Transform>().position[0] == Approx(0.2f).margin(1e-4));
}

TEST_CASE("Luau: saving the script file hot-swaps it and keeps state", "[luau]") {
    ecs::World world;
    const auto path = std::filesystem::temp_directory_path() / "yr_luau_reload_test.luau";
    const auto write = [&](const char* text) { std::ofstream(path, std::ios::trunc) << text; };
    write("return { init = function(s) s.n = 1 end, update = function(yr, b, s) s.n += 1 end }");
    auto sys = make_system();
    REQUIRE(sys->load_file(path).has_value());
    CHECK_FALSE(*sys->reload_if_changed());
    REQUIRE(sys->update(world, 0.1f).has_value());
    write("return { update = function(yr, b, s) s.n += 100 end }");
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(2));
    CHECK(*sys->reload_if_changed());
    REQUIRE(sys->update(world, 0.1f).has_value());
    CHECK(*sys->state_json() == R"({"n":102})");
    std::filesystem::remove(path);
}

TEST_CASE("Luau: a saved state calls restored instead of init", "[luau][g1_5]") {
    ecs::World world;
    constexpr const char* kScript = R"(return {
      init = function(s) s.n = 1; s.how = "init" end,
      restored = function(s) s.how = "restored" end,
      update = function(yr, b, s) s.n += 1 end })";
    auto first = make_system();
    REQUIRE(first->load(kScript, "a").has_value());
    REQUIRE(first->update(world, 0.1f).has_value());
    const std::string saved = *first->state_json();

    auto second = make_system();
    REQUIRE(second->restore_state(saved).has_value());
    REQUIRE(second->load(kScript, "a").has_value());
    REQUIRE(second->update(world, 0.1f).has_value());
    const std::string after = *second->state_json();
    CHECK(after.find("\"n\":3") != std::string::npos);
    CHECK(after.find("restored") != std::string::npos);

    auto bad = make_system();
    CHECK_FALSE(bad->restore_state("{ not json").has_value());
}
