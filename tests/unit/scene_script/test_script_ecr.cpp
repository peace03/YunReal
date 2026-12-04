// ECR-03 (ctx component/audio/HUD/mouse-lock API), ECR-06 (relative mouse dx/dy) and ECR-08
// (hot-reload of entries that import a changed shared module).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

struct TempDir {
    std::filesystem::path dir;
    explicit TempDir(std::string_view suffix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_script_ecr_" + std::string(suffix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Writes `content`; `bump` pushes the mtime forward so the polling watcher sees the edit.
void write_file(const std::filesystem::path& path, std::string_view content, bool bump = false) {
    std::error_code ec;
    const bool existed = std::filesystem::exists(path, ec);
    const auto old_time = existed ? std::filesystem::last_write_time(path, ec)
                                  : std::filesystem::file_time_type{};
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        REQUIRE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
    if (bump && existed) {
        std::filesystem::last_write_time(path, old_time + std::chrono::seconds(2), ec);
    }
}

std::filesystem::path find_sdk_ts_dir() {
    std::filesystem::path dir = std::filesystem::current_path();
    std::error_code ec;
    for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
        const auto candidate = dir / "sdk" / "ts";
        if (std::filesystem::is_regular_file(candidate / "node_modules" / ".bin" / "tsc.cmd", ec)) {
            return candidate;
        }
        if (dir.parent_path() == dir) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

std::unique_ptr<yr::script::IScriptEngine> make_engine(bool hot_reload = false) {
    const auto sdk_dir = find_sdk_ts_dir();
    REQUIRE(!sdk_dir.empty());
    auto engine = yr::script::create_quickjs_script_engine(
        yr::script::ScriptEngineDesc{.ts_sdk_dir = sdk_dir, .enable_hot_reload = hot_reload});
    REQUIRE(engine.has_value());
    return std::move(*engine);
}

} // namespace

TEST_CASE("Script: ctx component setters write only the script's own entity",
          "[script][ecr03]") {
    TempDir tmp("components");
    auto engine = make_engine();
    const auto ts = tmp.dir / "controls.ts";
    write_file(ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.setVisible(false);
    ctx.setCameraFov(500);
    ctx.setLight({ color: [1, 0, 0], intensity: 42, radius: 3 });
    ctx.setParticleEnabled(false);
    let rejected = 0;
    try { ctx.setLight({ intensity: -1 }); } catch (e) { rejected += 1; }
    try { ctx.setLight({ color: [NaN, 0, 0] }); } catch (e) { rejected += 1; }
    try { ctx.setCameraFov(Infinity); } catch (e) { rejected += 1; }
    // Finite doubles that overflow f32 to Inf are rejected too.
    try { ctx.setCameraFov(1e308); } catch (e) { rejected += 1; }
    try { ctx.setLight({ intensity: 1e300 }); } catch (e) { rejected += 1; }
    try { ctx.setLight({ color: [1e39, 0, 0] }); } catch (e) { rejected += 1; }
    try { (globalThis as any).__yr_set_visible(ctx.props.other, false); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.position[0] = rejected;
    ctx.setTransform(tr);
}
)");
    const auto sun_ts = tmp.dir / "sun.ts";
    write_file(sun_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.setLight({ intensity: 5, radius: 99 });
    ctx.setVisible(false); // no MeshRenderer: ignored
}
)");

    yr::ecs::World world;
    flecs::entity other = world.create_entity("other");
    other.set<yr::ecs::Transform>({});
    other.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});

    flecs::entity e = world.create_entity("controlled");
    e.set<yr::ecs::Transform>({});
    e.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});
    e.set<yr::ecs::Camera>({});
    e.set<yr::ecs::PointLight>({});
    e.set<yr::ecs::ParticleEmitter>({});

    flecs::entity sun = world.create_entity("sun");
    sun.set<yr::ecs::Transform>({});
    sun.set<yr::ecs::DirectionalLight>({});

    REQUIRE(engine->attach_entity_script(world, e, ts,
                                         "{\"other\":" + std::to_string(other.id()) + "}")
                .has_value());
    REQUIRE(engine->attach_entity_script(world, sun, sun_ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());

    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(7.0f)); // all 7 rejected
    CHECK_FALSE(e.get<yr::ecs::MeshRenderer>().visible);
    CHECK(other.get<yr::ecs::MeshRenderer>().visible); // cross-entity write refused
    CHECK(e.get<yr::ecs::Camera>().fov_deg == Catch::Approx(179.0f));
    const auto& pl = e.get<yr::ecs::PointLight>();
    CHECK(pl.color[0] == Catch::Approx(1.0f));
    CHECK(pl.color[1] == Catch::Approx(0.0f));
    CHECK(pl.intensity_lumens == Catch::Approx(42.0f));
    CHECK(pl.radius == Catch::Approx(3.0f));
    CHECK_FALSE(e.get<yr::ecs::ParticleEmitter>().enabled);
    CHECK(sun.get<yr::ecs::DirectionalLight>().intensity_lux == Catch::Approx(5.0f));
    CHECK(sun.get<yr::ecs::DirectionalLight>().color[1] == Catch::Approx(0.96f)); // untouched
}

TEST_CASE("Script: ctx.setWind updates only the script's own WindSettings", "[script][ecr][wind]") {
    TempDir tmp("wind");
    auto engine = make_engine();
    const auto ts = tmp.dir / "wind.ts";
    write_file(ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.setWind({ direction: [3e30, 4e30], strength: 1e9, gust: 1e30 }); // huge but finite: clamped
    let rejected = 0;
    try { ctx.setWind({ direction: [0, 0] }); } catch (e) { rejected += 1; }
    try { ctx.setWind({ strength: -1 }); } catch (e) { rejected += 1; }
    try { ctx.setWind({ gust: NaN }); } catch (e) { rejected += 1; }
    try { ctx.setWind({ direction: [Infinity, 0] }); } catch (e) { rejected += 1; }
    try { (globalThis as any).__yr_set_wind(ctx.props.other, { strength: 9 }); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.position[0] = rejected;
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity other = world.create_entity("other_wind");
    other.set<yr::ecs::WindSettings>({});
    flecs::entity e = world.create_entity("weather");
    e.set<yr::ecs::Transform>({});
    e.set<yr::ecs::WindSettings>({});
    REQUIRE(engine->attach_entity_script(world, e, ts, "{\"other\":" + std::to_string(other.id()) + "}")
                .has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(5.0f));
    const auto& w = e.get<yr::ecs::WindSettings>();
    CHECK(w.direction[0] == Catch::Approx(0.6f));
    CHECK(w.direction[1] == Catch::Approx(0.8f));
    CHECK(w.strength == Catch::Approx(100.0f));
    CHECK(w.gust_strength == Catch::Approx(100.0f));
    CHECK(w.turbulence_scale_m == Catch::Approx(24.0f)); // untouched
    CHECK(other.get<yr::ecs::WindSettings>().strength == Catch::Approx(1.0f)); // cross-entity write refused
}

TEST_CASE("Script: ctx.setWind on an entity without WindSettings warns once", "[script][ecr][wind]") {
    TempDir tmp("wind_missing");
    auto engine = make_engine();
    const auto ts = tmp.dir / "calm.ts";
    write_file(ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    ctx.setWind({ strength: 0 });
}
)");
    /// Captures log lines; the sink leaves the global logger even when a REQUIRE throws.
    struct LogCapture {
        std::vector<std::string> lines;
        std::shared_ptr<spdlog::logger> logger = yr::get_logger();
        std::shared_ptr<spdlog::sinks::callback_sink_st> sink = std::make_shared<spdlog::sinks::callback_sink_st>(
            [this](const spdlog::details::log_msg& msg) { lines.emplace_back(msg.payload.data(), msg.payload.size()); });
        LogCapture() { logger->sinks().push_back(sink); }
        ~LogCapture() { std::erase(logger->sinks(), sink); }
        LogCapture(const LogCapture&) = delete;
        LogCapture& operator=(const LogCapture&) = delete;
    } log;
    yr::ecs::World world;
    flecs::entity wind = world.create_entity("wind"); // the script on the wind entity: a normal call
    wind.set<yr::ecs::Transform>({});
    wind.set<yr::ecs::WindSettings>({});
    flecs::entity cam = world.create_entity("cam"); // the same script on a camera: ignored
    cam.set<yr::ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, wind, ts).has_value());
    REQUIRE(engine->attach_entity_script(world, cam, ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    const auto count = [&](std::string_view text) {
        return std::ranges::count_if(log.lines, [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    CHECK(count("ctx.setWind ignored: entity 'cam' has no WindSettings") == 1);
    CHECK(count("ctx.setWind ignored") == 1); // the normal call on 'wind' never warns
    CHECK(wind.get<yr::ecs::WindSettings>().strength == 0.0f);
}

TEST_CASE("Script: playSound / setAudioPlaying / HUD / mouse lock queue host requests",
          "[script][ecr03][ecr06]") {
    TempDir tmp("queues");
    auto engine = make_engine();
    const auto ts = tmp.dir / "requests.ts";
    write_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    ctx.playSound("sfx/hit.wav", { volume: 0.5, pitch: 2 });
    ctx.playSound("tone:440");
    ctx.setAudioPlaying(false);
    ctx.setMouseLocked(true);
    ctx.hudText("score", "10", 5, 6, { size: 20, color: [1, 0, 0, 1] });
    ctx.hudClear("score");
    ctx.hudClear();
    let rejected = 0;
    try { ctx.playSound("x.wav", { pitch: 0 }); } catch (e) { rejected += 1; }
    try { ctx.hudText("bad", "t", NaN, 0); } catch (e) { rejected += 1; }
    try { ctx.hudText("big", "t", 1e300, 0); } catch (e) { rejected += 1; }
    try { ctx.playSound("x.wav", { volume: 1e300 }); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.position[0] = rejected;
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity e = world.create_entity("speaker");
    e.set<yr::ecs::Transform>({});
    e.set<yr::ecs::AudioSource>({.clip = "tone:220"});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());

    CHECK_FALSE(engine->take_mouse_lock_request().has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(4.0f));

    const auto audio = engine->take_audio_requests();
    REQUIRE(audio.size() == 3u);
    using Kind = yr::script::ScriptAudioRequest::Kind;
    CHECK(audio[0].kind == Kind::PlayOneShot);
    CHECK(audio[0].entity_id == e.id());
    CHECK(audio[0].clip == "sfx/hit.wav");
    CHECK(audio[0].volume == Catch::Approx(0.5f));
    CHECK(audio[0].pitch == Catch::Approx(2.0f));
    CHECK(audio[1].clip == "tone:440");
    CHECK(audio[1].volume == Catch::Approx(1.0f));
    CHECK(audio[2].kind == Kind::SetPlaying);
    CHECK_FALSE(audio[2].playing);
    CHECK(engine->take_audio_requests().empty()); // drained

    const auto hud = engine->take_hud_commands();
    REQUIRE(hud.size() == 3u);
    CHECK(hud[0].id == "score");
    CHECK(hud[0].text == "10");
    CHECK(hud[0].x == Catch::Approx(5.0f));
    CHECK(hud[0].y == Catch::Approx(6.0f));
    CHECK(hud[0].size == Catch::Approx(20.0f));
    CHECK(hud[0].color[1] == Catch::Approx(0.0f));
    CHECK((hud[1].remove && hud[1].id == "score"));
    CHECK(hud[2].clear_all);
    CHECK(engine->take_hud_commands().empty());

    const auto lock = engine->take_mouse_lock_request();
    REQUIRE(lock.has_value());
    CHECK(*lock);
    CHECK_FALSE(engine->take_mouse_lock_request().has_value());
}

TEST_CASE("Script: getMouse dx/dy accumulate between steps and are consumed once",
          "[script][input][ecr06]") {
    TempDir tmp("mouse_delta");
    auto engine = make_engine();
    const auto ts = tmp.dir / "look.ts";
    write_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    const m = ctx.getMouse();
    const tr = ctx.getTransform();
    tr.position[0] = m.dx;
    tr.position[1] = m.dy;
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity e = world.create_entity("look");
    e.set<yr::ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());

    engine->set_mouse_state({.x = 10.0f, .dx = 3.0f, .dy = -1.0f});
    engine->set_mouse_state({.x = 12.0f, .dx = 2.0f, .dy = 0.5f});
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(5.0f));
    CHECK(e.get<yr::ecs::Transform>().position[1] == Catch::Approx(-0.5f));

    REQUIRE(engine->step_update(world, 0.016f).has_value()); // consumed by the previous update
    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(0.0f));
    CHECK(e.get<yr::ecs::Transform>().position[1] == Catch::Approx(0.0f));
}

TEST_CASE("Script: editing a shared module hot-reloads every entry importing it",
          "[script][hotreload][ecr08]") {
    TempDir tmp("deps");
    auto engine = make_engine(true);
    const auto shared = tmp.dir / "lib" / "shared.ts";
    std::filesystem::create_directories(shared.parent_path());
    write_file(shared, "export function value(): number { return 1; }\n");
    const auto entry_src = [](std::string_view axis) {
        return std::string(R"(
import { value } from "./lib/shared";
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[)") + std::string(axis) + R"(] = value();
    ctx.setTransform(tr);
}
)";
    };
    const auto a_ts = tmp.dir / "a.ts";
    const auto b_ts = tmp.dir / "b.ts";
    write_file(a_ts, entry_src("0"));
    write_file(b_ts, entry_src("1"));

    yr::ecs::World world;
    flecs::entity a = world.create_entity("a");
    a.set<yr::ecs::Transform>({});
    flecs::entity b = world.create_entity("b");
    b.set<yr::ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, a, a_ts).has_value());
    REQUIRE(engine->attach_entity_script(world, b, b_ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(a.get<yr::ecs::Transform>().position[0] == Catch::Approx(1.0f));
    CHECK(b.get<yr::ecs::Transform>().position[1] == Catch::Approx(1.0f));

    // Shared module edit: both entries re-bundled, each exactly once.
    write_file(shared, "export function value(): number { return 2; }\n", true);
    auto reloads = engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    REQUIRE(reloads->size() == 2u);
    for (const auto& r : *reloads) {
        CHECK(r.diagnostics.empty());
    }
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(a.get<yr::ecs::Transform>().position[0] == Catch::Approx(2.0f));
    CHECK(b.get<yr::ecs::Transform>().position[1] == Catch::Approx(2.0f));

    // A broken shared edit keeps the previous modules and their dependency lists.
    write_file(shared, "export function value(: number { broken", true);
    reloads = engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    CHECK(reloads->size() == 2u);
    (void)engine->poll_diagnostics();
    write_file(shared, "export function value(): number { return 3; }\n", true);
    reloads = engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    CHECK(reloads->size() == 2u);

    // `a` drops the import: later shared edits only reload `b`.
    write_file(a_ts, R"(
export function onUpdate(ctx: any, dt: number): void {
    const tr = ctx.getTransform();
    tr.position[0] = 7;
    ctx.setTransform(tr);
}
)", true);
    reloads = engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    REQUIRE(reloads->size() == 1u);
    write_file(shared, "export function value(): number { return 4; }\n", true);
    reloads = engine->hot_reload_if_changed(world);
    REQUIRE(reloads.has_value());
    REQUIRE(reloads->size() == 1u);
    CHECK((*reloads)[0].module_path.ends_with("b.ts"));
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(a.get<yr::ecs::Transform>().position[0] == Catch::Approx(7.0f));
    CHECK(b.get<yr::ecs::Transform>().position[1] == Catch::Approx(4.0f));
}

TEST_CASE("Script: ctx.audio.setParameter queues validated mixer parameters", "[script][audio][g10]") {
    TempDir tmp("audio_param");
    auto engine = make_engine();
    const auto ts = tmp.dir / "weather.ts";
    write_file(ts, R"(
import type { ScriptContext } from "./yunreal";
export function onUpdate(ctx: ScriptContext, dt: number): void {
    ctx.audio.setParameter("rain", 0.8);
    let rejected = 0;
    try { ctx.audio.setParameter("rain", NaN); } catch (e) { rejected += 1; }
    try { ctx.audio.setParameter("", 1); } catch (e) { rejected += 1; }
    const tr = ctx.getTransform();
    tr.position[0] = rejected;
    ctx.setTransform(tr);
}
)");
    yr::ecs::World world;
    flecs::entity e = world.create_entity("weather");
    e.set<yr::ecs::Transform>({});
    REQUIRE(engine->attach_entity_script(world, e, ts).has_value());
    REQUIRE(engine->step_update(world, 0.016f).has_value());
    CHECK(e.get<yr::ecs::Transform>().position[0] == Catch::Approx(2.0f));

    const auto audio = engine->take_audio_requests();
    REQUIRE(audio.size() == 1u);
    CHECK(audio[0].kind == yr::script::ScriptAudioRequest::Kind::SetParameter);
    CHECK(audio[0].clip == "rain");
    CHECK(audio[0].volume == Catch::Approx(0.8f));
}
