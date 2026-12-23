#pragma once

#include "yunreal/core/handle.hpp"

#include <vector>

namespace yr::rhi {

template <typename Tag, typename ResourceType>
class ResourcePool {
public:
    struct Slot {
        ResourceType resource{};
        u32 generation = 1;
        bool active = false;
    };

    Handle<Tag> allocate(ResourceType resource) {
        u32 index = 0;
        if (!free_indices_.empty()) {
            index = free_indices_.back();
            free_indices_.pop_back();
        } else {
            index = static_cast<u32>(slots_.size());
            slots_.emplace_back();
        }

        auto& slot = slots_[index];
        slot.resource = std::move(resource);
        slot.active = true;
        return Handle<Tag>{index, slot.generation};
    }

    [[nodiscard]] ResourceType* get(Handle<Tag> handle) noexcept {
        if (handle.index >= slots_.size()) {
            return nullptr;
        }
        auto& slot = slots_[handle.index];
        if (!slot.active || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot.resource;
    }

    [[nodiscard]] const ResourceType* get(Handle<Tag> handle) const noexcept {
        if (handle.index >= slots_.size()) {
            return nullptr;
        }
        const auto& slot = slots_[handle.index];
        if (!slot.active || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot.resource;
    }

    void free(Handle<Tag> handle) noexcept {
        if (handle.index >= slots_.size()) {
            return;
        }
        auto& slot = slots_[handle.index];
        if (slot.active && slot.generation == handle.generation) {
            slot.resource = ResourceType{};
            slot.active = false;
            slot.generation++;
            free_indices_.push_back(handle.index);
        }
    }

    /// `fn(handle, resource)` for every live slot. `fn` must not allocate or free.
    template <typename Fn>
    void for_each(Fn&& fn) {
        for (u32 i = 0; i < slots_.size(); ++i) {
            if (slots_[i].active) fn(Handle<Tag>{i, slots_[i].generation}, slots_[i].resource);
        }
    }

    [[nodiscard]] u32 live_count() const noexcept {
        return static_cast<u32>(slots_.size() - free_indices_.size());
    }

    void clear() noexcept {
        slots_.clear();
        free_indices_.clear();
    }

private:
    std::vector<Slot> slots_;
    std::vector<u32> free_indices_;
};

} // namespace yr::rhi
