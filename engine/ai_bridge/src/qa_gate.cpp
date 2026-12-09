#include "qa_gate.hpp"

#include <algorithm>
#include <cmath>

namespace yr::ai_bridge::qa_gate {

namespace {

constexpr usize kMaxText = 96;

void clip(std::string& s) {
    if (s.size() > kMaxText) {
        s.resize(kMaxText - 3);
        s += "...";
    }
}

[[nodiscard]] Result<std::string> write(const GateReport& r) {
    std::string out;
    if (glz::write_json(r, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the QA gate response.");
    }
    return out;
}

} // namespace

f64 round4(f64 v) noexcept {
    return std::isfinite(v) ? std::round(v * 1e4) / 1e4 : 0.0;
}

Result<bool> parse_output_mode(std::string_view mode) {
    if (mode.empty() || mode == "full") {
        return false;
    }
    if (mode == "gate") {
        return true;
    }
    return make_error(ErrorCode::InvalidArgument, "output_mode must be \"full\" or \"gate\".");
}

Result<std::string> serialize_gate(GateReport report, u32 max_issues) {
    report.status = report.passed ? "pass" : "fail";
    for (auto& f : report.failures) {
        f.value = round4(f.value);
        f.limit = round4(f.limit);
        clip(f.code);
        clip(f.metric);
        if (f.target) {
            clip(*f.target);
        }
        if (f.fix) {
            clip(*f.fix);
        }
    }
    const usize total_failures = report.failures.size();
    const usize total_patches = report.suggested_patches.size();
    max_issues = (std::max)(max_issues, 1u);
    if (report.failures.size() > max_issues) {
        report.failures.resize(max_issues);
    }
    for (;;) {
        report.omitted_count = static_cast<u32>(total_failures - report.failures.size());
        report.omitted_patches = report.suggested_patches.size() < total_patches
                                     ? std::optional<u32>(static_cast<u32>(total_patches - report.suggested_patches.size()))
                                     : std::nullopt;
        auto text = write(report);
        if (!text || text->size() <= kGateMaxBytes) {
            return text;
        }
        // Over budget: shrink max_issues (halve the failures) first, then the patches.
        if (report.failures.size() > 1) {
            report.failures.resize((report.failures.size() + 1) / 2);
        } else if (!report.suggested_patches.empty()) {
            report.suggested_patches.resize(report.suggested_patches.size() / 2);
        } else if (!report.failures.empty()) {
            report.failures.clear();
        } else {
            return text; // an empty gate is far below the budget
        }
    }
}

} // namespace yr::ai_bridge::qa_gate
