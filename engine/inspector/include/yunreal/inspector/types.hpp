#pragma once

// Item 229 (Phase F3-A): real-time subsystem inspector data structures
// (inspired by the SubsystemBrowser MIT pattern).
// All structs are C++23 aggregates for automatic Glaze JSON serialization.

#include "yunreal/core/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace yr::inspector {

struct PropertyEntry {
    std::string key;
    std::string label;
    std::string type = "string"; ///< bool | int | float | string | vec3 | action
    std::string value;
    bool writable = false;
    std::string unit;
    std::string description;
    std::optional<f64> min_value;
    std::optional<f64> max_value;
    std::vector<std::string> enum_values;
};

struct SubsystemInfo {
    std::string id;
    std::string display_name;
    std::string category; ///< Simulation | Audio | AI | Environment | Gameplay | Scripting | Rendering | World
    std::string description;
    bool active = false;
    bool initialized = false;
    u32 property_count = 0;
    u32 writable_count = 0;
};

struct SubsystemSnapshot {
    std::string id;
    std::string display_name;
    std::string category;
    std::string description;
    bool active = false;
    bool initialized = false;
    std::vector<PropertyEntry> properties;
    std::vector<std::string> notes;
};

struct SnapshotFilter {
    std::string subsystem; ///< exact subsystem id; empty = all
    std::string category;  ///< exact category (case-insensitive); empty = all
    std::string search;    ///< substring match on subsystem id/name or property key/label
    bool only_active = false;
    bool only_writable = false;
};

struct InspectorSnapshot {
    bool enabled = false;
    f64 snapshot_ms = 0.0;
    u32 subsystem_count = 0;
    u32 total_properties = 0;
    std::vector<SubsystemSnapshot> subsystems;
};

struct ModifyRequest {
    std::string subsystem;
    std::string key;
    std::string value;
};

struct PropertyChange {
    bool ok = false;
    std::string subsystem;
    std::string key;
    std::string old_value;
    std::string new_value;
    std::string error;
};

struct BatchModifyResult {
    bool ok = false;
    u32 applied = 0;
    u32 failed = 0;
    std::vector<PropertyChange> changes;
};

struct InspectorStats {
    bool enabled = false;
    u32 registered_subsystems = 0;
    u64 snapshot_calls = 0;
    u64 modify_calls = 0;
    f64 last_snapshot_ms = 0.0;
};

} // namespace yr::inspector
