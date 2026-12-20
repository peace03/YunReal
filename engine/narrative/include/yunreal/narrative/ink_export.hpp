#pragma once
// Item 208: Ink-compatible export of a narrative graph. The JSON graph stays the source of truth;
// the export lets writers read / play the flow in Ink tools (inklecate, inky, inkjs).
//
// Layout: one boolean VAR per fact (`f_<id>`), one VAR per meter, a `hub` knot with one sticky
// choice per node guarded by the node's enabling condition, one knot per node that sets its facts,
// applies its meter deltas, prints its text and returns to the hub (endings divert to END), and a
// fallback choice to a `soft_lock` knot (reached only when no node is enabled).
#include "yunreal/narrative/narrative_graph.hpp"

#include <string>

namespace yr::narrative {

struct InkExportStats {
    u32 vars = 0;
    u32 knots = 0;
    u32 choices = 0;
    u32 bytes = 0;
};

[[nodiscard]] std::string export_ink(const Graph& g, InkExportStats* stats = nullptr);

} // namespace yr::narrative
