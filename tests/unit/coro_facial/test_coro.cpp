// Item 221 (Phase F2-a): yr_coro scheduler — latent waits, nesting, cancellation (RAII unwind),
// owner lifetime, async jobs, joins, scheduler destruction, cost.

#include "yunreal/coro/scheduler.hpp"
#include "yunreal/core/jobs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace yr;
using namespace yr::coro;

namespace {

struct Guard {
    int* counter;
    explicit Guard(int* c) : counter(c) {}
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
    ~Guard() { ++*counter; }
};

Task<> wait_frames(std::vector<u64>* log, Scheduler* s, u32 n) {
    for (u32 i = 0; i < n; ++i) {
        co_await next_frame();
        log->push_back(s->frame());
    }
}

Task<int> add_later(int a, int b) {
    co_await next_frame();
    co_return a + b;
}

Task<int> nested_sum(int depth) {
    if (depth == 0) co_return 1;
    const int below = co_await nested_sum(depth - 1);
    co_return below + 1;
}

Task<> outer(int* out) {
    const int v = co_await add_later(2, 3);
    const int d = co_await nested_sum(500); // symmetric transfer: no native stack growth
    *out = v * 10000 + d;
}

Task<> guarded_wait(int* destroyed, int* reached, f64 secs) {
    Guard g(destroyed);
    co_await seconds(secs);
    ++*reached;
}

Task<> child_guarded(int* destroyed) {
    Guard g(destroyed);
    co_await seconds(100.0);
}

Task<> parent_guarded(int* destroyed) {
    Guard g(destroyed);
    co_await child_guarded(destroyed);
}

Task<> stamp_after(f64 secs, std::vector<int>* order, int tag) {
    co_await seconds(secs);
    order->push_back(tag);
}

} // namespace

TEST_CASE("coro: next_frame resumes exactly once per tick", "[coro]") {
    Scheduler s;
    std::vector<u64> log;
    const ProcessId id = s.spawn(wait_frames(&log, &s, 3), {.name = "frames"});
    REQUIRE(id != 0);
    REQUIRE(log.empty()); // spawn runs to the first suspension only
    s.tick(0.016f);
    s.tick(0.016f);
    s.tick(0.016f);
    REQUIRE(log == std::vector<u64>{1, 2, 3});
    REQUIRE_FALSE(s.running(id));
    REQUIRE(s.stats().finished == 1);
}

TEST_CASE("coro: nested tasks return values, deep chains do not overflow", "[coro]") {
    Scheduler s;
    int out = 0;
    s.spawn(outer(&out));
    s.tick(0.016f);
    REQUIRE(out == 5 * 10000 + 501);
    REQUIRE(s.stats().alive == 0);
}

TEST_CASE("coro: time waits follow game time and time_scale", "[coro]") {
    Scheduler s;
    int destroyed = 0, reached = 0;
    s.spawn(guarded_wait(&destroyed, &reached, 0.5));
    for (int i = 0; i < 29; ++i) s.tick(1.0f / 60.0f); // 0.483 s
    REQUIRE(reached == 0);
    s.tick(1.0f / 60.0f);
    s.tick(1.0f / 60.0f); // float sum of 1/60 may land just under 0.5
    REQUIRE(reached == 1);
    REQUIRE(destroyed == 1);

    s.set_time_scale(0.5f);
    s.spawn(guarded_wait(&destroyed, &reached, 0.5));
    for (int i = 0; i < 40; ++i) s.tick(1.0f / 60.0f); // 0.333 game seconds
    REQUIRE(reached == 1);
    for (int i = 0; i < 25; ++i) s.tick(1.0f / 60.0f);
    REQUIRE(reached == 2);

    // Ordering: earlier deadlines first inside one tick.
    std::vector<int> order;
    s.set_time_scale(1.0f);
    s.spawn(stamp_after(0.2, &order, 2));
    s.spawn(stamp_after(0.1, &order, 1));
    s.tick(1.0f);
    REQUIRE(order == std::vector<int>{1, 2});
}

TEST_CASE("coro: cancel destroys every frame of the process (RAII)", "[coro]") {
    Scheduler s;
    int destroyed = 0;
    const ProcessId id = s.spawn(parent_guarded(&destroyed));
    s.tick(0.1f);
    REQUIRE(destroyed == 0);
    REQUIRE(s.cancel(id));
    REQUIRE(destroyed == 2); // child and parent locals both unwound
    REQUIRE_FALSE(s.running(id));
    REQUIRE_FALSE(s.cancel(id)); // stale id
    s.tick(200.0f);              // stale heap entry is ignored
    REQUIRE(destroyed == 2);
    REQUIRE(s.stats().cancelled == 1);
}

TEST_CASE("coro: cancel token and owner lifetime", "[coro]") {
    Scheduler s;
    int destroyed = 0, reached = 0;
    CancelSource src;
    const ProcessId a = s.spawn(guarded_wait(&destroyed, &reached, 10.0), {.name = "tok", .cancel = src.token()});
    auto anchor = std::make_unique<LifetimeAnchor>();
    const ProcessId b = s.spawn(guarded_wait(&destroyed, &reached, 10.0), {.name = "owner", .owner = anchor->ref()});
    bool entity_alive = true;
    const ProcessId c = s.spawn(guarded_wait(&destroyed, &reached, 10.0), {.name = "pred", .alive = [&] { return entity_alive; }});
    s.tick(0.1f);
    REQUIRE((s.running(a) && s.running(b) && s.running(c)));
    src.cancel();
    s.tick(0.1f);
    REQUIRE_FALSE(s.running(a));
    anchor.reset(); // owner destroyed
    s.tick(0.1f);
    REQUIRE_FALSE(s.running(b));
    entity_alive = false;
    s.tick(0.1f);
    REQUIRE_FALSE(s.running(c));
    REQUIRE(destroyed == 3);
    REQUIRE(reached == 0);
    // A dead owner at spawn never starts the coroutine body past construction.
    LifetimeAnchor dead;
    const LifetimeRef r = dead.ref();
    dead.reset();
    REQUIRE(s.spawn(guarded_wait(&destroyed, &reached, 1.0), {.owner = r}) == 0);
}

namespace {
Task<> self_cancel(Scheduler* s, ProcessId* self, int* destroyed, int* after) {
    Guard g(destroyed);
    co_await next_frame();
    s->cancel(*self); // deferred to the end of this resume
    ++*after;
    co_await next_frame();
    ++*after; // never reached
}

Task<> async_load(std::thread::id* worker, std::thread::id* resumed, int* value, std::atomic<int>* calls) {
    const int v = co_await coro::async([worker, calls] {
        *worker = std::this_thread::get_id();
        calls->fetch_add(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return 42;
    });
    *resumed = std::this_thread::get_id();
    *value = v;
}

Task<> slow_async(int* destroyed, std::atomic<int>* finished_jobs) {
    Guard g(destroyed);
    co_await coro::async([finished_jobs] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        finished_jobs->fetch_add(1);
    });
    *destroyed += 100; // never: cancelled before the job ends
}

Task<> tag_after_frames(u32 frames, std::vector<int>* log, int tag) {
    co_await next_frame(frames);
    log->push_back(tag);
}

Task<> join_all(std::vector<int>* log, i32* result) {
    std::vector<Task<>> v;
    v.push_back(tag_after_frames(3, log, 3));
    v.push_back(tag_after_frames(1, log, 1));
    v.push_back(tag_after_frames(2, log, 2));
    *result = co_await when_all(std::move(v));
    log->push_back(99);
}

Task<> dialogue_choice(std::vector<int>* log, i32* winner, int* destroyed) {
    // "wait for input or time out": the timeout (frame 2) beats the input (frame 5)
    auto input = [](std::vector<int>* l, int* d) -> Task<> {
        Guard g(d);
        co_await next_frame(5);
        l->push_back(5);
    };
    *winner = co_await race(input(log, destroyed), tag_after_frames(2, log, 2));
    log->push_back(77);
}
} // namespace

TEST_CASE("coro: cancelling the running process defers to the end of the resume", "[coro]") {
    Scheduler s;
    ProcessId id = 0;
    int destroyed = 0, after = 0;
    id = s.spawn(self_cancel(&s, &id, &destroyed, &after));
    s.tick(0.0f);
    REQUIRE(after == 1);
    REQUIRE(destroyed == 1);
    REQUIRE_FALSE(s.running(id));
}

TEST_CASE("coro: async runs on a worker and resumes on the ticking thread", "[coro]") {
    JobSystem jobs(2);
    Scheduler s(&jobs);
    std::thread::id worker{}, resumed{};
    int value = 0;
    std::atomic<int> calls{0};
    s.spawn(async_load(&worker, &resumed, &value, &calls));
    for (int i = 0; i < 400 && value == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        s.tick(0.016f);
    }
    REQUIRE(value == 42);
    REQUIRE(calls.load() == 1);
    REQUIRE(worker != std::this_thread::get_id());
    REQUIRE(resumed == std::this_thread::get_id());

    // Cancel while the job runs: frame destroyed now, late completion ignored, no use-after-free.
    int destroyed = 0;
    std::atomic<int> finished{0};
    const ProcessId id = s.spawn(slow_async(&destroyed, &finished));
    REQUIRE(s.cancel(id));
    REQUIRE(destroyed == 1);
    for (int i = 0; i < 200 && finished.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    s.tick(0.016f);
    REQUIRE(destroyed == 1);
    REQUIRE(finished.load() == 1);
}

TEST_CASE("coro: when_all and race", "[coro]") {
    Scheduler s;
    std::vector<int> log;
    i32 result = 0;
    s.spawn(join_all(&log, &result));
    for (int i = 0; i < 4; ++i) s.tick(0.016f);
    REQUIRE(log == std::vector<int>{1, 2, 3, 99});
    REQUIRE(result == -1);

    log.clear();
    i32 winner = -5;
    int destroyed = 0;
    s.spawn(dialogue_choice(&log, &winner, &destroyed));
    for (int i = 0; i < 8; ++i) s.tick(0.016f);
    REQUIRE(winner == 1);
    REQUIRE(log == std::vector<int>{2, 77}); // the input branch was cancelled, never logged 5
    REQUIRE(destroyed == 1);
    REQUIRE(s.stats().alive == 0);
}

TEST_CASE("coro: cancelling a parent cancels its join children", "[coro]") {
    Scheduler s;
    std::vector<int> log;
    i32 result = 0;
    const ProcessId id = s.spawn(join_all(&log, &result));
    REQUIRE(s.stats().alive == 4);
    s.tick(0.016f);
    REQUIRE(s.cancel(id));
    REQUIRE(s.stats().alive == 0);
    for (int i = 0; i < 5; ++i) s.tick(0.016f);
    REQUIRE(log == std::vector<int>{1});
}

TEST_CASE("coro: until and scheduler destruction", "[coro]") {
    int destroyed = 0, reached = 0;
    bool flag = false;
    {
        Scheduler s;
        s.spawn([](bool* f, int* r) -> Task<> {
            co_await until([f] { return *f; });
            ++*r;
        }(&flag, &reached));
        s.tick(0.016f);
        REQUIRE(reached == 0);
        flag = true;
        s.tick(0.016f);
        REQUIRE(reached == 1);
        s.spawn(guarded_wait(&destroyed, &reached, 50.0));
        s.spawn(parent_guarded(&destroyed));
    } // scheduler destroyed with 2 live processes (3 guards)
    REQUIRE(destroyed == 3);
}

TEST_CASE("coro: tick cost with many waiting processes", "[coro][coro-bench]") {
    for (const u32 n : {1u, 100u, 10000u}) {
        Scheduler s;
        std::vector<u64> sink;
        sink.reserve(static_cast<usize>(n) * 70);
        for (u32 i = 0; i < n; ++i) s.spawn(wait_frames(&sink, &s, 1000000));
        for (int i = 0; i < 10; ++i) s.tick(0.016f); // warm-up (heap capacity)
        sink.clear();
        std::vector<f64> ms;
        for (int i = 0; i < 60; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            s.tick(0.016f);
            ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        std::ranges::sort(ms);
        const f64 p50 = ms[ms.size() / 2];
        std::printf("F2AMETRIC coro_tick_every_frame n=%u p50_ms=%.4f p99_ms=%.4f ns_per_resume=%.1f\n", n, p50, ms[ms.size() * 99 / 100],
                    p50 * 1e6 / n);
        REQUIRE(s.stats().resumes_last_tick == n);

        // Idle processes (time waits far away): the tick does not touch them.
        Scheduler idle;
        int d = 0, r = 0;
        for (u32 i = 0; i < n; ++i) idle.spawn(guarded_wait(&d, &r, 1e6));
        std::vector<f64> ms2;
        for (int i = 0; i < 60; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            idle.tick(0.016f);
            ms2.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        std::ranges::sort(ms2);
        std::printf("F2AMETRIC coro_tick_idle n=%u p50_ms=%.4f\n", n, ms2[ms2.size() / 2]);
        REQUIRE(r == 0);
    }
}
