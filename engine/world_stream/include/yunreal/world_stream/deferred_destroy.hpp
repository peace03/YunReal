#pragma once
// Item 236: GPU objects of a retired level, destroyed once the graphics queue's timeline semaphore
// passed the last submission that could read them. The render thread never waits: collect() reads
// the semaphore counter and frees what is done, a bounded number of objects per call.

#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <deque>

namespace yr::rhi {
class IRhiDevice;
}

namespace yr::world_stream {

struct DeferredDestroyStats {
    u32 pending = 0;
    u64 retired = 0;   ///< cumulative
    u64 destroyed = 0; ///< cumulative; retired == destroyed + pending always holds
    u64 oldest_timeline_value = 0;
};

class DeferredDestroyQueue {
public:
    /// `timeline_value`: IRhiDevice::last_submission_id() at the time of the call. Invalid handles
    /// are ignored. The caller drops its own copy: nothing may record the object afterwards.
    void retire(rhi::BufferHandle buffer, u64 timeline_value);
    void retire(rhi::TextureHandle texture, u64 timeline_value);

    /// Destroys objects whose timeline value completed, at most `max_objects`. Returns the count.
    u32 collect(rhi::IRhiDevice& device, u32 max_objects = 256);
    /// Shutdown: waits for the device and destroys everything.
    void flush(rhi::IRhiDevice& device);

    [[nodiscard]] DeferredDestroyStats stats() const noexcept;

private:
    struct Entry {
        u64 timeline_value = 0;
        rhi::BufferHandle buffer{};
        rhi::TextureHandle texture{};
    };
    void push(Entry entry);
    void destroy_front(rhi::IRhiDevice& device);

    std::deque<Entry> entries_; ///< timeline values never decrease front to back
    u64 retired_ = 0;
    u64 destroyed_ = 0;
};

} // namespace yr::world_stream
