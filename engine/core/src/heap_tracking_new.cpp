// Counting global operator new/delete (object library `yr::heap_tracking`, see heap_stats.hpp).
// Link it into an executable only: replacing the global allocation functions is a whole-program
// decision. Every replaceable form is defined so new/delete pairs always meet the same allocator.
#include "yunreal/core/heap_stats.hpp"

#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace {

[[nodiscard]] void* counted_alloc(std::size_t size) noexcept {
    yr::core::detail::heap_note_allocation(size);
    return std::malloc(size == 0 ? 1 : size);
}

[[nodiscard]] void* counted_alloc_aligned(std::size_t size, std::align_val_t align) noexcept {
    yr::core::detail::heap_note_allocation(size);
    const auto a = static_cast<std::size_t>(align);
#if defined(_MSC_VER)
    return _aligned_malloc(size == 0 ? 1 : size, a);
#else
    return std::aligned_alloc(a, ((size == 0 ? 1 : size) + a - 1) / a * a);
#endif
}

void release_aligned(void* p) noexcept {
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

[[nodiscard]] void* alloc_or_throw(std::size_t size) {
    for (;;) {
        if (void* p = counted_alloc(size)) {
            return p;
        }
        std::new_handler h = std::get_new_handler();
        if (!h) {
            throw std::bad_alloc();
        }
        h();
    }
}

[[nodiscard]] void* alloc_aligned_or_throw(std::size_t size, std::align_val_t align) {
    for (;;) {
        if (void* p = counted_alloc_aligned(size, align)) {
            return p;
        }
        std::new_handler h = std::get_new_handler();
        if (!h) {
            throw std::bad_alloc();
        }
        h();
    }
}

const bool g_registered = [] {
    yr::core::detail::heap_mark_installed();
    return true;
}();

} // namespace

void* operator new(std::size_t size) { return alloc_or_throw(size); }
void* operator new[](std::size_t size) { return alloc_or_throw(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return counted_alloc(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return counted_alloc(size); }
void* operator new(std::size_t size, std::align_val_t a) { return alloc_aligned_or_throw(size, a); }
void* operator new[](std::size_t size, std::align_val_t a) { return alloc_aligned_or_throw(size, a); }
void* operator new(std::size_t size, std::align_val_t a, const std::nothrow_t&) noexcept {
    return counted_alloc_aligned(size, a);
}
void* operator new[](std::size_t size, std::align_val_t a, const std::nothrow_t&) noexcept {
    return counted_alloc_aligned(size, a);
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { release_aligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { release_aligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { release_aligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { release_aligned(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { release_aligned(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { release_aligned(p); }
