// Item 208: narrative graph semantics, validation, determinism, hints, Ink export, and replay of
// the counterexamples found by tools/narrative_verify (Python and C++ share the semantics).
#include "yunreal/narrative/hint_blackboard.hpp"
#include "yunreal/narrative/ink_export.hpp"
#include "yunreal/narrative/narrative_graph.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <fstream>
#include <set>
#include <sstream>

using namespace yr;
using namespace yr::narrative;

namespace narrative_test { // external linkage for Glaze reflection
struct Fixture {
    std::string seed;
    GraphDef graph;
    std::vector<std::string> counterexample;
};
struct Fixtures {
    std::vector<Fixture> seeds;
};
} // namespace narrative_test

namespace {

Graph slice() {
    auto g = load_graph_file(YR_NARRATIVE_SLICE);
    REQUIRE(g.has_value());
    return std::move(*g);
}

void fire_id(const Graph& g, State& s, std::string_view id) {
    const u32 n = find_node(g, id);
    REQUIRE(n != kNoNode);
    INFO(std::string(id));
    REQUIRE(fire(g, s, n).has_value());
}

// Explicit DFS from s: can any ending fire? (independent of the Python verifiers)
bool ending_reachable(const Graph& g, const State& s, std::set<u64>& seen) {
    if (s.ending != kNoNode) return true;
    if (!seen.insert(state_hash(s)).second) return false;
    for (u32 n : enabled_nodes(g, s)) {
        State t = s;
        (void)fire(g, t, n);
        if (ending_reachable(g, t, seen)) return true;
    }
    return false;
}

} // namespace

TEST_CASE("narrative: slice graph loads, validates and plays to the goal ending", "[narrative][208]") {
    const Graph g = slice();
    CHECK(g.nodes.size() == 28);
    CHECK(g.endings.size() == 4);
    CHECK(g.def.nodes[g.goal_ending].id == "end_surrender");
    State s = initial_state(g);
    CHECK(s.meters == std::vector<i32>{30, 0});
    CHECK_FALSE(is_enabled(g, s, find_node(g, "t_greet")));   // terrace not open yet
    CHECK_FALSE(is_enabled(g, s, find_node(g, "d_motive")));  // inputs missing
    for (const char* id : {"c_door_log", "c_notice", "c_insulin", "c_glass", "d_motive", "d_weakness",
                           "e_terrace_open", "t_greet", "t_empathy", "t_sugar"}) {
        fire_id(g, s, id);
    }
    CHECK(s.meters[0] == 65);
    CHECK_FALSE(fire(g, s, find_node(g, "t_sugar")).has_value());  // one-shot
    fire_id(g, s, "end_surrender");
    CHECK(s.ending == find_node(g, "end_surrender"));
    CHECK(enabled_nodes(g, s).empty());                           // the scene ended
}

TEST_CASE("narrative: forbids lock out, meters gate, state hash is order independent", "[narrative][208]") {
    const Graph g = slice();
    State a = initial_state(g);
    for (const char* id : {"c_glass", "e_terrace_open", "t_greet", "t_threaten"}) fire_id(g, a, id);
    CHECK_FALSE(is_enabled(g, a, find_node(g, "end_surrender")));
    CHECK(is_enabled(g, a, find_node(g, "end_fall")));            // trust 15 <= 20 and hostile
    CHECK_FALSE(is_enabled(g, a, find_node(g, "ev_snipers_ready"))); // minutes < 30
    fire_id(g, a, "t_stall");
    CHECK(is_enabled(g, a, find_node(g, "ev_snipers_ready")));
    // Same facts in another order: same hash.
    State b = initial_state(g);
    State c = initial_state(g);
    for (const char* id : {"c_phone", "c_blood", "c_casing"}) fire_id(g, b, id);
    for (const char* id : {"c_casing", "c_phone", "c_blood"}) fire_id(g, c, id);
    CHECK(state_hash(b) == state_hash(c));
    CHECK(state_hash(b) != state_hash(initial_state(g)));
}

TEST_CASE("narrative: malformed graphs are rejected", "[narrative][208]") {
    auto base = [] {
        GraphDef d;
        d.id = "t";
        d.nodes = {NodeDef{.id = "a"}, NodeDef{.id = "end", .kind = "ending", .requires_all = {"a"}}};
        return d;
    };
    CHECK(compile_graph(base()).has_value());
    auto d = base();
    d.nodes[0].requires_all = {"end"};                            // cycle a <-> end
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.nodes[1].kind = "clue";                                     // no ending
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.nodes[1].requires_all = {"missing"};
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.nodes[0].id = "a b";                                        // not an identifier (Ink / Python)
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.nodes.push_back(NodeDef{.id = "a"});                        // duplicate
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.meters = {MeterDef{.id = "m", .initial = 2'000'000}};       // magnitude cap
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.nodes[0].kind = "boss";
    CHECK_FALSE(compile_graph(d).has_value());
    d = base();
    d.schema = "other/1";
    CHECK_FALSE(compile_graph(d).has_value());
    CHECK_FALSE(load_graph_json("{not json").has_value());
    d = base();
    for (u32 i = 0; i < kMaxNodes; ++i) d.nodes.push_back(NodeDef{.id = "n" + std::to_string(i)});
    CHECK_FALSE(compile_graph(d).has_value());
}

TEST_CASE("narrative: hints escalate 0-1-2-3, reset on progress, follow the relaxed plan", "[narrative][208]") {
    const Graph g = slice();
    State s = initial_state(g);
    HintConfig cfg;
    REQUIRE(valid_hint_config(cfg));
    HintBlackboard bb;
    hint_tick(g, s, bb, cfg, 10.0f);
    CHECK(bb.level == 0);
    REQUIRE(bb.target != kNoNode);
    // The goal needs the terrace: the first enabled step of the relaxed plan is the broken glass.
    CHECK(g.def.nodes[bb.target].id == "c_glass");
    CHECK(hint_text(g, bb).empty());
    hint_tick(g, s, bb, cfg, 40.0f);
    CHECK(bb.level == 1);
    CHECK(hint_text(g, bb) == "The room was split in two.");
    hint_tick(g, s, bb, cfg, 45.0f);
    CHECK(bb.level == 2);
    hint_tick(g, s, bb, cfg, 60.0f);
    CHECK(bb.level == 3);
    CHECK(hint_text(g, bb) == "Scan the broken glass partition.");
    fire_id(g, s, "c_glass");
    hint_on_progress(g, s, bb);
    CHECK(bb.level == 0);
    CHECK(bb.idle_s == 0.0f);
    // Failures shrink the thresholds (0.8 per failure): 3 failures -> 45 * 0.512 = 23 s.
    hint_on_failure(g, s, bb, cfg);
    hint_on_failure(g, s, bb, cfg);
    hint_on_failure(g, s, bb, cfg);
    hint_tick(g, s, bb, cfg, 24.0f);
    CHECK(bb.level == 1);
    // Idle scans raise the level too (3 per level).
    HintBlackboard scans;
    for (int i = 0; i < 6; ++i) hint_on_idle_scan(g, s, scans, cfg);
    CHECK(scans.level == 2);
    // Determinism: same inputs, same blackboard.
    HintBlackboard x, y;
    for (int i = 0; i < 50; ++i) {
        hint_tick(g, s, x, cfg, 3.3f);
        hint_tick(g, s, y, cfg, 3.3f);
    }
    CHECK(x.level == y.level);
    CHECK(x.target == y.target);
    CHECK(x.idle_s == y.idle_s);
    HintConfig bad = cfg;
    bad.thresholds_s = {50.0f, 40.0f, 60.0f};
    CHECK_FALSE(valid_hint_config(bad));
    bad = cfg;
    bad.failure_scale = std::numeric_limits<f32>::quiet_NaN();
    CHECK_FALSE(valid_hint_config(bad));
}

TEST_CASE("narrative: hint target after a lockout still leads to an ending", "[narrative][208]") {
    const Graph g = slice();
    State s = initial_state(g);
    for (const char* id : {"c_glass", "e_terrace_open", "t_greet", "t_threaten"}) fire_id(g, s, id);
    const u32 t = relaxed_plan_next(g, s);
    REQUIRE(t != kNoNode);
    CHECK(is_enabled(g, s, t));
    // Surrender is forbidden now (hostile): the plan moves to another ending.
    CHECK(relaxed_plan_next(g, s, g.goal_ending) == kNoNode);
    CHECK(g.nodes[t].kind != NodeKind::Clue);
}

TEST_CASE("narrative: Ink export declares every fact, guards every choice, round-trips the slice", "[narrative][208]") {
    const Graph g = slice();
    InkExportStats st;
    const std::string ink = export_ink(g, &st);
    CHECK(st.vars == g.fact_names.size() + g.def.meters.size());
    CHECK(st.choices == g.nodes.size());
    CHECK(st.knots == g.nodes.size() + 2);
    CHECK(ink.find("VAR f_c_glass = false") != std::string::npos);
    CHECK(ink.find("VAR trust = 30") != std::string::npos);
    CHECK(ink.find("+ {not f_t_empathy and f_d_motive and f_t_greet and not f_hostile} [Twenty-two years] -> n_t_empathy") !=
          std::string::npos);
    CHECK(ink.find("~ trust = trust - 20") != std::string::npos);
    CHECK(ink.find("=== n_end_surrender ===") != std::string::npos);
    // Every diverted knot exists.
    for (const NodeDef& n : g.def.nodes) CHECK(ink.find("=== n_" + n.id + " ===") != std::string::npos);
    // Content never starts a line with an Ink operator character.
    std::istringstream lines(ink);
    for (std::string line; std::getline(lines, line);) {
        if (line.empty() || line.starts_with("VAR ") || line.starts_with("=== ") || line.starts_with("+ ") ||
            line.starts_with("~ ") || line.starts_with("-> ") || line.starts_with("// ")) {
            continue;
        }
        CHECK_FALSE((line[0] == '*' || line[0] == '-' || line[0] == '=' || line[0] == '{'));
    }
    // JSON round trip keeps the graph identical (Glaze aggregate).
    auto json = write_graph_json(g.def);
    REQUIRE(json.has_value());
    auto g2 = load_graph_json(*json);
    REQUIRE(g2.has_value());
    CHECK(export_ink(*g2) == ink);
}

TEST_CASE("narrative: Python verifier counterexamples replay to a stuck state in C++", "[narrative][208]") {
    std::ifstream in(YR_NARRATIVE_SEED_CEX, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    narrative_test::Fixtures fx;
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(fx, ss.str()));
    REQUIRE(fx.seeds.size() == 6);
    for (narrative_test::Fixture& f : fx.seeds) {
        INFO(f.seed);
        auto g = compile_graph(std::move(f.graph));
        REQUIRE(g.has_value());
        State s = initial_state(*g);
        for (const std::string& id : f.counterexample) fire_id(*g, s, id);
        CHECK(s.ending == kNoNode);
        std::set<u64> seen;
        CHECK_FALSE(ending_reachable(*g, s, seen));               // stuck: soft-lock confirmed
    }
}
