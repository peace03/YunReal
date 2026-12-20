#pragma once
// Item 208: greybox telemetry accumulators (route, dwell heatmap, gaze heatmap, gaze per target).
//
// Samples come at a fixed rate from the runtime: the tracked position (feet) and, when the gaze
// ray hit something, the hit point and the hit entity name. Cells are square on the XZ plane over
// [origin, origin + cells * cell_m). Pure; the runtime owns the physics ray.
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace yr::narrative {

inline constexpr u32 kMaxTelemetryCells = 512;      ///< per axis
inline constexpr u32 kMaxTelemetryRoute = 200'000;  ///< route samples kept

struct TelemetryGrid {
    std::array<f32, 2> origin{-8.0f, -8.0f};       ///< world XZ of cell (0, 0)
    f32 cell_m = 0.5f;
    u32 cells_x = 32;
    u32 cells_z = 32;
};

struct TelemetrySample {
    f32 t = 0.0f;
    std::array<f32, 3> pos{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> gaze{0.0f, 0.0f, 0.0f};
    bool gaze_hit = false;
    std::string gaze_entity;
    std::string location;
};

/// Report (Glaze aggregate): heatmaps are row-major [z][x] seconds.
struct TelemetryReport {
    TelemetryGrid grid{};
    f32 duration_s = 0.0f;
    u32 samples = 0;
    u32 gaze_hits = 0;
    f32 route_length_m = 0.0f;
    std::vector<f32> dwell_s;
    std::vector<f32> gaze_s;
    std::map<std::string, f32> gaze_entity_s;
    std::map<std::string, f32> location_s;
    std::vector<std::array<f32, 4>> route;          ///< t, x, y, z (every sample, capped)
};

struct TelemetryAccumulator {
    TelemetryReport report{};
    bool has_last = false;
    std::array<f32, 3> last{0.0f, 0.0f, 0.0f};
};

[[nodiscard]] Result<void> telemetry_reset(TelemetryAccumulator& acc, const TelemetryGrid& grid);
/// Adds one sample covering `dt_s` seconds.
void telemetry_add(TelemetryAccumulator& acc, const TelemetrySample& s, f32 dt_s);
[[nodiscard]] Result<std::string> telemetry_json(const TelemetryReport& r);

} // namespace yr::narrative
