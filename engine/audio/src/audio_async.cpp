// Item 175: async single pipeline. The calling (game) thread gathers one FrameInput per update()
// and hands it over through a lock-free SPSC ring; a dedicated audio thread applies it (voice
// creation, file decode, acoustics, ambience). Used frames come back through a second ring, so
// the steady state allocates nothing and the game thread never waits (a full ring coalesces).
#include "audio_internal.hpp"
#include "audio_nodes.hpp"

#include "yunreal/core/log.hpp"

#include <array>
#include <exception>
#include <string>
#include <mutex>
#include <thread>

namespace yr::audio {

namespace {

constexpr u32 kPoolFrames = 4;

template <typename T, u32 N>
class SpscRing {
public:
    bool push(T v) {
        const u32 h = head_.load(std::memory_order_relaxed);
        if (h - tail_.load(std::memory_order_acquire) >= N) return false;
        buf_[h % N] = v;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(T& v) {
        const u32 t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        v = buf_[t % N];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }

private:
    std::array<T, N> buf_{};
    alignas(64) std::atomic<u32> head_{0};
    alignas(64) std::atomic<u32> tail_{0};
};

} // namespace

struct AsyncPipeline {
    std::array<FrameInput, kPoolFrames> pool;
    SpscRing<FrameInput*, 8> to_audio; // game -> audio
    SpscRing<FrameInput*, 8> to_game;  // audio -> game (free frames)
    FrameInput* building = nullptr;
    std::thread thread;
    u32 thread_exceptions = 0; ///< audio thread only
    std::atomic<bool> quit{false};
    std::atomic<u32> wake{0};
    std::atomic<u64> submitted{0};
    std::atomic<u64> applied{0};
    std::mutex stats_mutex;
    AudioStats published;
};

void AsyncPipelineDeleter::operator()(AsyncPipeline* p) const {
    delete p;
}

namespace {

AudioStats snapshot_stats(const AudioEngine::Impl& m) {
    AudioStats s = m.stats;
    s.active_voices = s.procedural_voices = s.binaural_voices = 0;
    for (const auto& v : m.voices) {
        if (!v->alive) continue;
        ++s.active_voices;
        s.procedural_voices += v->proc ? 1u : 0u;
        s.binaural_voices += v->hrtf ? 1u : 0u;
    }
    s.virtual_sources = static_cast<u32>(m.virtual_sources.size());
    if (m.room_valid) {
        s.acoustic_rt60_s = m.room.rt60_s;
        s.acoustic_enclosure = m.room.enclosure;
        s.acoustic_absorption = m.room.absorption;
    }
    return s;
}

void audio_thread(AudioEngine::Impl* m, AsyncPipeline* p) {
    for (;;) {
        const u32 seen = p->wake.load(std::memory_order_acquire);
        bool did = false;
        FrameInput* f = nullptr;
        while (p->to_audio.pop(f)) {
            // Phase B1 soak: an exception escaping this thread calls std::terminate and the game
            // vanishes without a log line ("shuts down after a while"). Contain it per frame,
            // count it with the load errors and log the first few so the cause is visible.
            try {
                (void)m->apply(*f); // load errors of lazy voices are counted in stats.async_errors
            } catch (const std::exception& e) {
                ++m->stats.async_errors;
                if (p->thread_exceptions++ < 8) log_error(std::string("audio thread: frame apply threw: ") + e.what());
            } catch (...) {
                ++m->stats.async_errors;
                if (p->thread_exceptions++ < 8) log_error("audio thread: frame apply threw a non-std exception");
            }
            f->clear_all();
            (void)p->to_game.push(f);
            p->applied.fetch_add(1, std::memory_order_release);
            p->applied.notify_all();
            did = true;
        }
        if (did) {
            const AudioStats s = snapshot_stats(*m);
            const std::scoped_lock lock(p->stats_mutex);
            p->published = s;
        }
        if (p->quit.load(std::memory_order_acquire)) break;
        if (!did) p->wake.wait(seen, std::memory_order_acquire);
    }
}

} // namespace

bool AudioEngine::Impl::async_running() const {
    return async != nullptr;
}

FrameInput* AudioEngine::Impl::command_frame() {
    return async ? async->building : nullptr;
}

void AudioEngine::Impl::start_async() {
    if (async || !initialized) return;
    async.reset(new AsyncPipeline{});
    AsyncPipeline& p = *async;
    p.building = &p.pool[0];
    for (u32 i = 1; i < kPoolFrames; ++i) (void)p.to_game.push(&p.pool[i]);
    p.published = snapshot_stats(*this);
    p.thread = std::thread(audio_thread, this, &p);
}

void AudioEngine::Impl::submit() {
    if (!async) return;
    AsyncPipeline& p = *async;
    FrameInput* next = nullptr;
    if (!p.to_game.pop(next)) {
        // Audio thread behind: keep the durable part (registrations, commands), drop this
        // frame's transforms; the next gather refills them and dt keeps accumulating.
        p.building->sources.clear();
        p.building->zones.clear();
        p.building->layers.clear();
        p.building->oneshots.clear();
        ++game.coalesced;
        return;
    }
    (void)p.to_audio.push(p.building);
    p.building = next;
    ++game.submitted;
    p.submitted.fetch_add(1, std::memory_order_relaxed);
    p.wake.fetch_add(1, std::memory_order_release);
    p.wake.notify_one();
}

void AudioEngine::Impl::flush() {
    if (!async) return;
    AsyncPipeline& p = *async;
    const FrameInput& b = *p.building;
    if (!b.commands.empty() || !b.source_configs.empty() || !b.removed_sources.empty() || b.listener_found ||
        b.geometry_changed) {
        FrameInput* next = nullptr;
        while (!p.to_game.pop(next)) std::this_thread::yield(); // a frame comes back after apply
        (void)p.to_audio.push(p.building);
        p.building = next;
        ++game.submitted;
        p.submitted.fetch_add(1, std::memory_order_relaxed);
        p.wake.fetch_add(1, std::memory_order_release);
        p.wake.notify_one();
    }
    const u64 target = p.submitted.load(std::memory_order_relaxed);
    for (u64 done = p.applied.load(std::memory_order_acquire); done < target;
         done = p.applied.load(std::memory_order_acquire)) {
        p.applied.wait(done, std::memory_order_acquire);
    }
}

void AudioEngine::Impl::stop_async() {
    if (!async) return;
    flush();
    async->quit.store(true, std::memory_order_release);
    async->wake.fetch_add(1, std::memory_order_release);
    async->wake.notify_one();
    if (async->thread.joinable()) async->thread.join();
    async.reset();
}

void AudioEngine::flush() {
    impl_->flush();
}

AudioStats AudioEngine::stats() const {
    const Impl& m = *impl_;
    AudioStats s;
    if (m.async) {
        const std::scoped_lock lock(m.async->stats_mutex);
        s = m.async->published;
    } else {
        s = snapshot_stats(m);
    }
    s.async_active = m.async != nullptr;
    s.frames_submitted = m.game.submitted;
    s.frames_coalesced = m.game.coalesced;
    s.main_thread_ms = m.game.main_ms;
    s.main_thread_ms_max = m.game.main_ms_max;
    return s;
}

} // namespace yr::audio
