#pragma once

// Common QA gate response shared by camera.frame_qa and mesh.lint (output_mode "gate"): a
// pass / fail verdict with a few structured failures and RFC 6902 style suggested patches,
// squeezed below a fixed byte budget so an AI client can read it cheaply.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <glaze/glaze.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ai_bridge::qa_gate {

inline constexpr usize kGateMaxBytes = 1800;
inline constexpr u32 kDefaultMaxIssues = 8;

struct GateFailure {
    std::string code;
    std::string metric;
    f64 value = 0.0;
    f64 limit = 0.0;
    std::optional<std::string> target;
    std::optional<std::string> fix;
};

/// RFC 6902 operation against the tool's own request (or the live scene, see `path`).
struct GatePatchOp {
    std::string op;
    std::string path;
    std::optional<glz::raw_json> value;
};

struct GateReport {
    bool passed = true;
    std::string status = "pass"; ///< "pass" | "fail"
    std::vector<GateFailure> failures;
    u32 omitted_count = 0;       ///< failures that did not fit
    std::vector<GatePatchOp> suggested_patches;
    std::optional<u32> omitted_patches;
};

/// "full" (default) or "gate".
[[nodiscard]] Result<bool> parse_output_mode(std::string_view mode);

/// Serializes at most `max_issues` failures and shrinks failures, then patches, until the JSON is
/// at most kGateMaxBytes. The report is rounded (4 decimals) and long texts are clipped first.
[[nodiscard]] Result<std::string> serialize_gate(GateReport report, u32 max_issues = kDefaultMaxIssues);

/// Rounds to 4 decimals so doubles print short.
[[nodiscard]] f64 round4(f64 v) noexcept;

/// `["a","b"]` / numbers as a raw JSON value.
template <class T>
[[nodiscard]] std::optional<glz::raw_json> raw_value(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) {
        return std::nullopt;
    }
    return glz::raw_json{std::move(out)};
}

} // namespace yr::ai_bridge::qa_gate
