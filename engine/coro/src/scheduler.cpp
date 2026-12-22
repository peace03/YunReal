// Item 221 (Phase F2-a): Scheduler lifetime, spawn / cancel, tick and introspection.

#include "scheduler_internal.hpp"

namespace yr::coro {

Scheduler::Scheduler(JobSystem* jobs) : impl_(std::make_unique<Impl>()) {
    impl_->self = this;
    impl_->jobs = jobs;
}

Scheduler::~Scheduler() { cancel_all(); }

ProcessId Scheduler::spawn(Task<void> task, SpawnOptions options) {
    if (!task.valid() || task.done()) return 0;
    Impl& m = *impl_;
    u32 slot = 0;
    if (!m.free_slots.empty()) {
        slot = m.free_slots.back();
        m.free_slots.pop_back();
    } else {
        slot = static_cast<u32>(m.slots.size());
        m.slots.emplace_back();
    }
    Process& p = m.slots[slot];
    auto h = task.release();
    h.promise().process = detail::ProcessRef{this, slot, p.generation};
    h.promise().continuation = {};
    p.used = true;
    p.root = h;
    p.leaf = h;
    p.name = std::move(options.name);
    p.cancel = std::move(options.cancel);
    p.owner = std::move(options.owner);
    p.alive = std::move(options.alive);
    p.has_parent = false;
    p.child_index = -1;
    p.resumes = 0;
    p.spawn_time = m.unscaled;
    p.watched = p.cancel.can_cancel() || p.owner.bound() || static_cast<bool>(p.alive);
    if (p.watched) m.watched.push_back(slot);
    ++m.stats.spawned;
    const ProcessId id = make_id(slot, p.generation);
    if (m.owner_dead(p)) {
        m.destroy(slot, true);
        return 0;
    }
    m.resume(slot);
    return running(id) ? id : 0;
}

bool Scheduler::cancel(ProcessId id) {
    Impl& m = *impl_;
    if (!m.find(id)) return false;
    m.destroy(static_cast<u32>(id & 0xffffffffu), true);
    return true;
}

void Scheduler::cancel_all() {
    Impl& m = *impl_;
    for (u32 s = 0; s < m.slots.size(); ++s) {
        if (m.slots[s].used && !m.slots[s].running) m.destroy(s, true);
    }
}

bool Scheduler::running(ProcessId id) const noexcept { return impl_->find(id) != nullptr; }

void Scheduler::tick(f32 dt) {
    Impl& m = *impl_;
    const auto t0 = std::chrono::steady_clock::now();
    ++m.frame;
    m.unscaled += static_cast<f64>(dt);
    m.time += static_cast<f64>(dt) * static_cast<f64>(m.time_scale);
    m.stats.resumes_last_tick = 0;

    // 1. Owners / cancel tokens (only watched processes).
    if (!m.watched.empty()) {
        std::erase_if(m.watched, [&](u32 s) { return !m.slots[s].used || !m.slots[s].watched; });
        std::ranges::sort(m.watched);
        m.watched.erase(std::ranges::unique(m.watched).begin(), m.watched.end()); // reused slots
        m.watched_copy.assign(m.watched.begin(), m.watched.end()); // destroy() may cancel children re-entrantly
        for (const u32 s : m.watched_copy) {
            if (m.slots[s].used && !m.slots[s].running && m.owner_dead(m.slots[s])) m.destroy(s, true);
        }
    }

    // 2. Collect everything due before resuming anything (waits started now wait for the next tick).
    auto& due = m.due;
    due.clear();
    {
        std::lock_guard lock(m.completions->mutex);
        for (const Key& k : m.completions->done) due.emplace_back(k, WaitKind::Async);
        m.completions->done.clear();
    }
    while (!m.frame_heap.empty() && m.frame_heap.top().frame <= m.frame) {
        due.emplace_back(m.frame_heap.top().key, WaitKind::Frame);
        m.frame_heap.pop();
    }
    while (!m.time_heap.empty() && m.time_heap.top().time <= m.time) {
        due.emplace_back(m.time_heap.top().key, WaitKind::Time);
        m.time_heap.pop();
    }
    while (!m.unscaled_heap.empty() && m.unscaled_heap.top().time <= m.unscaled) {
        due.emplace_back(m.unscaled_heap.top().key, WaitKind::Time);
        m.unscaled_heap.pop();
    }
    if (!m.until_list.empty()) {
        m.until_copy.swap(m.until_list);
        m.until_list.clear();
        for (const Key& k : m.until_copy) {
            Process* p = m.find(k);
            if (!p || p->seq != k.seq || p->wait != WaitKind::Until) continue;
            if (!p->pred || p->pred()) {
                due.emplace_back(k, WaitKind::Until);
            } else {
                m.until_list.push_back(k);
            }
        }
    }

    // 3. Resume (index loop: a resumed process may not touch `due`, but keep it simple and safe).
    for (usize i = 0; i < due.size(); ++i) m.resume_key(due[i].first, due[i].second);
    while (!m.ready.empty()) {
        m.ready_copy.swap(m.ready);
        m.ready.clear();
        for (const Key& k : m.ready_copy) m.resume_key(k, WaitKind::Join);
    }

    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m.stats.tick_ms_last = ms;
    m.stats.tick_ms_max = std::max(m.stats.tick_ms_max, ms);
}

u64 Scheduler::frame() const noexcept { return impl_->frame; }
f64 Scheduler::time() const noexcept { return impl_->time; }
f64 Scheduler::unscaled_time() const noexcept { return impl_->unscaled; }
void Scheduler::set_time_scale(f32 s) noexcept { impl_->time_scale = std::max(0.0f, s); }
f32 Scheduler::time_scale() const noexcept { return impl_->time_scale; }

SchedulerStats Scheduler::stats() const noexcept {
    SchedulerStats s = impl_->stats;
    s.frame = impl_->frame;
    s.time = impl_->time;
    for (const Process& p : impl_->slots) {
        if (!p.used) continue;
        ++s.alive;
        switch (p.wait) {
        case WaitKind::Frame: ++s.waiting_frame; break;
        case WaitKind::Time: ++s.waiting_time; break;
        case WaitKind::Until: ++s.waiting_until; break;
        case WaitKind::Async: ++s.waiting_async; break;
        case WaitKind::Join: ++s.waiting_join; break;
        default: break;
        }
    }
    return s;
}

std::vector<ProcessInfo> Scheduler::processes() const {
    std::vector<ProcessInfo> out;
    for (u32 s = 0; s < impl_->slots.size(); ++s) {
        const Process& p = impl_->slots[s];
        if (!p.used) continue;
        out.push_back({.id = make_id(s, p.generation),
                       .name = p.name,
                       .wait = p.wait,
                       .wake_frame = p.wake_frame,
                       .wake_time = p.wake_time,
                       .resumes = p.resumes,
                       .age_s = impl_->unscaled - p.spawn_time});
    }
    return out;
}
} // namespace yr::coro
