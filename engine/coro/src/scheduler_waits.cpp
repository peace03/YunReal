// Item 221 (Phase F2-a): Scheduler wait registration (frame, time, until, async, join / race).

#include "scheduler_internal.hpp"

namespace yr::coro {

void Scheduler::detail_wait_frame(const detail::ProcessRef& r, std::coroutine_handle<> h, u64 frames) {
    Impl& m = *impl_;
    const Key k = m.begin_wait(r, h, WaitKind::Frame);
    m.slots[r.slot].wake_frame = m.frame + frames;
    m.frame_heap.push({m.frame + frames, k});
}

void Scheduler::detail_wait_time(const detail::ProcessRef& r, std::coroutine_handle<> h, f64 seconds, bool unscaled) {
    Impl& m = *impl_;
    const Key k = m.begin_wait(r, h, WaitKind::Time);
    const f64 s = std::max(0.0, seconds);
    if (unscaled) {
        m.slots[r.slot].wake_time = m.unscaled + s;
        m.unscaled_heap.push({m.unscaled + s, k});
    } else {
        m.slots[r.slot].wake_time = m.time + s;
        m.time_heap.push({m.time + s, k});
    }
}

void Scheduler::detail_wait_until(const detail::ProcessRef& r, std::coroutine_handle<> h, std::function<bool()> pred) {
    Impl& m = *impl_;
    const Key k = m.begin_wait(r, h, WaitKind::Until);
    m.slots[r.slot].pred = std::move(pred);
    m.until_list.push_back(k);
}

void Scheduler::detail_wait_async(const detail::ProcessRef& r, std::coroutine_handle<> h, std::function<void()> job) {
    Impl& m = *impl_;
    const Key k = m.begin_wait(r, h, WaitKind::Async);
    auto run = [job = std::move(job), q = m.completions, k]() {
        job();
        std::lock_guard lock(q->mutex);
        q->done.push_back(k);
    };
    if (m.jobs) {
        m.jobs->executor().silent_async(std::move(run));
    } else {
        run();
    }
}

bool Scheduler::detail_join(const detail::ProcessRef& r, std::coroutine_handle<> h, std::vector<Task<void>>& children,
                            bool race, std::shared_ptr<std::vector<ProcessId>> ids, std::shared_ptr<i32> winner) {
    Impl& m = *impl_;
    const Key k = m.begin_wait(r, h, WaitKind::Join);
    {
        Process& p = m.slots[r.slot];
        p.join_race = race;
        p.join_ids = ids;
        p.join_winner = winner;
        p.join_pending = static_cast<u32>(children.size());
    }
    const CancelToken cancel = m.slots[r.slot].cancel;
    const LifetimeRef owner = m.slots[r.slot].owner;
    const std::function<bool()> alive = m.slots[r.slot].alive;
    const std::string base = m.slots[r.slot].name;
    for (usize i = 0; i < children.size(); ++i) {
        Process* parent = m.find(k);
        if (!parent || parent->seq != k.seq || parent->join_pending == 0) break; // race already decided
        // Children are spawned as processes with the parent's cancel token and owner, plus a link
        // back so their completion counts down the join.
        u32 slot = 0;
        if (!m.free_slots.empty()) {
            slot = m.free_slots.back();
            m.free_slots.pop_back();
        } else {
            slot = static_cast<u32>(m.slots.size());
            m.slots.emplace_back();
        }
        Process& c = m.slots[slot];
        auto ch = children[i].release();
        if (!ch) {
            m.free_slots.push_back(slot);
            continue;
        }
        ch.promise().process = detail::ProcessRef{this, slot, c.generation};
        ch.promise().continuation = {};
        c.used = true;
        c.root = ch;
        c.leaf = ch;
        c.name = base + "/" + std::to_string(i);
        c.cancel = cancel;
        c.owner = owner;
        c.alive = alive;
        c.has_parent = true;
        c.parent = k;
        c.child_index = static_cast<i32>(i);
        c.resumes = 0;
        c.spawn_time = m.unscaled;
        c.watched = c.cancel.can_cancel() || c.owner.bound() || static_cast<bool>(c.alive);
        if (c.watched) m.watched.push_back(slot);
        ++m.stats.spawned;
        ids->push_back(make_id(slot, c.generation));
        m.resume(slot);
    }
    children.clear();
    Process* parent = m.find(k);
    if (parent && parent->seq == k.seq && parent->join_pending == 0) {
        // Every child finished synchronously (or the race was decided): do not suspend.
        std::erase_if(m.ready, [&](const Key& q) { return q.slot == k.slot && q.generation == k.generation && q.seq == k.seq; });
        parent->wait = WaitKind::Running;
        parent->leaf = {};
        return false;
    }
    return true;
}

} // namespace yr::coro
