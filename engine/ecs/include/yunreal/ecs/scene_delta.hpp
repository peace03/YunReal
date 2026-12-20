#pragma once

// Item 195 (Phase C2): ECS delta saves. A delta records only what changed between a baseline
// `.yun.scene.json` (the authored scene) and the current world snapshot, as per-entity RFC 7386
// merge patches keyed by entity id, plus a settings merge patch. Applying the delta to the same
// baseline reproduces the snapshot (entity order: surviving baseline entities, then added ones).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <string_view>

namespace yr::ecs {

struct SceneDeltaStats {
    u32 changed = 0;  ///< baseline entities whose description differs
    u32 added = 0;    ///< entities absent from the baseline
    u32 removed = 0;  ///< baseline entities absent from the snapshot
    bool settings_changed = false;
    usize baseline_bytes = 0;
    usize current_bytes = 0;
    usize delta_bytes = 0;
};

/// Builds a `yun.scene.delta` document turning `baseline_json` into `current_json`.
/// `baseline_label` (usually the scene path) is stored for diagnostics only.
[[nodiscard]] Result<std::string> make_scene_delta(std::string_view baseline_json,
                                                   std::string_view current_json,
                                                   std::string_view baseline_label = {},
                                                   SceneDeltaStats* stats = nullptr);

/// Applies a `yun.scene.delta` document to `baseline_json` and returns the merged scene JSON
/// (validated as a SceneDocument).
[[nodiscard]] Result<std::string> apply_scene_delta(std::string_view baseline_json,
                                                    std::string_view delta_json,
                                                    SceneDeltaStats* stats = nullptr);

} // namespace yr::ecs
