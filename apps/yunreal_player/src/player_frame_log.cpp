#include "player_frame_log.hpp"

#include "yunreal/core/heap_stats.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>

namespace yr::player {

namespace {

[[nodiscard]] std::string env_string(const char* name) {
    std::string out;
#ifdef _MSC_VER
    char* value = nullptr;
    usize len = 0;
    if (_dupenv_s(&value, &len, name) == 0 && value != nullptr) {
        out = value;
    }
    std::free(value);
#else
    if (const char* value = std::getenv(name)) {
        out = value;
    }
#endif
    return out;
}

[[nodiscard]] f32 ms_between(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
    return std::chrono::duration<f32, std::milli>(b - a).count();
}

template <typename T>
[[nodiscard]] T nearest_rank(std::vector<T> v, f64 q) {
    if (v.empty()) {
        return T{};
    }
    std::ranges::sort(v);
    const auto n = static_cast<usize>(q * static_cast<f64>(v.size()) + 0.999999);
    return v[std::clamp<usize>(n, 1, v.size()) - 1];
}

} // namespace

FrameLog::FrameLog() {
    const std::string path = env_string("YR_FRAME_LOG");
    if (path.empty()) {
        return;
    }
    path_ = std::filesystem::path(path);
    max_frames_ = std::strtoull(env_string("YR_FRAME_LOG_FRAMES").c_str(), nullptr, 10);
    rows_.reserve(max_frames_ != 0 ? static_cast<usize>(max_frames_) : 100'000u);
    previous_heap_tracking_ = core::set_heap_tracking_enabled(true);
}

FrameLog::~FrameLog() {
    if (!enabled()) {
        return;
    }
    core::set_heap_tracking_enabled(previous_heap_tracking_);
    write();
}

void FrameLog::begin_frame() noexcept {
    if (!enabled()) {
        return;
    }
    current_ = Row{};
    frame_begin_ = std::chrono::steady_clock::now();
    last_mark_ = frame_begin_;
    heap_begin_ = core::heap_counters().allocations;
}

void FrameLog::mark(Phase phase) noexcept {
    if (!enabled()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    current_.phase_ms[phase] += ms_between(last_mark_, now);
    last_mark_ = now;
}

void FrameLog::end_frame(u32 pipelines_created) noexcept {
    if (!enabled() || rows_.size() >= rows_.capacity()) {
        return; // never grow while the game runs: the log must not cause the spikes it measures
    }
    current_.frame_ms = ms_between(frame_begin_, std::chrono::steady_clock::now());
    current_.heap_allocs = static_cast<u32>(core::heap_counters().allocations - heap_begin_);
    current_.pipelines = pipelines_created;
    rows_.push_back(current_);
}

void FrameLog::write() const {
    std::ofstream out(path_, std::ios::trunc);
    out << "frame,frame_ms,input_ms,sim_ms,hot_reload_ms,render_ms,present_ms,heap_allocs,pipelines\n";
    std::vector<f32> frame_ms;
    std::vector<u32> allocs;
    frame_ms.reserve(rows_.size());
    allocs.reserve(rows_.size());
    for (usize i = 0; i < rows_.size(); ++i) {
        const Row& r = rows_[i];
        out << std::format("{},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{},{}\n", i, r.frame_ms, r.phase_ms[Input],
                           r.phase_ms[Simulation], r.phase_ms[HotReload], r.phase_ms[Render], r.phase_ms[Present],
                           r.heap_allocs, r.pipelines);
        frame_ms.push_back(r.frame_ms);
        allocs.push_back(r.heap_allocs);
    }
    log_info(std::format("[frame_log] frames={} p50_ms={:.2f} p99_ms={:.2f} max_ms={:.2f} heap_allocs_p50={} "
                         "heap_allocs_p99={} -> {}",
                         rows_.size(), nearest_rank(frame_ms, 0.5), nearest_rank(frame_ms, 0.99),
                         nearest_rank(frame_ms, 1.0), nearest_rank(allocs, 0.5), nearest_rank(allocs, 0.99),
                         path_.string()));
}

} // namespace yr::player
