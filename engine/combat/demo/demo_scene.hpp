#pragma once

// Phase I-2 demo: draws a CombatWorld through the unchanged runtime by moving pre-declared entities.

#include "yunreal/combat/world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <filesystem>
#include <vector>

namespace yr::combat::demo {

/// Writes materials and a scene with one puppet per actor handle plus marker pools.
[[nodiscard]] Result<std::filesystem::path> write_scene(const std::filesystem::path& dir, const CombatWorld& world,
                                                        const std::vector<ActorHandle>& actors, f32 wall_z);

/// Copies the combat state into the ECS. `layers` also shows hurtboxes and movement capsules.
void sync_scene(runtime::EngineRuntime& rt, const CombatWorld& world, const std::vector<ActorHandle>& actors,
                bool layers);

} // namespace yr::combat::demo
