// Item 221 (Phase F2-a): coroutine scheduler. Processes live in stable slots (std::deque) with a
// generation; every wait records (slot, generation, wait sequence) so a stale heap entry, a late
// async completion or a wake of a cancelled process is recognised and dropped. Frame and time waits
// are min-heaps (a tick costs O(woken log n), not O(processes)); only processes with a cancel token
// or an owner are scanned every tick.

#pragma once

#include "yunreal/coro/scheduler.hpp"

#include "yunreal/core/jobs.hpp"

#include <algorithm>
#include <chrono>

#include <taskflow/taskflow.hpp>
#include <deque>
#include <mutex>
#include <queue>

namespace yr::coro {

namespace sched_detail {

struct Key {
    u32 slot = 0;
    u32 generation = 0;
    u32 seq = 0;
};

struct FrameEntry {
    u64 frame = 0;
    Key key;
    bool operator>(const FrameEntry& o) const noexcept { return frame > o.frame; }
};

struct TimeEntry {
    f64 time = 0.0;
    Key key;
    bool operator>(const TimeEntry& o) const noexcept { return time > o.time; }
};

template <typename E>
using MinHeap = std::priority_queue<E, std::vector<E>, std::greater<E>>;

struct CompletionQueue {
    std::mutex mutex;
    std::vector<Key> done;
};

struct Process {
    u32 generation = 1;
    bool used = false;
    bool running = false;
    bool cancel_requested = false;
    bool watched = false;
    std::coroutine_handle<> root{};
    std::coroutine_handle<> leaf{};
    WaitKind wait = WaitKind::Running;
    u32 seq = 0;
    u64 wake_frame = 0;
    f64 wake_time = 0.0;
    std::function<bool()> pred;
    std::string name;
    CancelToken cancel;
    LifetimeRef owner;
    std::function<bool()> alive;
    // Join (this process waits for children)
    u32 join_pending = 0;
    bool join_race = false;
    std::shared_ptr<std::vector<ProcessId>> join_ids;
    std::shared_ptr<i32> join_winner;
    // Child of a join
    Key parent{};
    bool has_parent = false;
    i32 child_index = -1;
    u32 resumes = 0;
    f64 spawn_time = 0.0;
};

[[nodiscard]] constexpr ProcessId make_id(u32 slot, u32 gen) noexcept { return static_cast<ProcessId>(slot) | (static_cast<ProcessId>(gen) << 32); }

} // namespace sched_detail

using namespace sched_detail;

struct Scheduler::Impl {
    Scheduler* self = nullptr;
    JobSystem* jobs = nullptr;
    std::deque<Process> slots;
    std::vector<u32> free_slots;
    std::vector<u32> watched;
    MinHeap<FrameEntry> frame_heap;
    MinHeap<TimeEntry> time_heap;
    MinHeap<TimeEntry> unscaled_heap;
    std::vector<Key> until_list;
    std::vector<Key> ready;
    std::shared_ptr<CompletionQueue> completions = std::make_shared<CompletionQueue>();
    u64 frame = 0;
    f64 time = 0.0;
    f64 unscaled = 0.0;
    f32 time_scale = 1.0f;
    SchedulerStats stats{};
    // Per-tick scratch (kept to avoid steady-state heap allocations)
    std::vector<std::pair<Key, WaitKind>> due;
    std::vector<u32> watched_copy;
    std::vector<Key> until_copy;
    std::vector<Key> ready_copy;

    [[nodiscard]] Process* find(const Key& k) noexcept {
        if (k.slot >= slots.size()) return nullptr;
        Process& p = slots[k.slot];
        return (p.used && p.generation == k.generation) ? &p : nullptr;
    }
    [[nodiscard]] Process* find(ProcessId id) noexcept { return find(Key{static_cast<u32>(id & 0xffffffffu), static_cast<u32>(id >> 32), 0}); }

    [[nodiscard]] Key begin_wait(const detail::ProcessRef& r, std::coroutine_handle<> h, WaitKind kind) {
        Process& p = slots[r.slot];
        p.leaf = h;
        p.wait = kind;
        ++p.seq;
        return Key{r.slot, r.generation, p.seq};
    }

    void destroy(u32 slot, bool count_cancel) {
        Process& p = slots[slot];
        if (!p.used) return;
        if (p.running) { // cancelling the running process from inside: finish the resume first
            p.cancel_requested = true;
            return;
        }
        const std::coroutine_handle<> root = p.root;
        p.root = {};
        p.used = false; // before destroy(): Join destructors in the frame cancel children re-entrantly
        ++p.generation;
        if (p.generation == 0) p.generation = 1;
        p.pred = {};
        p.alive = {};
        p.cancel = {};
        p.owner = {};
        p.join_ids.reset();
        p.join_winner.reset();
        p.name.clear();
        p.wait = WaitKind::Running;
        if (count_cancel) ++stats.cancelled;
        if (root) root.destroy();
        free_slots.push_back(slot);
    }

    void finish(u32 slot) {
        const Key parent_key = slots[slot].parent;
        const bool has_parent = slots[slot].has_parent;
        const i32 child_index = slots[slot].child_index;
        ++stats.finished;
        destroy(slot, false);
        if (!has_parent) return;
        Process* parent = find(parent_key);
        if (!parent || parent->wait != WaitKind::Join || parent->seq != parent_key.seq) return;
        if (parent->join_race) {
            if (parent->join_winner && *parent->join_winner < 0) *parent->join_winner = child_index;
            parent->join_pending = 0;
        } else if (parent->join_pending > 0) {
            --parent->join_pending;
        }
        if (parent->join_pending != 0) return;
        ready.push_back(parent_key);
        if (parent->join_race && parent->join_ids) {
            const std::vector<ProcessId> ids = *parent->join_ids; // copy: destroy() may re-enter
            for (const ProcessId id : ids) {
                if (find(id)) destroy(static_cast<u32>(id & 0xffffffffu), true); // race losers
            }
        }
    }

    void resume(u32 slot) {
        Process& p = slots[slot];
        p.wait = WaitKind::Running;
        p.running = true;
        ++p.resumes;
        ++stats.resumes_total;
        ++stats.resumes_last_tick;
        const std::coroutine_handle<> h = p.leaf;
        p.leaf = {};
        h.resume();
        Process& q = slots[slot]; // deque references stay valid across push_back
        q.running = false;
        if (q.root && q.root.done()) {
            finish(slot);
        } else if (q.cancel_requested) {
            q.cancel_requested = false;
            destroy(slot, true);
        }
    }

    [[nodiscard]] bool owner_dead(const Process& p) const {
        if (p.cancel.cancelled()) return true;
        if (!p.owner.alive()) return true;
        if (p.alive && !p.alive()) return true;
        return false;
    }

    void resume_key(const Key& k, WaitKind expect) {
        Process* p = find(k);
        if (!p || p->seq != k.seq || p->wait != expect) return;
        if (owner_dead(*p)) {
            destroy(k.slot, true);
            return;
        }
        resume(k.slot);
    }
};

} // namespace yr::coro
