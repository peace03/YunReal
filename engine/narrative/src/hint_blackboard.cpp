// Item 208: relaxed-plan hint target and Blackboard escalation.
#include "yunreal/narrative/hint_blackboard.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yr::narrative {

namespace {

constexpr u32 kUnreached = std::numeric_limits<u32>::max();

// Monotone relaxation: meter conditions and forbids on facts still absent are ignored, facts only
// added. A node forbidding a fact already in s can never fire again (facts are add-only) and is
// left out, so hints never point at a locked-out ending. level[f] = first layer where fact f is
// reachable, node_level[n] = layer where node n fires.
struct Relaxed {
    std::vector<u32> fact_level;
    std::vector<u32> node_level;
};

Relaxed relax(const Graph& g, const State& s) {
    Relaxed r{std::vector<u32>(g.fact_names.size(), kUnreached), std::vector<u32>(g.nodes.size(), kUnreached)};
    for (u32 f = 0; f < g.fact_names.size(); ++f) {
        if (has_fact(s, f)) r.fact_level[f] = 0;
    }
    for (u32 layer = 0; layer <= g.nodes.size(); ++layer) {
        bool changed = false;
        std::vector<u32> newly;
        for (u32 i = 0; i < g.nodes.size(); ++i) {
            const CompiledNode& n = g.nodes[i];
            if (r.node_level[i] != kUnreached || has_fact(s, n.fact)) continue;
            if (std::ranges::any_of(n.forbids, [&](u32 f) { return has_fact(s, f); })) continue;
            const bool all = std::ranges::all_of(n.requires_all, [&](u32 f) { return r.fact_level[f] <= layer; });
            const bool any = n.requires_any.empty() ||
                             std::ranges::any_of(n.requires_any, [&](u32 f) { return r.fact_level[f] <= layer; });
            if (all && any) {
                r.node_level[i] = layer;
                newly.push_back(i);
                changed = true;
            }
        }
        for (u32 i : newly) {
            if (g.nodes[i].kind == NodeKind::Ending) continue; // an ending adds nothing usable
            for (u32 f : g.nodes[i].sets) r.fact_level[f] = std::min(r.fact_level[f], layer + 1);
        }
        if (!changed) break;
    }
    return r;
}

// Cheapest achiever of a fact absent from s (lowest node level, then index).
u32 achiever(const Graph& g, const Relaxed& r, u32 fact) {
    u32 best = kNoNode;
    for (u32 i = 0; i < g.nodes.size(); ++i) {
        if (r.node_level[i] == kUnreached || g.nodes[i].kind == NodeKind::Ending) continue;
        if (!std::ranges::binary_search(g.nodes[i].sets, fact)) continue;
        if (best == kNoNode || r.node_level[i] < r.node_level[best]) best = i;
    }
    return best;
}

u32 plan_toward(const Graph& g, const State& s, const Relaxed& r, u32 goal) {
    if (goal >= g.nodes.size() || r.node_level[goal] == kUnreached) return kNoNode;
    std::vector<u8> needed(g.nodes.size(), 0);
    std::vector<u32> stack{goal};
    needed[goal] = 1;
    while (!stack.empty()) {
        const u32 v = stack.back();
        stack.pop_back();
        const CompiledNode& n = g.nodes[v];
        auto need_fact = [&](u32 f) {
            if (has_fact(s, f)) return;
            const u32 a = achiever(g, r, f);
            if (a != kNoNode && needed[a] == 0) {
                needed[a] = 1;
                stack.push_back(a);
            }
        };
        for (u32 f : n.requires_all) need_fact(f);
        if (!n.requires_any.empty() && std::ranges::none_of(n.requires_any, [&](u32 f) { return has_fact(s, f); })) {
            u32 pick = n.requires_any.front();
            for (u32 f : n.requires_any) {
                if (r.fact_level[f] < r.fact_level[pick]) pick = f;
            }
            need_fact(pick);
        }
    }
    u32 best = kNoNode;
    for (u32 i = 0; i < g.nodes.size(); ++i) {
        if (needed[i] == 0 || !is_enabled(g, s, i)) continue;
        if (best == kNoNode || r.node_level[i] < r.node_level[best]) best = i;
    }
    return best;
}

f32 escalation_scale(const HintConfig& c, u32 failures) {
    const f32 scale = std::pow(c.failure_scale, static_cast<f32>(std::min(failures, 64u)));
    return std::max(c.min_scale, scale);
}

void recompute(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c) {
    const f32 scale = escalation_scale(c, bb.failures);
    u32 time_level = 0;
    for (f32 t : c.thresholds_s) {
        if (bb.idle_s >= t * scale) ++time_level;
    }
    const u32 scan_level = c.scans_per_level == 0 ? 0u : std::min(3u, bb.idle_scans / c.scans_per_level);
    const u32 level = std::max({bb.level, time_level, scan_level});
    if (level > bb.level) bb.escalations += level - bb.level;
    bb.level = std::min(level, 3u);
    bb.target = relaxed_plan_next(g, s);
    if (bb.target == kNoNode) bb.level = 0;
    if (bb.target != kNoNode) bb.location = g.def.nodes[bb.target].location;
}

} // namespace

u32 relaxed_plan_next(const Graph& g, const State& s, u32 goal) {
    if (s.ending != kNoNode) return kNoNode;
    const Relaxed r = relax(g, s);
    if (goal != kNoNode) return plan_toward(g, s, r, goal);
    if (const u32 t = plan_toward(g, s, r, g.goal_ending); t != kNoNode) return t;
    for (u32 e : g.endings) {
        if (e == g.goal_ending) continue;
        if (const u32 t = plan_toward(g, s, r, e); t != kNoNode) return t;
    }
    return kNoNode;
}

bool valid_hint_config(const HintConfig& c) noexcept {
    f32 prev = 0.0f;
    for (f32 t : c.thresholds_s) {
        if (!std::isfinite(t) || !(t > 0.0f) || t < prev || t > 1.0e6f) return false;
        prev = t;
    }
    return std::isfinite(c.failure_scale) && c.failure_scale > 0.0f && c.failure_scale <= 1.0f &&
           std::isfinite(c.min_scale) && c.min_scale > 0.0f && c.min_scale <= 1.0f && c.scans_per_level <= 1000;
}

void hint_tick(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c, f32 dt_s) {
    if (std::isfinite(dt_s) && dt_s > 0.0f) bb.idle_s = std::min(bb.idle_s + dt_s, 1.0e7f);
    recompute(g, s, bb, c);
}

void hint_on_progress(const Graph& g, const State& s, HintBlackboard& bb) {
    bb.idle_s = 0.0f;
    bb.idle_scans = 0;
    bb.failures = 0;
    bb.level = 0;
    ++bb.progress;
    bb.target = relaxed_plan_next(g, s);
    bb.location = bb.target != kNoNode ? g.def.nodes[bb.target].location : std::string{};
}

void hint_on_idle_scan(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c) {
    ++bb.idle_scans;
    recompute(g, s, bb, c);
}

void hint_on_failure(const Graph& g, const State& s, HintBlackboard& bb, const HintConfig& c) {
    ++bb.failures;
    recompute(g, s, bb, c);
}

std::string hint_text(const Graph& g, const HintBlackboard& bb) {
    if (bb.level == 0 || bb.target >= g.def.nodes.size()) return {};
    const NodeDef& n = g.def.nodes[bb.target];
    const usize i = bb.level - 1u;
    if (i < n.hints.size() && !n.hints[i].empty()) return n.hints[i];
    switch (bb.level) {
    case 1: return "Something here still does not add up.";
    case 2: return n.location.empty() ? std::string("Look around again.") : "Look again in the " + n.location + ".";
    default: return "Next: " + (n.title.empty() ? n.id : n.title);
    }
}

} // namespace yr::narrative
