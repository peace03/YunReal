// Item 221 (Phase F2-a): ctx.coro latent waits (Promises resolved once per step_update).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct CoroTempDir {
    std::filesystem::path dir;
    CoroTempDir() {
        dir = std::filesystem::temp_directory_path() /
              ("yr_script_coro_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
    }
    ~CoroTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::filesystem::path coro_sdk_dir() {
    std::filesystem::path dir = std::filesystem::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / "sdk" / "ts";
        if (std::filesystem::is_regular_file(candidate / "node_modules" / ".bin" / "tsc.cmd", ec) && !ec) return candidate;
        if (dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {};
}

} // namespace

TEST_CASE("ctx.coro: frame / time / until waits resolve in step order and die with the entity", "[script][coro]") {
    CoroTempDir tmp;
    const auto sdk_dir = coro_sdk_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine_res = yr::script::create_quickjs_script_engine(yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir});
    REQUIRE(engine_res.has_value());
    auto& engine = *engine_res;

    // position[0]: steps seen by the cutscene, [1]: phase reached, [2]: frame of the last resume.
    const auto path = tmp.dir / "cutscene.ts";
    {
        std::ofstream out(path, std::ios::binary);
        out << R"(
import type { ScriptContext } from "./yunreal";
let gate = false;
function mark(ctx: ScriptContext, phase: number, frame: number): void {
    const tr = ctx.getTransform();
    tr.position[1] = phase;
    tr.position[2] = frame;
    ctx.setTransform(tr);
}
async function cutscene(ctx: ScriptContext): Promise<void> {
    mark(ctx, 1, await ctx.coro.nextFrame(2));
    mark(ctx, 2, await ctx.coro.wait(0.5));
    mark(ctx, 3, await ctx.coro.until(() => gate));
    mark(ctx, 4, await ctx.coro.wait(100));
}
export function onInit(ctx: ScriptContext): void { void cutscene(ctx); }
export function onUpdate(ctx: ScriptContext, dt: number): void {
    if (ctx.coro.frame() === 6) gate = true;
}
)";
    }
    yr::ecs::World world;
    flecs::entity actor = world.create_entity("cutscene_actor");
    actor.set<yr::ecs::Transform>({});
    REQUIRE(engine->bundle_and_load_module(path, world).has_value());
    REQUIRE(engine->attach_entity_script(world, actor, path).has_value());
    REQUIRE(engine->step_on_init(world).has_value()); // clock frame 0: nextFrame(2) -> frame 2

    const auto phase = [&] { return actor.get<yr::ecs::Transform>().position[1]; };
    const auto frame = [&] { return actor.get<yr::ecs::Transform>().position[2]; };
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 1
    CHECK(phase() == 0.0f);
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 2: resumes, wait(0.5) from t = 0.5
    CHECK(phase() == 1.0f);
    CHECK(frame() == 2.0f);
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 3, t = 0.75
    CHECK(phase() == 1.0f);
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 4, t = 1.0 -> phase 2
    CHECK(phase() == 2.0f);
    CHECK(frame() == 4.0f);
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 5: gate still false
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 6: onUpdate opens the gate after the tick
    CHECK(phase() == 2.0f);
    REQUIRE(engine->step_update(world, 0.25f).has_value()); // frame 7: until resolves
    CHECK(phase() == 3.0f);
    CHECK(frame() == 7.0f);

    // The pending wait(100) is dropped with the script: later steps never touch the entity.
    REQUIRE(engine->detach_entity_script(world, actor).has_value());
    actor.set<yr::ecs::Transform>({});
    for (int i = 0; i < 4; ++i) REQUIRE(engine->step_update(world, 100.0f).has_value());
    CHECK(phase() == 0.0f);
    CHECK(engine->poll_diagnostics().empty());
}
