#pragma once
// Item 208 (Phase D1-d): clue / deduction DAG of a narrative scene (`*.yun.narrative.json`).
//
// Semantics (shared with tools/narrative_verify, which reads the same JSON):
//   - A state is a set of facts plus integer meters. Facts are only ever added, never removed.
//   - Every node fires at most once. Firing adds the node id fact, its `sets` facts and its
//     `meter_add` deltas (no clamping).
//   - A node is enabled when no ending fired yet, its own fact is absent, every `requires_all`
//     fact is present, at least one `requires_any` fact is present (if the list is not empty), no
//     `forbids` fact is present, and every `meter_min` (meter >= value) / `meter_max`
//     (meter <= value) holds.
//   - Firing an `ending` node ends the scene. A soft-lock is a reachable state without an ending
//     from which no ending can be reached.
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::narrative {

inline constexpr u32 kMaxNodes = 1024;
inline constexpr u32 kMaxFacts = 2048;
inline constexpr u32 kMaxMeters = 8;
inline constexpr u32 kMaxListEntries = 64;
inline constexpr i32 kMaxMeterMagnitude = 1'000'000;
inline constexpr u32 kNoNode = 0xFFFFFFFFu;

struct MeterDef {
    std::string id;
    i32 initial = 0;
};

struct MeterCond {
    std::string meter;
    i32 value = 0;
};

struct MeterDelta {
    std::string meter;
    i32 delta = 0;
};

/// One node of the graph (aggregate, Glaze reflected).
struct NodeDef {
    std::string id;
    std::string kind = "clue";            ///< clue | deduction | dialogue | event | ending
    std::string title;
    std::string text;                     ///< description or dialogue line
    std::string speaker;                  ///< dialogue speaker (optional)
    std::string location;                 ///< room id (hints, camera); not a precondition
    std::vector<std::string> requires_all;
    std::vector<std::string> requires_any;
    std::vector<std::string> forbids;
    std::vector<MeterCond> meter_min;     ///< meter >= value
    std::vector<MeterCond> meter_max;     ///< meter <= value
    std::vector<std::string> sets;        ///< extra facts (the node id fact is always set)
    std::vector<MeterDelta> meter_add;
    std::vector<std::string> hints;       ///< up to 3 escalating hint lines (nudge, direction, explicit)
};

struct GraphDef {
    std::string schema = "yunreal.narrative/1";
    std::string id;
    std::string title;
    std::string goal_ending;              ///< preferred ending for hints (empty = first ending)
    std::vector<std::string> locations;
    std::vector<std::string> facts;       ///< declared facts that are not node ids
    std::vector<MeterDef> meters;
    std::vector<NodeDef> nodes;
};

enum class NodeKind : u8 { Clue, Deduction, Dialogue, Event, Ending };

struct MeterTerm {
    u32 meter = 0;
    i32 value = 0;
};

struct CompiledNode {
    NodeKind kind = NodeKind::Clue;
    u32 fact = 0;                         ///< the node id fact
    std::vector<u32> requires_all;
    std::vector<u32> requires_any;
    std::vector<u32> forbids;
    std::vector<MeterTerm> meter_min;
    std::vector<MeterTerm> meter_max;
    std::vector<u32> sets;                ///< includes `fact`
    std::vector<MeterTerm> meter_add;
};

struct Graph {
    GraphDef def;
    std::vector<CompiledNode> nodes;      ///< same order as def.nodes
    std::vector<std::string> fact_names;  ///< node ids first (fact i == node i), then declared facts
    std::unordered_map<std::string, u32> fact_index;
    std::vector<u32> endings;             ///< node indices of kind ending
    u32 goal_ending = kNoNode;
};

struct State {
    std::vector<u64> facts;               ///< bit set over Graph::fact_names
    std::vector<i32> meters;              ///< Graph::def.meters order
    std::vector<u32> fired;               ///< node indices in firing order
    u32 ending = kNoNode;                 ///< the ending that fired (kNoNode = running)
};

/// Validates names, references, list sizes, meter magnitudes, and that the `requires_all` /
/// `requires_any` relation between nodes is acyclic; builds the compiled graph.
[[nodiscard]] Result<Graph> compile_graph(GraphDef def);
[[nodiscard]] Result<Graph> load_graph_json(std::string_view json);
[[nodiscard]] Result<Graph> load_graph_file(const std::filesystem::path& path);
[[nodiscard]] Result<std::string> write_graph_json(const GraphDef& def);

[[nodiscard]] State initial_state(const Graph& g);
[[nodiscard]] bool has_fact(const State& s, u32 fact) noexcept;
[[nodiscard]] bool is_enabled(const Graph& g, const State& s, u32 node) noexcept;
[[nodiscard]] std::vector<u32> enabled_nodes(const Graph& g, const State& s);
/// Fires `node`; InvalidArgument (state unchanged) when it is not enabled.
[[nodiscard]] Result<void> fire(const Graph& g, State& s, u32 node);
[[nodiscard]] u32 find_node(const Graph& g, std::string_view id) noexcept;
/// FNV-1a over facts, meters and the ending (the firing order is not part of the state).
[[nodiscard]] u64 state_hash(const State& s) noexcept;
[[nodiscard]] std::string_view kind_name(NodeKind k) noexcept;

/// Hint target: the first enabled node of a relaxed plan (meter conditions and forbids on absent
/// facts ignored, nodes locked out by a present fact skipped, facts monotone) toward `goal` (kNoNode = graph goal, then the other endings in order).
/// kNoNode when the scene ended or nothing leads to an ending.
[[nodiscard]] u32 relaxed_plan_next(const Graph& g, const State& s, u32 goal = kNoNode);

} // namespace yr::narrative
