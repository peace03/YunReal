#pragma once

#include "yunreal/core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

/// Lightweight CPU profiling hooks (Phase B2).
///
///   YR_PROFILE_SCOPE("pbr_record");   // a named zone until the end of the enclosing block
///   yr::profile::frame_mark();         // once per presented / profiled frame
///
/// Built-in backend: zones are recorded only while a capture is active (begin_capture /
/// end_capture, e.g. MCP `render.trace_frames`), so an idle zone costs one relaxed atomic load.
/// The result can be written as a Chrome trace (chrome://tracing, ui.perfetto.dev).
/// Tracy backend: configure with -DYR_ENABLE_TRACY=ON and every zone / frame mark also goes to
/// the Tracy profiler (BSD-3, THIRD_PARTY_LICENSES.md); only profile.cpp sees Tracy.
namespace yr::profile {

/// One static description per YR_PROFILE_SCOPE site. Layout matches Tracy's
/// ___tracy_source_location_data so the Tracy backend can use it in place.
struct Site {
    const char* name;
    const char* function;
    const char* file;
    u32 line;
    u32 color;
};

struct ZoneEvent {
    const Site* site = nullptr;
    u64 begin_ns = 0; ///< steady clock, relative to the capture start
    u64 end_ns = 0;
    u32 thread = 0;   ///< small per-thread index (first zone order)
    u32 depth = 0;    ///< nesting depth on that thread
    u64 heap_allocs = 0; ///< process-wide operator new calls during the zone (heap_stats.hpp)
};

struct Capture {
    std::vector<ZoneEvent> zones;
    std::vector<u64> frame_marks_ns; ///< frame_mark() times, relative to the capture start
    u64 dropped = 0;                 ///< zones past the per-thread limit
};

[[nodiscard]] bool tracy_enabled() noexcept;
[[nodiscard]] bool capture_active() noexcept;
/// Starts recording zones from every thread; clears an earlier capture. max_zones_per_thread bounds memory.
void begin_capture(u32 max_zones_per_thread = 1u << 16);
/// Stops recording and returns everything recorded since begin_capture (zones sorted by begin time).
[[nodiscard]] Capture end_capture();
void frame_mark() noexcept;

/// Chrome trace JSON ("traceEvents" complete events + frame instants).
[[nodiscard]] std::string to_chrome_trace_json(const Capture& capture);

namespace detail {
struct ZoneToken {
    u64 begin_ns = 0;
    u64 heap_allocs_begin = 0;
    bool recording = false;
    u32 depth = 0;
    u32 tracy_id = 0;     ///< TracyCZoneCtx (Tracy backend only)
    i32 tracy_active = 0;
};
[[nodiscard]] ZoneToken zone_begin(const Site* site) noexcept;
void zone_end(const Site* site, const ZoneToken& token) noexcept;
} // namespace detail

/// A zone from construction to end() (or destruction). site == nullptr = no zone.
class ScopedZone {
public:
    explicit ScopedZone(const Site* site) noexcept
        : site_(site), token_(site != nullptr ? detail::zone_begin(site) : detail::ZoneToken{}) {}
    ~ScopedZone() { end(); }
    void end() noexcept {
        if (token_.recording || token_.tracy_active != 0) {
            detail::zone_end(site_, token_);
            token_ = {};
        }
    }
    ScopedZone(const ScopedZone&) = delete;
    ScopedZone& operator=(const ScopedZone&) = delete;

private:
    const Site* site_;
    detail::ZoneToken token_;
};

/// A Site for a run-time name (render graph pass), created once per distinct name and kept for
/// the process lifetime. Only call it while zones are wanted:
///   profile::ScopedZone z(profile::zones_wanted() ? profile::intern_site(name) : nullptr);
[[nodiscard]] const Site* intern_site(std::string_view name);
/// capture_active() or the Tracy backend.
[[nodiscard]] inline bool zones_wanted() noexcept {
    return tracy_enabled() || capture_active();
}

} // namespace yr::profile

#define YR_PROFILE_CONCAT_INNER(a, b) a##b
#define YR_PROFILE_CONCAT(a, b) YR_PROFILE_CONCAT_INNER(a, b)
/// Zone variable `var` from here until var.end() or the end of the block.
#define YR_PROFILE_ZONE(var, name_literal)                                                                 \
    static constexpr ::yr::profile::Site YR_PROFILE_CONCAT(yr_profile_site_, __LINE__){                    \
        name_literal, __FUNCTION__, __FILE__, static_cast<::yr::u32>(__LINE__), 0u};                       \
    ::yr::profile::ScopedZone var {                                                                        \
        &YR_PROFILE_CONCAT(yr_profile_site_, __LINE__)                                                     \
    }
#define YR_PROFILE_SCOPE(name_literal)                                                                     \
    static constexpr ::yr::profile::Site YR_PROFILE_CONCAT(yr_profile_site_, __LINE__){                    \
        name_literal, __FUNCTION__, __FILE__, static_cast<::yr::u32>(__LINE__), 0u};                       \
    const ::yr::profile::ScopedZone YR_PROFILE_CONCAT(yr_profile_zone_, __LINE__) {                        \
        &YR_PROFILE_CONCAT(yr_profile_site_, __LINE__)                                                     \
    }
