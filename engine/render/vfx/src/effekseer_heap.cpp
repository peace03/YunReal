// Item 214 (Phase E4): Effekseer CPU heap accounting through its allocator hooks (sizes come back on free).

// Included in every build so the Effekseer-off translation unit still records a header dependency.
#include "effekseer_backend.hpp"

#if YR_HAS_EFFEKSEER

#include <Effekseer.h>

#include <atomic>
#include <cstdlib>
#include <malloc.h>
#include <mutex>

namespace yr::render::effekseer_detail {

namespace {

std::atomic<u64> g_heap_bytes{0};
std::atomic<u64> g_heap_peak{0};

void count_alloc(u64 n) {
    const u64 now = g_heap_bytes.fetch_add(n, std::memory_order_relaxed) + n;
    u64 peak = g_heap_peak.load(std::memory_order_relaxed);
    while (now > peak && !g_heap_peak.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
    }
}

} // namespace

void install_heap_hooks() {
    static std::once_flag once;
    std::call_once(once, [] {
        Effekseer::SetMallocFunc([](uint32_t size) -> void* {
            count_alloc(size);
            return std::malloc(size);
        });
        Effekseer::SetFreeFunc([](void* p, uint32_t size) {
            if (p) g_heap_bytes.fetch_sub(size, std::memory_order_relaxed);
            std::free(p);
        });
        Effekseer::SetAlignedMallocFunc([](uint32_t size, uint32_t alignment) -> void* {
            count_alloc(size);
            return _aligned_malloc(size, alignment);
        });
        Effekseer::SetAlignedFreeFunc([](void* p, uint32_t size) {
            if (p) g_heap_bytes.fetch_sub(size, std::memory_order_relaxed);
            _aligned_free(p);
        });
    });
}

u64 heap_bytes() noexcept { return g_heap_bytes.load(std::memory_order_relaxed); }
u64 heap_peak_bytes() noexcept { return g_heap_peak.load(std::memory_order_relaxed); }

} // namespace yr::render::effekseer_detail

#endif // YR_HAS_EFFEKSEER
