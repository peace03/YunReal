#include "yunreal/runtime/playtest_runner.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#ifdef YR_RUNTIME_HAS_SCRIPT
#include "yunreal/script/script_engine.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

namespace yr::runtime {

namespace {

constexpr u32 kMaxPlaytestSteps = 10'000u;
constexpr std::size_t kMaxRecentLogs = 32;

f32 distance3(const std::array<f32, 3>& a, const std::array<f32, 3>& b) {
    const f32 dx = a[0] - b[0];
    const f32 dy = a[1] - b[1];
    const f32 dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

/// Attaches a capture sink to the shared logger for the lifetime of the guard, so script
/// `ctx.log` / `console.log` lines (routed through yr::log_info) land in `lines`.
// ponytail: mutates the shared logger's sink list unsynchronised; fine while playtests run on
// the thread that owns the runtime, switch to a dist_sink if logging goes multi-threaded.
class LogCapture {
public:
    explicit LogCapture(std::vector<std::string>& lines)
        : logger_(get_logger()),
          sink_(std::make_shared<spdlog::sinks::callback_sink_mt>(
              [&lines](const spdlog::details::log_msg& msg) {
                  lines.emplace_back(msg.payload.data(), msg.payload.size());
              })) {
        logger_->sinks().push_back(sink_);
    }
    ~LogCapture() { std::erase(logger_->sinks(), sink_); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

private:
    std::shared_ptr<spdlog::logger> logger_;
    std::shared_ptr<spdlog::sinks::sink> sink_;
};

} // namespace

Result<ReplayScript> load_replay_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return make_error(ErrorCode::IoError, "Failed to open replay file", path.string());
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    ReplayScript replay{};
    if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(replay, text)) {
        return make_error(ErrorCode::ParseError, "Invalid replay file " + path.string(),
                          glz::format_error(ec, text));
    }
    return replay;
}

Result<void> save_replay_file(const std::filesystem::path& path, const ReplayScript& replay) {
    std::string text;
    if (glz::write<glz::opts{.prettify = true}>(replay, text)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize replay", path.string());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out || !out.write(text.data(), static_cast<std::streamsize>(text.size()))) {
        return make_error(ErrorCode::IoError, "Failed to write replay file", path.string());
    }
    return {};
}

Result<PlaytestReport> run_headless_playtest(EngineRuntime& runtime,
                                             const PlaytestConfig& config) {
    if (config.max_steps == 0u || config.max_steps > kMaxPlaytestSteps) {
        return make_error(ErrorCode::InvalidArgument, "max_steps must be in [1, 10000].");
    }
    const flecs::entity tracked = runtime.world().raw().lookup(config.tracked_entity_id.c_str());
    if (config.tracked_entity_id.empty() || !tracked.is_valid() ||
        !tracked.has<ecs::Transform>()) {
        return make_error(ErrorCode::NotFound, "Tracked entity with Transform not found",
                          config.tracked_entity_id);
    }
    auto position = [&] { return tracked.get<ecs::Transform>().position; };

    std::vector<ReplayInputEvent> events = config.replay.events;
    std::ranges::stable_sort(events, {}, &ReplayInputEvent::step);

    PlaytestReport report{};
    report.start_position = position();
    std::array<f32, 3> prev = report.start_position;

    u32 window_steps = 0;
    f32 window_distance = 0.0f;
    std::size_t next_event = 0;
    std::vector<std::string> keys;
    std::vector<std::string> logs;
    std::size_t scanned_logs = 0;

#ifdef YR_RUNTIME_HAS_SCRIPT
    script::IScriptEngine* scripts = runtime.script_engine();
#endif
    // Release keys on every exit path so later interactive stepping starts clean.
    struct KeyRelease {
        EngineRuntime& rt;
        ~KeyRelease() {
#ifdef YR_RUNTIME_HAS_SCRIPT
            if (auto* s = rt.script_engine()) {
                s->set_pressed_keys({});
            }
#endif
        }
    } key_release{runtime};
    LogCapture capture(logs);

    for (u32 s = 0; s < config.max_steps; ++s) {
        bool keys_changed = false;
        while (next_event < events.size() && events[next_event].step <= s) {
            keys = events[next_event++].keys_down;
            keys_changed = true;
        }
#ifdef YR_RUNTIME_HAS_SCRIPT
        if (scripts && (keys_changed || s == 0u)) {
            scripts->set_pressed_keys(keys);
        }
#else
        (void)keys_changed;
#endif

        auto step = runtime.step_simulation(1, config.fixed_dt, config.seed);
        if (!step) {
            return std::unexpected(step.error());
        }
        report.physics_state_hash = step->physics_state_hash;
        report.completed_steps = s + 1u;

        const std::array<f32, 3> now = position();
        const f32 moved = distance3(prev, now);
        report.total_distance += moved;
        prev = now;

        if (keys.empty()) {
            window_steps = 0;
            window_distance = 0.0f;
        } else {
            window_distance += moved;
            if (++window_steps >= config.stuck_window_steps) {
                if (window_distance < config.stuck_min_distance) {
                    ++report.stuck_event_count;
                    report.stuck_steps.push_back(report.completed_steps);
                }
                window_steps = 0;
                window_distance = 0.0f;
            }
        }

        if (!config.goal_log_substring.empty()) {
            for (; scanned_logs < logs.size(); ++scanned_logs) {
                if (logs[scanned_logs].contains(config.goal_log_substring)) {
                    report.goal_reached = true;
                }
            }
            if (report.goal_reached) {
                report.goal_step = report.completed_steps;
                break;
            }
        }
    }

    report.final_position = prev;
    report.elapsed_seconds = static_cast<f32>(report.completed_steps) * config.fixed_dt;
    const std::size_t keep = (std::min)(logs.size(), kMaxRecentLogs);
    report.recent_logs.assign(std::make_move_iterator(logs.end() - static_cast<std::ptrdiff_t>(keep)),
                              std::make_move_iterator(logs.end()));
    return report;
}

} // namespace yr::runtime
