#pragma once
// Item 208: Blackboard hint escalation (0 none -> 1 nudge -> 2 direction -> 3 explicit).
//
// The blackboard keeps the keys a hint director reads: seconds without progress, scans that found
// nothing new, failed deduction attempts and the current location. The level rises with idle time
// (thresholds shrink by `failure_scale` per failed attempt, floored at `min_scale`) or with idle
// scans, never falls while the player is stuck, and resets to 0 on progress (a new fact). The
// target is relaxed_plan_next() of the current state. Pure and deterministic.
#include "yunreal/narrative/narrative_graph.hpp"

#include <array>
#include <string>

namespace yr::narrative {

struct HintConfig {
    std::array<f32, 3> thresholds_s{45.0f, 90.0f, 150.0f};
    f32 failure_scale = 0.8f;
    f32 min_scale = 0.4f;
    u32 scans_per_level = 3;              ///< idle scans that raise the level by one (0 = off)
};

struct HintBlackboard {
    f32 idle_s = 0.0f;
    u32 idle_scans = 0;
    u32 failures = 0;
    u32 level = 0;
    u32 target = kNoNode;
    u64 progress = 0;                     ///< facts gained so far
    u32 escalations = 0;                  ///< level increases since the start
    std::string location;
};

/// Valid config: finite, positive, non-decreasing thresholds, scales in (0, 1].
[[nodiscard]] bool valid_hint_config(const HintConfig& c) noexcept;
/// Advances time and recomputes level / target.
void hint_tick(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c, f32 dt_s);
/// A node fired: resets the level (new facts = progress).
void hint_on_progress(const Graph& g, const State& s, HintBlackboard& bb);
/// A scan or search that found nothing new.
void hint_on_idle_scan(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c);
/// A wrong deduction connection / rejected dialogue attempt.
void hint_on_failure(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c);
/// The hint line for the current level (node hint, or a generated line from the node title /
/// location); empty at level 0 or without a target.
[[nodiscard]] std::string hint_text(const Graph& g, const HintBlackboard& bb);

} // namespace yr::narrative
