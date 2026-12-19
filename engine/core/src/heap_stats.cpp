#include "yunreal/core/heap_stats.hpp"

#include <atomic>

namespace yr::core {

namespace {

// Separate cache lines: worker threads allocate concurrently.
struct alignas(64) PaddedCounter {
    std::atomic<u64> value{0};
};

PaddedCounter g_allocations;
PaddedCounter g_bytes;
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_installed{false};

} // namespace

HeapCounters heap_counters() noexcept {
    return HeapCounters{
        .allocations = g_allocations.value.load(std::memory_order_relaxed),
        .bytes = g_bytes.value.load(std::memory_order_relaxed),
    };
}

bool heap_tracking_installed() noexcept {
    return g_installed.load(std::memory_order_relaxed);
}

bool heap_tracking_enabled() noexcept {
    return g_enabled.load(std::memory_order_relaxed);
}

bool set_heap_tracking_enabled(bool enabled) noexcept {
    return g_enabled.exchange(enabled, std::memory_order_relaxed);
}

namespace detail {

void heap_note_allocation(usize bytes) noexcept {
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return;
    }
    g_allocations.value.fetch_add(1, std::memory_order_relaxed);
    g_bytes.value.fetch_add(bytes, std::memory_order_relaxed);
}

void heap_mark_installed() noexcept {
    g_installed.store(true, std::memory_order_relaxed);
}

} // namespace detail

} // namespace yr::core
