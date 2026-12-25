#pragma once

// Phase I-2: fixed-capacity object pool with generational handles. All storage is inline; spawn and
// release never touch the heap.

#include "yunreal/core/handle.hpp"
#include "yunreal/core/types.hpp"

#include <array>

namespace yr::combat {

struct PoolStats {
    u32 live = 0;
    u32 peak = 0;
    u64 spawned = 0;
    u64 recycled = 0; ///< oldest item overwritten because the pool was full
    u64 rejected = 0; ///< spawn refused because the pool was full
};

template <typename T, u32 N, typename Tag = T>
class Pool {
public:
    using HandleType = Handle<Tag>;

    Pool() noexcept { clear(); }

    /// recycle_oldest: a full pool overwrites its oldest item (cosmetic effects); otherwise the
    /// spawn fails and returns an invalid handle (gameplay objects).
    HandleType spawn(const T& value, bool recycle_oldest = false) noexcept {
        u32 index = 0;
        if (free_count_ > 0) {
            index = free_[--free_count_];
            ++stats_.live;
        } else if (recycle_oldest) {
            for (u32 i = 1; i < N; ++i) {
                if (order_[i] < order_[index]) index = i;
            }
            ++generation_[index];
            ++stats_.recycled;
        } else {
            ++stats_.rejected;
            return {};
        }
        items_[index] = value;
        alive_[index] = true;
        order_[index] = ++stats_.spawned;
        if (stats_.live > stats_.peak) stats_.peak = stats_.live;
        return {index, generation_[index]};
    }

    void release(u32 index) noexcept {
        if (index >= N || !alive_[index]) return;
        alive_[index] = false;
        ++generation_[index];
        free_[free_count_++] = index;
        --stats_.live;
    }

    [[nodiscard]] T* get(HandleType h) noexcept {
        return h.index < N && alive_[h.index] && generation_[h.index] == h.generation ? &items_[h.index] : nullptr;
    }

    /// fn(index, item) for every live item; releasing the visited item inside fn is allowed.
    template <typename Fn>
    void for_each(Fn&& fn) {
        for (u32 i = 0; i < N; ++i) {
            if (alive_[i]) fn(i, items_[i]);
        }
    }
    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (u32 i = 0; i < N; ++i) {
            if (alive_[i]) fn(i, items_[i]);
        }
    }

    void clear() noexcept {
        for (u32 i = 0; i < N; ++i) {
            if (alive_[i]) ++generation_[i];
            alive_[i] = false;
            free_[i] = N - 1 - i;
        }
        free_count_ = N;
        stats_ = {};
    }

    [[nodiscard]] const PoolStats& stats() const noexcept { return stats_; }
    [[nodiscard]] static constexpr u32 capacity() noexcept { return N; }

private:
    std::array<T, N> items_{};
    std::array<bool, N> alive_{};
    std::array<u32, N> generation_{};
    std::array<u64, N> order_{};
    std::array<u32, N> free_{};
    u32 free_count_ = 0;
    PoolStats stats_{};
};

} // namespace yr::combat
