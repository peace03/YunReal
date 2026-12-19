#include "yunreal/core/profile.hpp"

#include "yunreal/core/heap_stats.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <mutex>

#if defined(YR_ENABLE_TRACY)
#include <tracy/TracyC.h>
#endif

namespace yr::profile {

namespace {

struct ThreadBuffer {
    std::mutex mutex; ///< owner thread appends, end_capture reads (only while a capture runs)
    std::vector<ZoneEvent> events;
    u64 generation = 0; ///< capture the events belong to
    u64 dropped = 0;
    u32 index = 0;
    u32 depth = 0;
};

std::atomic<bool> g_active{false};
std::atomic<u64> g_generation{0};
std::atomic<u64> g_origin_ns{0};
std::atomic<u32> g_max_per_thread{1u << 16};

std::mutex g_mutex; // guards g_threads and g_frames
std::vector<std::shared_ptr<ThreadBuffer>> g_threads;
std::vector<u64> g_frames;

[[nodiscard]] u64 now_ns() noexcept {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
}

ThreadBuffer& thread_buffer() {
    thread_local std::shared_ptr<ThreadBuffer> buf = [] {
        auto b = std::make_shared<ThreadBuffer>();
        const std::scoped_lock lock(g_mutex);
        b->index = static_cast<u32>(g_threads.size());
        g_threads.push_back(b);
        return b;
    }();
    return *buf;
}

#if defined(YR_ENABLE_TRACY)
static_assert(sizeof(Site) == sizeof(___tracy_source_location_data));
static_assert(offsetof(Site, name) == offsetof(___tracy_source_location_data, name));
static_assert(offsetof(Site, function) == offsetof(___tracy_source_location_data, function));
static_assert(offsetof(Site, file) == offsetof(___tracy_source_location_data, file));
static_assert(offsetof(Site, line) == offsetof(___tracy_source_location_data, line));
static_assert(offsetof(Site, color) == offsetof(___tracy_source_location_data, color));
#endif

void append_escaped(std::string& out, const char* s) {
    for (; s != nullptr && *s != '\0'; ++s) {
        const char c = *s;
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out.push_back(c);
        }
    }
}

} // namespace

bool tracy_enabled() noexcept {
#if defined(YR_ENABLE_TRACY)
    return true;
#else
    return false;
#endif
}

bool capture_active() noexcept {
    return g_active.load(std::memory_order_relaxed);
}

void begin_capture(u32 max_zones_per_thread) {
    const std::scoped_lock lock(g_mutex);
    g_active.store(false, std::memory_order_relaxed);
    g_max_per_thread.store((std::max)(1u, max_zones_per_thread), std::memory_order_relaxed);
    g_frames.clear();
    g_frames.reserve(1024);
    g_origin_ns.store(now_ns(), std::memory_order_relaxed);
    g_generation.fetch_add(1, std::memory_order_relaxed);
    g_active.store(true, std::memory_order_release);
}

Capture end_capture() {
    g_active.store(false, std::memory_order_release);
    Capture out;
    const std::scoped_lock lock(g_mutex);
    const u64 gen = g_generation.load(std::memory_order_relaxed);
    for (const auto& t : g_threads) {
        // Threads finishing a zone right now may still append; the buffer is theirs, so only read
        // buffers of this capture and accept that a racing last zone may be missed.
        const std::scoped_lock buf_lock(t->mutex);
        if (t->generation != gen) {
            continue;
        }
        out.zones.insert(out.zones.end(), t->events.begin(), t->events.end());
        out.dropped += t->dropped;
        t->events.clear();
        t->events.shrink_to_fit();
        t->dropped = 0;
    }
    std::ranges::sort(out.zones, {}, &ZoneEvent::begin_ns);
    out.frame_marks_ns = std::move(g_frames);
    g_frames = {};
    return out;
}

void frame_mark() noexcept {
#if defined(YR_ENABLE_TRACY)
    ___tracy_emit_frame_mark(nullptr);
#endif
    if (!g_active.load(std::memory_order_acquire)) {
        return;
    }
    const u64 t = now_ns() - g_origin_ns.load(std::memory_order_relaxed);
    const std::scoped_lock lock(g_mutex);
    if (g_frames.size() < g_frames.capacity()) {
        g_frames.push_back(t);
    }
}

const Site* intern_site(std::string_view name) {
    struct Interned {
        std::string name;
        Site site{};
    };
    static std::mutex mutex;
    static std::vector<std::unique_ptr<Interned>> sites; // never freed: zones keep Site pointers
    const std::scoped_lock lock(mutex);
    for (const auto& s : sites) {
        if (s->name == name) {
            return &s->site;
        }
    }
    auto entry = std::make_unique<Interned>();
    entry->name = std::string(name);
    entry->site = Site{entry->name.c_str(), "render_graph", "", 0u, 0u};
    sites.push_back(std::move(entry));
    return &sites.back()->site;
}

namespace detail {

ZoneToken zone_begin(const Site* site) noexcept {
    ZoneToken token{};
#if defined(YR_ENABLE_TRACY)
    const TracyCZoneCtx ctx =
        ___tracy_emit_zone_begin(reinterpret_cast<const ___tracy_source_location_data*>(site), 1);
    token.tracy_id = ctx.id;
    token.tracy_active = ctx.active;
#else
    (void)site;
#endif
    if (!g_active.load(std::memory_order_acquire)) {
        return token;
    }
    try {
        ThreadBuffer& b = thread_buffer();
        const u64 gen = g_generation.load(std::memory_order_relaxed);
        const std::scoped_lock buf_lock(b.mutex);
        if (b.generation != gen) {
            b.generation = gen;
            const u32 limit = g_max_per_thread.load(std::memory_order_relaxed);
            if (b.events.capacity() != limit) {
                std::vector<ZoneEvent>().swap(b.events); // the capacity is the per-thread limit
            }
            b.events.clear();
            b.events.reserve(limit);
            b.dropped = 0;
            b.depth = 0;
        }
        token.depth = b.depth++;
        token.recording = true;
        token.heap_allocs_begin = core::heap_counters().allocations;
        token.begin_ns = now_ns();
    } catch (...) {
        token.recording = false; // allocation failure: drop the zone, never throw from a hook
    }
    return token;
}

void zone_end(const Site* site, const ZoneToken& token) noexcept {
#if defined(YR_ENABLE_TRACY)
    if (token.tracy_active != 0) {
        ___tracy_emit_zone_end(TracyCZoneCtx{token.tracy_id, token.tracy_active});
    }
#endif
    if (!token.recording) {
        return;
    }
    const u64 end = now_ns();
    const u64 allocs_end = core::heap_counters().allocations;
    ThreadBuffer& b = thread_buffer();
    const std::scoped_lock buf_lock(b.mutex);
    if (b.depth > 0) {
        --b.depth;
    }
    if (b.generation != g_generation.load(std::memory_order_relaxed) || !g_active.load(std::memory_order_acquire)) {
        return;
    }
    if (b.events.size() >= b.events.capacity()) {
        ++b.dropped; // never grow while recording: keeps the heap counters of profiled frames clean
        return;
    }
    const u64 origin = g_origin_ns.load(std::memory_order_relaxed);
    b.events.push_back(ZoneEvent{
        .site = site,
        .begin_ns = token.begin_ns > origin ? token.begin_ns - origin : 0,
        .end_ns = end > origin ? end - origin : 0,
        .thread = b.index,
        .depth = token.depth,
        .heap_allocs = allocs_end - token.heap_allocs_begin,
    });
}

} // namespace detail

std::string to_chrome_trace_json(const Capture& capture) {
    std::string out;
    out.reserve(256 + capture.zones.size() * 128);
    out += "{\"displayTimeUnit\":\"ms\",\"traceEvents\":[";
    bool first = true;
    char num[96];
    for (const ZoneEvent& z : capture.zones) {
        if (z.site == nullptr) {
            continue;
        }
        out += first ? "" : ",";
        first = false;
        out += "{\"name\":\"";
        append_escaped(out, z.site->name);
        out += "\",\"cat\":\"cpu\",\"ph\":\"X\",\"pid\":1,";
        std::snprintf(num, sizeof(num), "\"tid\":%u,\"ts\":%.3f,\"dur\":%.3f", z.thread,
                      static_cast<f64>(z.begin_ns) / 1000.0,
                      static_cast<f64>(z.end_ns >= z.begin_ns ? z.end_ns - z.begin_ns : 0) / 1000.0);
        out += num;
        out += ",\"args\":{\"function\":\"";
        append_escaped(out, z.site->function);
        std::snprintf(num, sizeof(num), "\",\"heap_allocs\":%llu}}", static_cast<unsigned long long>(z.heap_allocs));
        out += num;
    }
    for (usize i = 0; i < capture.frame_marks_ns.size(); ++i) {
        out += first ? "" : ",";
        first = false;
        std::snprintf(num, sizeof(num),
                      "{\"name\":\"frame %zu\",\"ph\":\"i\",\"s\":\"g\",\"pid\":1,\"tid\":0,\"ts\":%.3f}", i,
                      static_cast<f64>(capture.frame_marks_ns[i]) / 1000.0);
        out += num;
    }
    out += "]}";
    return out;
}

} // namespace yr::profile
