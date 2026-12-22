#include "yunreal/world_stream/deferred_destroy.hpp"

#include "yunreal/rhi/rhi_device.hpp"

#include <algorithm>

namespace yr::world_stream {

void DeferredDestroyQueue::push(Entry entry) {
    // Submission ids are monotonic; keep the front-only scan valid even if a caller passes an old one.
    if (!entries_.empty()) entry.timeline_value = (std::max)(entry.timeline_value, entries_.back().timeline_value);
    entries_.push_back(entry);
    ++retired_;
}

void DeferredDestroyQueue::retire(rhi::BufferHandle buffer, u64 timeline_value) {
    if (buffer.is_valid()) push({.timeline_value = timeline_value, .buffer = buffer});
}

void DeferredDestroyQueue::retire(rhi::TextureHandle texture, u64 timeline_value) {
    if (texture.is_valid()) push({.timeline_value = timeline_value, .texture = texture});
}

void DeferredDestroyQueue::destroy_front(rhi::IRhiDevice& device) {
    const Entry e = entries_.front();
    entries_.pop_front();
    if (e.buffer.is_valid()) device.destroy_buffer(e.buffer);
    if (e.texture.is_valid()) device.destroy_texture(e.texture);
    ++destroyed_;
}

u32 DeferredDestroyQueue::collect(rhi::IRhiDevice& device, u32 max_objects) {
    if (entries_.empty()) return 0;
    const u64 done = device.timeline_completed_value();
    u32 count = 0;
    while (count < max_objects && !entries_.empty() && entries_.front().timeline_value <= done) {
        destroy_front(device);
        ++count;
    }
    return count;
}

void DeferredDestroyQueue::flush(rhi::IRhiDevice& device) {
    if (entries_.empty()) return;
    device.wait_idle();
    while (!entries_.empty()) destroy_front(device);
}

DeferredDestroyStats DeferredDestroyQueue::stats() const noexcept {
    return {.pending = static_cast<u32>(entries_.size()),
            .retired = retired_,
            .destroyed = destroyed_,
            .oldest_timeline_value = entries_.empty() ? 0u : entries_.front().timeline_value};
}

} // namespace yr::world_stream
