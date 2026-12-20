// Item 208: greybox telemetry accumulators (telemetry.hpp).
#include "yunreal/narrative/telemetry.hpp"

#include <glaze/glaze.hpp>

#include <cmath>

namespace yr::narrative {

namespace {

bool cell_of(const TelemetryGrid& g, f32 x, f32 z, usize& out) noexcept {
    if (!std::isfinite(x) || !std::isfinite(z)) return false;
    const f32 fx = (x - g.origin[0]) / g.cell_m;
    const f32 fz = (z - g.origin[1]) / g.cell_m;
    if (fx < 0.0f || fz < 0.0f || fx >= static_cast<f32>(g.cells_x) || fz >= static_cast<f32>(g.cells_z)) return false;
    out = static_cast<usize>(fz) * g.cells_x + static_cast<usize>(fx);
    return true;
}

} // namespace

Result<void> telemetry_reset(TelemetryAccumulator& acc, const TelemetryGrid& grid) {
    if (!std::isfinite(grid.origin[0]) || !std::isfinite(grid.origin[1]) || !std::isfinite(grid.cell_m) ||
        !(grid.cell_m >= 0.05f) || grid.cell_m > 100.0f || grid.cells_x == 0 || grid.cells_z == 0 ||
        grid.cells_x > kMaxTelemetryCells || grid.cells_z > kMaxTelemetryCells) {
        return make_error(ErrorCode::InvalidArgument, "telemetry grid out of range",
                          "cell_m >= 0.05, 1..512 cells per axis, finite origin");
    }
    acc = {};
    acc.report.grid = grid;
    acc.report.dwell_s.assign(static_cast<usize>(grid.cells_x) * grid.cells_z, 0.0f);
    acc.report.gaze_s.assign(acc.report.dwell_s.size(), 0.0f);
    return {};
}

void telemetry_add(TelemetryAccumulator& acc, const TelemetrySample& s, f32 dt_s) {
    TelemetryReport& r = acc.report;
    if (r.dwell_s.empty() || !std::isfinite(dt_s) || dt_s < 0.0f) return;
    r.duration_s += dt_s;
    ++r.samples;
    usize c = 0;
    if (cell_of(r.grid, s.pos[0], s.pos[2], c)) r.dwell_s[c] += dt_s;
    if (s.gaze_hit) {
        ++r.gaze_hits;
        if (cell_of(r.grid, s.gaze[0], s.gaze[2], c)) r.gaze_s[c] += dt_s;
        if (!s.gaze_entity.empty() && (r.gaze_entity_s.size() < 4096 || r.gaze_entity_s.contains(s.gaze_entity))) {
            r.gaze_entity_s[s.gaze_entity] += dt_s;
        }
    }
    if (!s.location.empty() && (r.location_s.size() < 256 || r.location_s.contains(s.location))) {
        r.location_s[s.location] += dt_s;
    }
    if (acc.has_last) {
        const f32 dx = s.pos[0] - acc.last[0];
        const f32 dy = s.pos[1] - acc.last[1];
        const f32 dz = s.pos[2] - acc.last[2];
        const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (std::isfinite(d)) r.route_length_m += d;
    }
    acc.last = s.pos;
    acc.has_last = true;
    if (r.route.size() < kMaxTelemetryRoute) r.route.push_back({s.t, s.pos[0], s.pos[1], s.pos[2]});
}

Result<std::string> telemetry_json(const TelemetryReport& r) {
    std::string out;
    if (auto ec = glz::write_json(r, out); ec) {
        return make_error(ErrorCode::Unknown, "telemetry JSON write failed");
    }
    return out;
}

} // namespace yr::narrative
