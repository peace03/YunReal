#pragma once
// Phase B2 frame-pacing log of the windowed game loop (input, simulation, hot-reload poll, render,
// present). Off unless YR_FRAME_LOG=<csv path> is set; YR_FRAME_LOG_FRAMES=<n> also ends the loop
// after n frames (automated runs). The CSV has one row per loop iteration and a summary line
// (p50 / p99 / max frame time, heap allocations per frame) is logged at exit.
#include "yunreal/core/types.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <vector>

namespace yr::player {

class FrameLog {
public:
    enum Phase : u32 { Input = 0, Simulation, HotReload, Render, Present, PhaseCount };

    FrameLog();
    ~FrameLog();
    FrameLog(const FrameLog&) = delete;
    FrameLog& operator=(const FrameLog&) = delete;

    [[nodiscard]] bool enabled() const noexcept { return !path_.empty(); }
    void begin_frame() noexcept;
    /// Ends `phase` (time since the previous mark).
    void mark(Phase phase) noexcept;
    void end_frame(u32 pipelines_created) noexcept;
    /// YR_FRAME_LOG_FRAMES reached.
    [[nodiscard]] bool done() const noexcept { return max_frames_ != 0 && rows_.size() >= max_frames_; }

private:
    struct Row {
        f32 frame_ms = 0.0f;
        std::array<f32, PhaseCount> phase_ms{};
        u32 heap_allocs = 0;
        u32 pipelines = 0;
    };
    void write() const;

    std::filesystem::path path_;
    u64 max_frames_ = 0;
    std::vector<Row> rows_;
    Row current_{};
    std::chrono::steady_clock::time_point frame_begin_{};
    std::chrono::steady_clock::time_point last_mark_{};
    u64 heap_begin_ = 0;
    bool previous_heap_tracking_ = false;
};

} // namespace yr::player
