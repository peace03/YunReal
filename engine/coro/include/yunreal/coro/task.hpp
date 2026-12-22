#pragma once

// Item 221 (Phase F2-a): C++23 coroutine task for gameplay sequences (cutscenes, dialogue, timers,
// async loading, latent actions). The design follows the public patterns of UE5Coro (MIT,
// github.com/landelare/ue5coro): lazily started tasks, latent awaitables resumed by the game-thread
// tick, cancellation that destroys the suspended coroutine so every local unwinds (RAII), and an
// owner lifetime that cancels the coroutine when the owner dies. No UE5Coro code is copied.
//
// A Task<T> runs only inside a Scheduler process (Scheduler::spawn, or co_await from another task
// of the same process). Nested co_await uses symmetric transfer, so deep chains do not grow the
// native stack. Exceptions are not used: an escaping exception terminates (engine rule).

#include <coroutine>
#include <cstdlib>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>

#include "yunreal/core/types.hpp"

namespace yr::coro {

class Scheduler;

namespace detail {

/// Scheduler context shared by every promise of one process (set when the task is awaited/spawned).
struct ProcessRef {
    Scheduler* scheduler = nullptr;
    u32 slot = 0;
    u32 generation = 0;
};

struct PromiseBase {
    ProcessRef process{};
    std::coroutine_handle<> continuation{};

    std::suspend_always initial_suspend() noexcept { return {}; }

    struct FinalAwaiter {
        bool await_ready() const noexcept { return false; }
        template <typename P>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
            // Child task: hand control back to the awaiting parent. Root task: return to the
            // scheduler (it sees done() and destroys the frame).
            const std::coroutine_handle<> next = h.promise().continuation;
            return next ? next : std::noop_coroutine();
        }
        void await_resume() const noexcept {}
    };
    FinalAwaiter final_suspend() noexcept { return {}; }
    void unhandled_exception() noexcept { std::abort(); }
};

template <typename T>
struct Promise;

} // namespace detail

template <typename T = void>
class [[nodiscard]] Task {
public:
    using promise_type = detail::Promise<T>;
    using Handle = std::coroutine_handle<promise_type>;

    Task() = default;
    explicit Task(Handle h) noexcept : h_(h) {}
    Task(Task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
    Task& operator=(Task&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = std::exchange(o.h_, {});
        }
        return *this;
    }
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    ~Task() { reset(); }

    [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(h_); }
    [[nodiscard]] bool done() const noexcept { return h_ && h_.done(); }
    /// Scheduler internals: the frame handle (ownership stays with the Task).
    [[nodiscard]] Handle handle() const noexcept { return h_; }
    [[nodiscard]] Handle release() noexcept { return std::exchange(h_, {}); }

    /// Awaiting a task from another task of the same process: starts it now (symmetric transfer)
    /// and resumes the awaiter when it finishes.
    struct Awaiter {
        Handle child;
        bool await_ready() const noexcept { return !child || child.done(); }
        template <typename P>
        std::coroutine_handle<> await_suspend(std::coroutine_handle<P> parent) noexcept {
            static_assert(std::is_base_of_v<detail::PromiseBase, P>, "co_await a yr::coro::Task only inside a yr::coro::Task");
            child.promise().process = parent.promise().process;
            child.promise().continuation = parent;
            return child;
        }
        T await_resume() noexcept {
            if constexpr (!std::is_void_v<T>) return std::move(*child.promise().value);
        }
    };
    Awaiter operator co_await() && noexcept { return Awaiter{h_}; }

private:
    void reset() noexcept {
        if (h_) h_.destroy();
        h_ = {};
    }
    Handle h_{};
};

namespace detail {

template <typename T>
struct Promise : PromiseBase {
    std::optional<T> value;
    Task<T> get_return_object() noexcept { return Task<T>(std::coroutine_handle<Promise>::from_promise(*this)); }
    template <typename U>
    void return_value(U&& v) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
        value.emplace(std::forward<U>(v));
    }
};

template <>
struct Promise<void> : PromiseBase {
    Task<void> get_return_object() noexcept { return Task<void>(std::coroutine_handle<Promise>::from_promise(*this)); }
    void return_void() noexcept {}
};

} // namespace detail

} // namespace yr::coro
