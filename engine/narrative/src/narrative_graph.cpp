// Item 208: narrative graph compile / validate / step (semantics in narrative_graph.hpp).
#include "yunreal/narrative/narrative_graph.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace yr::narrative {

namespace {

constexpr usize kMaxNameLength = 96;

bool valid_name(std::string_view n) noexcept {
    if (n.empty() || n.size() > kMaxNameLength) return false;
    return std::ranges::all_of(n, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

Result<NodeKind> parse_kind(std::string_view k) {
    if (k == "clue") return NodeKind::Clue;
    if (k == "deduction") return NodeKind::Deduction;
    if (k == "dialogue") return NodeKind::Dialogue;
    if (k == "event") return NodeKind::Event;
    if (k == "ending") return NodeKind::Ending;
    return make_error(ErrorCode::InvalidArgument, "narrative node kind must be clue|deduction|dialogue|event|ending",
                      std::string(k));
}

struct Compiler {
    Graph& g;
    std::unordered_map<std::string, u32> meter_index;

    Result<u32> fact(const std::string& name, const std::string& node) const {
        const auto it = g.fact_index.find(name);
        if (it == g.fact_index.end()) {
            return make_error(ErrorCode::InvalidArgument, "narrative node references an unknown fact",
                              node + " -> " + name);
        }
        return it->second;
    }

    Result<std::vector<u32>> facts(const std::vector<std::string>& names, const std::string& node) const {
        if (names.size() > kMaxListEntries) {
            return make_error(ErrorCode::InvalidArgument, "narrative node list too long", node);
        }
        std::vector<u32> out;
        for (const std::string& n : names) {
            auto f = fact(n, node);
            if (!f) return std::unexpected(f.error());
            out.push_back(*f);
        }
        std::ranges::sort(out);
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    template <typename Term>
    Result<std::vector<MeterTerm>> meters(const std::vector<Term>& terms, const std::string& node) const {
        if (terms.size() > kMaxListEntries) {
            return make_error(ErrorCode::InvalidArgument, "narrative node meter list too long", node);
        }
        std::vector<MeterTerm> out;
        for (const Term& t : terms) {
            const auto it = meter_index.find(t.meter);
            if (it == meter_index.end()) {
                return make_error(ErrorCode::InvalidArgument, "narrative node references an unknown meter",
                                  node + " -> " + t.meter);
            }
            i32 v = 0;
            if constexpr (std::is_same_v<Term, MeterDelta>) {
                v = t.delta;
            } else {
                v = t.value;
            }
            if (v > kMaxMeterMagnitude || v < -kMaxMeterMagnitude) {
                return make_error(ErrorCode::InvalidArgument, "narrative meter value out of range", node);
            }
            out.push_back({it->second, v});
        }
        return out;
    }
};

// Cycle check over requires_all / requires_any edges between node facts (Kahn).
Result<void> check_acyclic(const Graph& g) {
    const usize n = g.nodes.size();
    std::vector<std::vector<u32>> out(n);
    std::vector<u32> indeg(n, 0);
    for (u32 i = 0; i < n; ++i) {
        auto add = [&](u32 f) {
            if (f < n && f != i) {
                out[f].push_back(i);
                ++indeg[i];
            }
        };
        for (u32 f : g.nodes[i].requires_all) add(f);
        for (u32 f : g.nodes[i].requires_any) add(f);
        if (std::ranges::find(g.nodes[i].requires_all, i) != g.nodes[i].requires_all.end()) {
            return make_error(ErrorCode::InvalidArgument, "narrative node requires itself", g.def.nodes[i].id);
        }
    }
    std::vector<u32> queue;
    for (u32 i = 0; i < n; ++i) {
        if (indeg[i] == 0) queue.push_back(i);
    }
    usize seen = 0;
    while (seen < queue.size()) {
        const u32 v = queue[seen++];
        for (u32 w : out[v]) {
            if (--indeg[w] == 0) queue.push_back(w);
        }
    }
    if (seen != n) {
        for (u32 i = 0; i < n; ++i) {
            if (indeg[i] != 0) {
                return make_error(ErrorCode::InvalidArgument, "narrative graph has a requires cycle", g.def.nodes[i].id);
            }
        }
    }
    return {};
}

} // namespace

Result<Graph> compile_graph(GraphDef def) {
    if (def.schema != "yunreal.narrative/1") {
        return make_error(ErrorCode::SchemaValidationError, "narrative schema must be yunreal.narrative/1", def.schema);
    }
    if (def.nodes.empty() || def.nodes.size() > kMaxNodes || def.facts.size() + def.nodes.size() > kMaxFacts ||
        def.meters.size() > kMaxMeters) {
        return make_error(ErrorCode::InvalidArgument, "narrative graph size out of range",
                          std::to_string(def.nodes.size()) + " nodes");
    }
    Graph g;
    g.def = std::move(def);
    Compiler c{g, {}};
    auto add_fact = [&](const std::string& name) -> Result<void> {
        if (!valid_name(name)) return make_error(ErrorCode::InvalidArgument, "invalid narrative fact / node id", name);
        if (!g.fact_index.emplace(name, static_cast<u32>(g.fact_names.size())).second) {
            return make_error(ErrorCode::InvalidArgument, "duplicate narrative fact / node id", name);
        }
        g.fact_names.push_back(name);
        return {};
    };
    for (const NodeDef& n : g.def.nodes) {
        if (auto r = add_fact(n.id); !r) return std::unexpected(r.error());
    }
    for (const std::string& f : g.def.facts) {
        if (auto r = add_fact(f); !r) return std::unexpected(r.error());
    }
    for (u32 i = 0; i < g.def.meters.size(); ++i) {
        const MeterDef& m = g.def.meters[i];
        if (!valid_name(m.id) || !c.meter_index.emplace(m.id, i).second ||
            m.initial > kMaxMeterMagnitude || m.initial < -kMaxMeterMagnitude) {
            return make_error(ErrorCode::InvalidArgument, "invalid or duplicate narrative meter", m.id);
        }
    }
    for (u32 i = 0; i < g.def.nodes.size(); ++i) {
        const NodeDef& d = g.def.nodes[i];
        auto kind = parse_kind(d.kind);
        if (!kind) return std::unexpected(kind.error());
        if (d.hints.size() > 3) return make_error(ErrorCode::InvalidArgument, "narrative node has > 3 hints", d.id);
        CompiledNode cn;
        cn.kind = *kind;
        cn.fact = i;
        auto ra = c.facts(d.requires_all, d.id);
        auto ry = c.facts(d.requires_any, d.id);
        auto fb = c.facts(d.forbids, d.id);
        auto st = c.facts(d.sets, d.id);
        auto mn = c.meters(d.meter_min, d.id);
        auto mx = c.meters(d.meter_max, d.id);
        auto ad = c.meters(d.meter_add, d.id);
        for (const auto* r : {&ra, &ry, &fb, &st}) {
            if (!*r) return std::unexpected(r->error());
        }
        for (const auto* r : {&mn, &mx, &ad}) {
            if (!*r) return std::unexpected(r->error());
        }
        cn.requires_all = std::move(*ra);
        cn.requires_any = std::move(*ry);
        cn.forbids = std::move(*fb);
        cn.sets = std::move(*st);
        cn.sets.push_back(i);
        std::ranges::sort(cn.sets);
        cn.sets.erase(std::unique(cn.sets.begin(), cn.sets.end()), cn.sets.end());
        cn.meter_min = std::move(*mn);
        cn.meter_max = std::move(*mx);
        cn.meter_add = std::move(*ad);
        if (cn.kind == NodeKind::Ending) g.endings.push_back(i);
        g.nodes.push_back(std::move(cn));
    }
    if (g.endings.empty()) {
        return make_error(ErrorCode::InvalidArgument, "narrative graph needs at least one ending node", g.def.id);
    }
    if (!g.def.goal_ending.empty()) {
        const u32 goal = find_node(g, g.def.goal_ending);
        if (goal == kNoNode || g.nodes[goal].kind != NodeKind::Ending) {
            return make_error(ErrorCode::InvalidArgument, "goal_ending must name an ending node", g.def.goal_ending);
        }
        g.goal_ending = goal;
    } else {
        g.goal_ending = g.endings.front();
    }
    if (auto r = check_acyclic(g); !r) return std::unexpected(r.error());
    return g;
}

Result<Graph> load_graph_json(std::string_view json) {
    GraphDef def;
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(def, json); ec) {
        return make_error(ErrorCode::ParseError, "narrative graph JSON parse failed", glz::format_error(ec, json));
    }
    return compile_graph(std::move(def));
}

Result<Graph> load_graph_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "narrative graph file not found", path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return load_graph_json(ss.str());
}

Result<std::string> write_graph_json(const GraphDef& def) {
    std::string out;
    if (auto ec = glz::write<glz::opts{.prettify = true}>(def, out); ec) {
        return make_error(ErrorCode::Unknown, "narrative graph JSON write failed");
    }
    return out;
}

State initial_state(const Graph& g) {
    State s;
    s.facts.assign((g.fact_names.size() + 63u) / 64u, 0u);
    for (const MeterDef& m : g.def.meters) s.meters.push_back(m.initial);
    return s;
}

bool has_fact(const State& s, u32 fact) noexcept {
    const usize w = fact / 64u;
    return w < s.facts.size() && ((s.facts[w] >> (fact % 64u)) & 1u) != 0u;
}

bool is_enabled(const Graph& g, const State& s, u32 node) noexcept {
    if (node >= g.nodes.size() || s.ending != kNoNode) return false;
    const CompiledNode& n = g.nodes[node];
    if (has_fact(s, n.fact)) return false;
    for (u32 f : n.requires_all) {
        if (!has_fact(s, f)) return false;
    }
    if (!n.requires_any.empty() &&
        std::ranges::none_of(n.requires_any, [&](u32 f) { return has_fact(s, f); })) {
        return false;
    }
    for (u32 f : n.forbids) {
        if (has_fact(s, f)) return false;
    }
    for (const MeterTerm& t : n.meter_min) {
        if (t.meter >= s.meters.size() || s.meters[t.meter] < t.value) return false;
    }
    for (const MeterTerm& t : n.meter_max) {
        if (t.meter >= s.meters.size() || s.meters[t.meter] > t.value) return false;
    }
    return true;
}

std::vector<u32> enabled_nodes(const Graph& g, const State& s) {
    std::vector<u32> out;
    for (u32 i = 0; i < g.nodes.size(); ++i) {
        if (is_enabled(g, s, i)) out.push_back(i);
    }
    return out;
}

Result<void> fire(const Graph& g, State& s, u32 node) {
    if (!is_enabled(g, s, node)) {
        return make_error(ErrorCode::InvalidArgument, "narrative node is not enabled",
                          node < g.def.nodes.size() ? g.def.nodes[node].id : std::to_string(node));
    }
    const CompiledNode& n = g.nodes[node];
    for (u32 f : n.sets) s.facts[f / 64u] |= u64{1} << (f % 64u);
    for (const MeterTerm& t : n.meter_add) s.meters[t.meter] += t.value;
    s.fired.push_back(node);
    if (n.kind == NodeKind::Ending) s.ending = node;
    return {};
}

u32 find_node(const Graph& g, std::string_view id) noexcept {
    for (u32 i = 0; i < g.def.nodes.size(); ++i) {
        if (g.def.nodes[i].id == id) return i;
    }
    return kNoNode;
}

u64 state_hash(const State& s) noexcept {
    u64 h = 14695981039346656037ull;
    auto mix = [&](u64 v) {
        for (int b = 0; b < 8; ++b) {
            h ^= (v >> (b * 8)) & 0xFFu;
            h *= 1099511628211ull;
        }
    };
    for (u64 w : s.facts) mix(w);
    for (i32 m : s.meters) mix(static_cast<u64>(static_cast<u32>(m)));
    mix(s.ending);
    return h;
}

std::string_view kind_name(NodeKind k) noexcept {
    switch (k) {
    case NodeKind::Clue: return "clue";
    case NodeKind::Deduction: return "deduction";
    case NodeKind::Dialogue: return "dialogue";
    case NodeKind::Event: return "event";
    case NodeKind::Ending: return "ending";
    }
    return "clue";
}

} // namespace yr::narrative
