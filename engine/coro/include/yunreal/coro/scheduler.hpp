#pragma once

// Item 221 (Phase F2-a): game-thread coroutine scheduler and latent awaitables.
//
//   Scheduler sched(&jobs);                       // one per game thread (runtime / script engine)
//   sched.spawn(cutscene(), {.name = "intro", .owner = actor_anchor.ref()});
//   ... every frame: sched.tick(dt);
//
//   Task<> cutscene() {
//       co_await coro::seconds(0.5);              // game time (time_scale applies)
//       auto clip = co_await coro::async([] { return load_clip(); }); // worker thread, back on tick
//       co_await coro::next_frame();
//       const u32 who = co_await coro::race(wait_input(), coro_timeout(3.0)); // first wins, rest cancelled
//   }
//
// Lifetime rules (the reason this exists instead of callbacks):
//  - cancel(id), a CancelToken of the spawn options, a dead owner (LifetimeRef / alive predicate) or
//    the scheduler's destruction destroy the suspended coroutine frame, so every local destructor
//    runs (RAII) and the coroutine never resumes into freed state. Checks happen every tick.
//  - async jobs share only their result state with the frame: a job finishing after a cancel (or
//    after the scheduler died) writes into the shared state and is ignored.
//  - A coroutine resumes only inside tick() (or synchronously in spawn() until its first suspend),
//    on the thread that calls tick().

#include "yunreal/coro/task.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace yr {
class JobSystem;
}

namespace yr::coro {

/// Cooperative cancellation: the source cancels, tokens observe (thread-safe).
class CancelToken {
public:
    CancelToken() = default;
    [[nodiscard]] bool cancelled() const noexcept { return state_ && state_->load(std::memory_order_acquire); }
    [[nodiscard]] bool can_cancel() const noexcept { return static_cast<bool>(state_); }

private:
    friend class CancelSource;
    explicit CancelToken(std::shared_ptr<std::atomic<bool>> s) : state_(std::move(s)) {}
    std::shared_ptr<std::atomic<bool>> state_;
};

class CancelSource {
public:
    CancelSource() : state_(std::make_shared<std::atomic<bool>>(false)) {}
    [[nodiscard]] CancelToken token() const { return CancelToken(state_); }
    void cancel() noexcept { state_->store(true, std::memory_order_release); }
    [[nodiscard]] bool cancelled() const noexcept { return state_->load(std::memory_order_acquire); }

private:
    std::shared_ptr<std::atomic<bool>> state_;
};

/// Owner lifetime: the owner keeps the anchor; processes spawned with its ref stop when it dies.
class LifetimeRef {
public:
    LifetimeRef() = default;
    [[nodiscard]] bool bound() const noexcept { return bound_; }
    [[nodiscard]] bool alive() const noexcept { return !bound_ || !alive_.expired(); }

private:
    friend class LifetimeAnchor;
    explicit LifetimeRef(std::weak_ptr<const u8> a) : alive_(std::move(a)), bound_(true) {}
    std::weak_ptr<const u8> alive_;
    bool bound_ = false;
};

class LifetimeAnchor {
public:
    LifetimeAnchor() : alive_(std::make_shared<const u8>(u8{1})) {}
    [[nodiscard]] LifetimeRef ref() const { return LifetimeRef(alive_); }
    /// Ends the lifetime early (as if the owner was destroyed).
    void reset() noexcept { alive_.reset(); }

private:
    std::shared_ptr<const u8> alive_;
};

struct SpawnOptions {
    std::string name;
    CancelToken cancel;
    LifetimeRef owner;
    std::function<bool()> alive;   ///< extra owner check (e.g. ECS entity alive); false = cancel
};

using ProcessId = u64;             ///< slot | generation << 32; 0 = invalid

enum class WaitKind : u8 { Running, Ready, Frame, Time, Until, Async, Join };

struct ProcessInfo {
    ProcessId id = 0;
    std::string name;
    WaitKind wait = WaitKind::Running;
    u64 wake_frame = 0;
    f64 wake_time = 0.0;
    u32 resumes = 0;
    f64 age_s = 0.0;
};

struct SchedulerStats {
    u64 frame = 0;
    f64 time = 0.0;
    u32 alive = 0;
    u32 waiting_frame = 0;
    u32 waiting_time = 0;
    u32 waiting_until = 0;
    u32 waiting_async = 0;
    u32 waiting_join = 0;
    u32 resumes_last_tick = 0;
    f64 tick_ms_last = 0.0;
    f64 tick_ms_max = 0.0;
    u64 spawned = 0;
    u64 finished = 0;
    u64 cancelled = 0;
    u64 resumes_total = 0;
};

class Scheduler {
public:
    /// jobs: worker pool of async(); nullptr runs async jobs inline at the await (tests, tools).
    explicit Scheduler(JobSystem* jobs = nullptr);
    ~Scheduler();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    /// Starts `task` now (runs until its first suspension). Returns 0 if the task finished
    /// synchronously or is invalid.
    ProcessId spawn(Task<void> task, SpawnOptions options = {});
    /// Destroys the process' coroutine frames (locals unwind). Inside the process itself the
    /// destruction is deferred to the end of the current resume. Returns false for unknown ids.
    bool cancel(ProcessId id);
    void cancel_all();
    [[nodiscard]] bool running(ProcessId id) const noexcept;

    /// Advances one frame: frame counter + 1, game time + dt * time_scale, then resumes every
    /// process whose wait is satisfied (each at most once per tick; waits started during this
    /// tick are checked from the next tick on).
    void tick(f32 dt);

    [[nodiscard]] u64 frame() const noexcept;
    [[nodiscard]] f64 time() const noexcept;
    [[nodiscard]] f64 unscaled_time() const noexcept;
    void set_time_scale(f32 s) noexcept;
    [[nodiscard]] f32 time_scale() const noexcept;
    [[nodiscard]] SchedulerStats stats() const noexcept;
    [[nodiscard]] std::vector<ProcessInfo> processes() const;

    // ---- awaitable internals (used by the awaitables below) ----
    void detail_wait_frame(const detail::ProcessRef& p, std::coroutine_handle<> h, u64 frames);
    void detail_wait_time(const detail::ProcessRef& p, std::coroutine_handle<> h, f64 seconds, bool unscaled);
    void detail_wait_until(const detail::ProcessRef& p, std::coroutine_handle<> h, std::function<bool()> pred);
    void detail_wait_async(const detail::ProcessRef& p, std::coroutine_handle<> h, std::function<void()> job);
    /// Join: spawns children bound to the parent (same cancel / owner), returns false when every
    /// child already finished (the parent does not suspend). race = true: the first finished child
    /// wins (index stored in *winner) and the others are cancelled.
    bool detail_join(const detail::ProcessRef& p, std::coroutine_handle<> h, std::vector<Task<void>>& children,
                     bool race, std::shared_ptr<std::vector<ProcessId>> ids, std::shared_ptr<i32> winner);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// ---------------------------------------------------------------------------------------------
// Awaitables (scheduler and process come from the awaiting task's promise).

namespace detail {
template <typename P>
const ProcessRef& process_of(std::coroutine_handle<P> h) {
    static_assert(std::is_base_of_v<PromiseBase, P>, "yr::coro awaitables work only inside a yr::coro::Task");
    return h.promise().process;
}
} // namespace detail

struct NextFrame {
    u64 frames = 1;
    bool await_ready() const noexcept { return frames == 0; }
    template <typename P>
    void await_suspend(std::coroutine_handle<P> h) {
        const auto& p = detail::process_of(h);
        p.scheduler->detail_wait_frame(p, h, frames);
    }
    void await_resume() const noexcept {}
};
/// Resumes `frames` ticks later (1 = next tick).
[[nodiscard]] inline NextFrame next_frame(u64 frames = 1) { return NextFrame{frames}; }

struct WaitSeconds {
    f64 seconds = 0.0;
    bool unscaled = false;
    bool await_ready() const noexcept { return false; } // 0 s still yields to the next tick
    template <typename P>
    void await_suspend(std::coroutine_handle<P> h) {
        const auto& p = detail::process_of(h);
        p.scheduler->detail_wait_time(p, h, seconds, unscaled);
    }
    void await_resume() const noexcept {}
};
/// Game-time wait (Scheduler time_scale applies); unscaled = wall-clock dt sum.
[[nodiscard]] inline WaitSeconds seconds(f64 s, bool unscaled = false) { return WaitSeconds{s, unscaled}; }

struct WaitUntil {
    std::function<bool()> pred;
    bool await_ready() const { return pred && pred(); }
    template <typename P>
    void await_suspend(std::coroutine_handle<P> h) {
        const auto& p = detail::process_of(h);
        p.scheduler->detail_wait_until(p, h, std::move(pred));
    }
    void await_resume() const noexcept {}
};
/// Resumes on the first tick where pred() is true (checked once per tick).
[[nodiscard]] inline WaitUntil until(std::function<bool()> pred) { return WaitUntil{std::move(pred)}; }

template <typename R>
struct Async {
    using Value = std::conditional_t<std::is_void_v<R>, std::monostate, R>;
    struct State {
        std::optional<Value> value;
    };
    std::function<R()> fn;
    std::shared_ptr<State> state = std::make_shared<State>();
    bool await_ready() const noexcept { return false; }
    template <typename P>
    void await_suspend(std::coroutine_handle<P> h) {
        const auto& p = detail::process_of(h);
        p.scheduler->detail_wait_async(p, h, [f = std::move(fn), s = state]() mutable {
            if constexpr (std::is_void_v<R>) {
                f();
                s->value.emplace();
            } else {
                s->value.emplace(f());
            }
        });
    }
    R await_resume() {
        if constexpr (!std::is_void_v<R>) return std::move(*state->value);
    }
};
/// Runs fn on a worker thread (Scheduler JobSystem) and resumes on the game thread with its result.
/// fn must not capture references into the coroutine frame (it may outlive a cancelled frame).
template <typename F>
[[nodiscard]] auto async(F fn) {
    using R = std::invoke_result_t<F&>;
    return Async<R>{std::function<R()>(std::move(fn))};
}

struct Join {
    std::vector<Task<void>> children;
    bool race = false;
    std::shared_ptr<std::vector<ProcessId>> ids = std::make_shared<std::vector<ProcessId>>();
    std::shared_ptr<i32> winner = std::make_shared<i32>(-1);
    Scheduler* scheduler = nullptr;

    Join(std::vector<Task<void>> c, bool r) : children(std::move(c)), race(r) {}
    Join(Join&&) = default;
    Join& operator=(Join&&) = delete;
    Join(const Join&) = delete;
    Join& operator=(const Join&) = delete;
    ~Join() {
        // Parent destroyed (cancelled) while waiting: the children go with it.
        if (scheduler) {
            for (const ProcessId id : *ids) scheduler->cancel(id);
        }
    }
    bool await_ready() const noexcept { return children.empty(); }
    template <typename P>
    bool await_suspend(std::coroutine_handle<P> h) {
        const auto& p = detail::process_of(h);
        scheduler = p.scheduler;
        return p.scheduler->detail_join(p, h, children, race, ids, winner);
    }
    i32 await_resume() noexcept { return *winner; }
};
/// Runs the tasks as child processes and resumes when all finished (returns -1).
[[nodiscard]] inline Join when_all(std::vector<Task<void>> tasks) { return Join(std::move(tasks), false); }
/// Runs the tasks as child processes; the first to finish wins (returns its index), the others
/// are cancelled.
[[nodiscard]] inline Join race(std::vector<Task<void>> tasks) { return Join(std::move(tasks), true); }
template <typename... T>
[[nodiscard]] Join race(Task<void> a, T&&... rest) {
    std::vector<Task<void>> v;
    v.push_back(std::move(a));
    (v.push_back(std::forward<T>(rest)), ...);
    return Join(std::move(v), true);
}

} // namespace yr::coro
