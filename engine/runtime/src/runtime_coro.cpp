// Item 221 (Phase F2-a): the game-thread coroutine scheduler of the runtime (yr_coro). Created by the
// first coro.* call, ticked once per simulation step (sim.step / game loop; paused steps tick with
// time scale 0 so frame waits still advance and game-time waits hold), destroyed with the runtime
// before the characters it may drive. MCP: coro.status, coro.cancel, coro.bench (tick cost of N
// processes on a private scheduler) and coro.demo, a minimal dialogue cutscene: delay -> for each
// line an async clip load on a worker thread, facial.play, a latent wait raced against a timeout,
// a hold -> end. Cancelling it (coro.cancel, or the character entity going away) unwinds its frame.

#include "runtime_internal.hpp"

#include "yunreal/coro/scheduler.hpp"
#include "yunreal/core/jobs.hpp"
#include "yunreal/facial/facial_clip.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <optional>

namespace yr::runtime {

namespace coro_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct Event {
    u64 frame = 0;
    f64 time = 0.0;
    std::string process;
    std::string text;
};

struct Process {
    u64 id = 0;
    std::string name;
    std::string wait;
    u32 resumes = 0;
    f64 age_s = 0.0;
};

struct Status {
    bool active = false;
    coro::SchedulerStats stats;
    std::vector<Process> processes;
    std::vector<Event> events;
};

struct CancelParams {
    std::optional<u64> id;
    std::string name;
    bool all = false;
};

struct BenchParams {
    u32 count = 1000;
    u32 frames = 240;
    std::string kind = "frame"; ///< frame (every process resumes each tick) | idle (all wait 1 h)
};

struct BenchResult {
    u32 count = 0;
    u32 frames = 0;
    std::string kind;
    f64 spawn_ms = 0.0;
    f64 tick_p50_ms = 0.0;
    f64 tick_p99_ms = 0.0;
    f64 tick_max_ms = 0.0;
    f64 ns_per_resume = 0.0;
};

struct DemoLine {
    std::string clip;
    f32 hold_s = 0.3f;
};

struct DemoParams {
    std::string name = "dialogue";
    std::string entity;
    std::vector<DemoLine> lines;
    f32 delay_s = 0.5f;
    f32 timeout_s = 15.0f;
};

[[nodiscard]] const char* wait_name(coro::WaitKind k) {
    static constexpr const char* kNames[] = {"running", "ready", "frame", "time", "until", "async", "join"};
    return kNames[static_cast<u32>(k)];
}

} // namespace coro_json

struct EngineRuntime::Impl::CoroRuntime {
    JobSystem jobs{1};
    coro::Scheduler sched{&jobs}; // destroyed first: async jobs only touch their shared state
    std::deque<coro_json::Event> events;
    f32 time_scale_override = -1.0f; ///< >= 0 when overridden via inspector.set

    void log(const std::string& process, std::string text) {
        events.push_back({sched.frame(), sched.time(), process, std::move(text)});
        while (events.size() > 128) events.pop_front();
    }

    struct Unwind {
        CoroRuntime* rt;
        std::string tag;
        bool done = false;
        ~Unwind() {
            if (!done) rt->log(tag, "unwound (cancelled)");
        }
    };

    static coro::Task<> line_done(Impl* impl, std::string entity) {
        co_await coro::until([impl, entity] { return !impl->facial_layer_playing(entity, "speech"); });
    }
    static coro::Task<> timeout(f64 s) { co_await coro::seconds(s); }

    static coro::Task<> dialogue(Impl* impl, CoroRuntime* rt, coro_json::DemoParams p, std::vector<std::filesystem::path> clips) {
        Unwind guard{rt, p.name};
        rt->log(p.name, "start");
        co_await coro::seconds(p.delay_s);
        for (usize i = 0; i < clips.size(); ++i) {
            const std::string line = "line " + std::to_string(i);
            const auto t0 = std::chrono::steady_clock::now();
            auto clip = co_await coro::async([path = clips[i]] { return facial::load_clip(path); });
            const f64 load_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (!clip) {
                rt->log(p.name, line + " load failed: " + describe(clip.error()));
                continue;
            }
            auto shared = std::make_shared<const facial::FacialClip>(std::move(*clip));
            const auto played = impl->facial_play_clip(p.entity, shared, "speech", 0.08f, 0.12f);
            rt->log(p.name, line + " play " + shared->name + " (" + std::to_string(shared->duration_s) + " s, async load " +
                                std::to_string(load_ms) + " ms" + (played ? "" : ", no character: " + describe(played.error())) +
                                ")");
            // Latent action: the clip's own end (the player reports it) or the clip length + 0.25 s of
            // game time (paused rendering), whichever first; the timeout bounds a stuck line.
            const i32 w = co_await coro::race(line_done(impl, p.entity), timeout(shared->duration_s + 0.25), timeout(p.timeout_s));
            rt->log(p.name, line + (w == 0 ? " finished" : w == 1 ? " clip time elapsed" : " timeout"));
            co_await coro::seconds(p.lines[i].hold_s);
        }
        co_await coro::next_frame();
        guard.done = true;
        rt->log(p.name, "end");
    }

    static coro::Task<> bench_frame(u32 frames) {
        for (u32 f = 0; f < frames; ++f) co_await coro::next_frame();
    }
    static coro::Task<> bench_idle() { co_await coro::seconds(3600.0); }
};

void EngineRuntime::Impl::CoroRuntimeDeleter::operator()(CoroRuntime* p) const noexcept { delete p; }

coro::Scheduler& EngineRuntime::Impl::coro_scheduler() {
    if (!coro_rt) coro_rt.reset(new CoroRuntime());
    return coro_rt->sched;
}

void EngineRuntime::Impl::tick_coro(f32 unscaled_dt, f32 time_scale) {
    if (!coro_rt) return;
    const f32 effective =
        (coro_rt->time_scale_override >= 0.0f) ? coro_rt->time_scale_override : (std::max)(0.0f, time_scale);
    coro_rt->sched.set_time_scale(effective);
    coro_rt->sched.tick(unscaled_dt);
}

bool EngineRuntime::Impl::coro_inspector_snapshot(u64& frame, f64& time_s, f32& time_scale, u32& live,
                                                  u64& spawned, u64& finished, u64& cancelled,
                                                  u32& resumes_last, f64& last_ms, f64& max_ms) const noexcept {
    if (!coro_rt) {
        frame = 0;
        time_s = 0.0;
        time_scale = 1.0f;
        live = 0;
        spawned = 0;
        finished = 0;
        cancelled = 0;
        resumes_last = 0;
        last_ms = 0.0;
        max_ms = 0.0;
        return false;
    }
    const coro::SchedulerStats s = coro_rt->sched.stats();
    frame = s.frame;
    time_s = s.time;
    time_scale = (coro_rt->time_scale_override >= 0.0f) ? coro_rt->time_scale_override : coro_rt->sched.time_scale();
    live = s.alive;
    spawned = s.spawned;
    finished = s.finished;
    cancelled = s.cancelled;
    resumes_last = s.resumes_last_tick;
    last_ms = s.tick_ms_last;
    max_ms = s.tick_ms_max;
    return true;
}

Result<f32> EngineRuntime::Impl::coro_inspector_set_time_scale(f32 scale) {
    if (!std::isfinite(scale) || scale < 0.0f || scale > 10.0f) {
        return make_error(ErrorCode::InvalidArgument, "coro time_scale must be in [0, 10].");
    }
    if (!coro_rt) coro_rt.reset(new CoroRuntime());
    const f32 old = (coro_rt->time_scale_override >= 0.0f) ? coro_rt->time_scale_override : coro_rt->sched.time_scale();
    coro_rt->time_scale_override = scale;
    coro_rt->sched.set_time_scale(scale);
    return old;
}

void EngineRuntime::Impl::coro_inspector_cancel_all() {
    if (coro_rt) {
        coro_rt->sched.cancel_all();
    }
}

namespace {

template <typename T>
[[nodiscard]] Result<T> parse_coro(std::string_view params, const char* tool) {
    T p{};
    const std::string text(params.empty() ? std::string_view("{}") : params);
    if (glz::read<coro_json::kLenient>(p, text)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + tool + " parameters.");
    }
    return p;
}

template <typename T>
[[nodiscard]] Result<std::string> write_coro(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::ParseError, "Failed to serialize coro result.");
    return out;
}

} // namespace

void EngineRuntime::Impl::register_coro_tools(ai_bridge::IMcpToolRegistry& registry) {
    const auto status = [this]() -> Result<std::string> {
        coro_json::Status st;
        if (coro_rt) {
            st.active = true;
            st.stats = coro_rt->sched.stats();
            for (const auto& p : coro_rt->sched.processes()) {
                st.processes.push_back({p.id, p.name, coro_json::wait_name(p.wait), p.resumes, p.age_s});
            }
            st.events.assign(coro_rt->events.begin(), coro_rt->events.end());
        }
        return write_coro(st);
    };
    registry.register_tool(
        {.name = "coro.status",
         .description = "Item 221 game-thread coroutine scheduler: frame / game time, live processes and what each waits "
                        "on (frame, time, until, async, join), tick cost (last / max ms), counters and the recent event "
                        "log of the demo cutscene. Inactive until the first coro.demo.",
         .input_schema_json = R"({"type":"object","properties":{}})"},
        [status](std::string_view) { return status(); });

    registry.register_tool(
        {.name = "coro.cancel",
         .description = "Item 221 cancels coroutine processes by id, by name or all: their frames are destroyed at once "
                        "(locals unwind, children of when_all / race go with them, late async results are dropped).",
         .input_schema_json = R"({"type":"object","properties":{"id":{"type":"integer"},"name":{"type":"string"},"all":{"type":"boolean","default":false}}})"},
        [this, status](std::string_view params) -> Result<std::string> {
            auto p = parse_coro<coro_json::CancelParams>(params, "coro.cancel");
            if (!p) return std::unexpected(p.error());
            if (coro_rt) {
                if (p->all) coro_rt->sched.cancel_all();
                if (p->id) (void)coro_rt->sched.cancel(*p->id);
                if (!p->name.empty()) {
                    for (const auto& info : coro_rt->sched.processes()) {
                        if (info.name == p->name) (void)coro_rt->sched.cancel(info.id);
                    }
                }
            }
            return status();
        });

    registry.register_tool(
        {.name = "coro.bench",
         .description = "Item 221 measures the scheduler tick on a private scheduler (the live one is untouched): count "
                        "processes that each resume every tick (kind frame) or all wait (kind idle), frames ticks. "
                        "Returns spawn ms, tick p50 / p99 / max ms and ns per resume.",
         .input_schema_json =
             R"({"type":"object","properties":{"count":{"type":"integer","minimum":1,"maximum":100000,"default":1000},"frames":{"type":"integer","minimum":10,"maximum":10000,"default":240},"kind":{"type":"string","enum":["frame","idle"],"default":"frame"}}})"},
        [](std::string_view params) -> Result<std::string> {
            auto p = parse_coro<coro_json::BenchParams>(params, "coro.bench");
            if (!p) return std::unexpected(p.error());
            const u32 count = std::clamp(p->count, 1u, 100000u);
            const u32 frames = std::clamp(p->frames, 10u, 10000u);
            if (p->kind != "frame" && p->kind != "idle") return make_error(ErrorCode::InvalidArgument, "kind must be frame | idle.");
            coro::Scheduler s;
            using Clock = std::chrono::steady_clock;
            const auto t0 = Clock::now();
            for (u32 i = 0; i < count; ++i) {
                (void)s.spawn(p->kind == "frame" ? CoroRuntime::bench_frame(frames + 1) : CoroRuntime::bench_idle());
            }
            coro_json::BenchResult r{.count = count, .frames = frames, .kind = p->kind,
                                     .spawn_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count()};
            std::vector<f64> ms(frames);
            u64 resumes = 0;
            for (u32 f = 0; f < frames; ++f) {
                const auto a = Clock::now();
                s.tick(1.0f / 60.0f);
                ms[f] = std::chrono::duration<f64, std::milli>(Clock::now() - a).count();
                resumes += s.stats().resumes_last_tick;
            }
            std::ranges::sort(ms);
            r.tick_p50_ms = ms[ms.size() / 2];
            r.tick_p99_ms = ms[(ms.size() * 99) / 100];
            r.tick_max_ms = ms.back();
            f64 total = 0.0;
            for (const f64 v : ms) total += v;
            r.ns_per_resume = resumes == 0 ? 0.0 : total * 1e6 / static_cast<f64>(resumes);
            return write_coro(r);
        });

    registry.register_tool(
        {.name = "coro.demo",
         .description = "Item 221 minimal co_await dialogue cutscene on the live scheduler: waits delay_s of game time, "
                        "then per line loads the *.yfacial.json clip on a worker thread, plays it on the character's "
                        "speech layer and waits for its end raced against timeout_s, holds hold_s, and ends. It stops "
                        "(frame unwound) when the character entity goes away or on coro.cancel. Advance with sim.step; "
                        "coro.status shows the event log.",
         .input_schema_json =
             R"({"type":"object","properties":{"name":{"type":"string","default":"dialogue"},"entity":{"type":"string"},"lines":{"type":"array","items":{"type":"object","properties":{"clip":{"type":"string"},"hold_s":{"type":"number","minimum":0,"default":0.3}},"required":["clip"]}},"delay_s":{"type":"number","minimum":0,"default":0.5},"timeout_s":{"type":"number","minimum":0.1,"default":15}},"required":["lines"]})"},
        [this, status](std::string_view params) -> Result<std::string> {
            auto p = parse_coro<coro_json::DemoParams>(params, "coro.demo");
            if (!p) return std::unexpected(p.error());
            if (p->lines.empty() || p->lines.size() > 64) return make_error(ErrorCode::InvalidArgument, "lines must hold 1..64 entries.");
            if (!std::isfinite(p->delay_s) || !std::isfinite(p->timeout_s) || p->delay_s < 0.0f || p->timeout_s < 0.1f) {
                return make_error(ErrorCode::InvalidArgument, "delay_s / timeout_s out of range.");
            }
            std::vector<std::filesystem::path> clips;
            for (auto& l : p->lines) {
                if (!std::isfinite(l.hold_s) || l.hold_s < 0.0f) return make_error(ErrorCode::InvalidArgument, "hold_s must be >= 0.");
                auto path = f2a_tool_path(l.clip);
                if (!path) return std::unexpected(path.error());
                clips.push_back(*path);
            }
            if (!coro_rt) coro_rt.reset(new CoroRuntime());
            coro::SpawnOptions o{.name = p->name};
            if (!p->entity.empty()) {
                const flecs::entity e = world.raw().lookup(p->entity.c_str());
                if (!e.is_valid()) return make_error(ErrorCode::NotFound, "Entity not found.", p->entity);
                o.alive = [w = &world.raw(), id = e.id()] { return flecs::entity(*w, id).is_alive(); };
            }
            const coro::ProcessId id = coro_rt->sched.spawn(CoroRuntime::dialogue(this, coro_rt.get(), *p, std::move(clips)), std::move(o));
            auto st = status();
            if (!st) return st;
            return "{\"id\":" + std::to_string(id) + ",\"status\":" + *st + "}";
        });
}

} // namespace yr::runtime
