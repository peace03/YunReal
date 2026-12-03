#include "frame_pacer.hpp"

namespace yr::player {

FramePace pace_frame(u32 max_fps, i64 now_ns, i64 deadline_ns) noexcept {
    if (max_fps == 0u) {
        return {};
    }
    const i64 period = 1'000'000'000LL / static_cast<i64>(max_fps);
    if (deadline_ns == 0 || now_ns > deadline_ns + period) {
        return {.sleep_ns = 0, .next_deadline_ns = now_ns + period}; // first frame or far behind
    }
    const i64 sleep = deadline_ns > now_ns ? deadline_ns - now_ns : 0;
    return {.sleep_ns = sleep, .next_deadline_ns = deadline_ns + period};
}

} // namespace yr::player
