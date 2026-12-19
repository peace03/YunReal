#pragma once

#include "yunreal/core/types.hpp"

namespace yr::core {

/// Process-wide heap allocation counters (Phase B2 frame-pacing QA). The counting operator new
/// lives in the `yr::heap_tracking` object library: only executables that link it (player,
/// editor, runtime tests) count anything; elsewhere heap_tracking_installed() is false and the
/// counters stay 0. Counting is off until set_heap_tracking_enabled(true), so an idle process pays
/// one relaxed load per allocation.
struct HeapCounters {
    u64 allocations = 0; ///< operator new calls (all threads) while tracking was enabled
    u64 bytes = 0;       ///< bytes requested by those calls
};

[[nodiscard]] HeapCounters heap_counters() noexcept;
[[nodiscard]] bool heap_tracking_installed() noexcept;
[[nodiscard]] bool heap_tracking_enabled() noexcept;
/// Nesting is not tracked: the last caller wins. Returns the previous state.
bool set_heap_tracking_enabled(bool enabled) noexcept;

namespace detail {
void heap_note_allocation(usize bytes) noexcept;
void heap_mark_installed() noexcept;
} // namespace detail

} // namespace yr::core
