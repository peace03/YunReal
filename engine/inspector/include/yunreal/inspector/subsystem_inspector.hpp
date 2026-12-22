#pragma once

// Item 229 (Phase F3-A): SubsystemInspector registry and ISubsystemAdapter interface.
// Default off (zero per-frame cost); takes point-in-time snapshots only when queried.

#include "yunreal/core/result.hpp"
#include "yunreal/inspector/types.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::inspector {

/// Adapter exposing one engine subsystem's live state and writable controls on demand.
class ISubsystemAdapter {
public:
    virtual ~ISubsystemAdapter() = default;

    [[nodiscard]] virtual std::string_view id() const noexcept = 0;
    [[nodiscard]] virtual SubsystemInfo info() const = 0;
    [[nodiscard]] virtual SubsystemSnapshot snapshot() const = 0;
    [[nodiscard]] virtual Result<PropertyChange> set_property(std::string_view key,
                                                              std::string_view value) = 0;
};

/// Registry of subsystem adapters providing point-in-time snapshots and validated live mutations.
/// Disabled by default: while disabled, snapshot calls return immediately without touching adapters.
class SubsystemInspector {
public:
    SubsystemInspector() = default;
    ~SubsystemInspector() = default;

    SubsystemInspector(const SubsystemInspector&) = delete;
    SubsystemInspector& operator=(const SubsystemInspector&) = delete;
    SubsystemInspector(SubsystemInspector&&) noexcept = default;
    SubsystemInspector& operator=(SubsystemInspector&&) noexcept = default;

    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }

    /// Registers (or replaces by id) an adapter. Preserves insertion order for deterministic output.
    void register_adapter(std::unique_ptr<ISubsystemAdapter> adapter);
    bool unregister_adapter(std::string_view id);
    void clear() noexcept;

    [[nodiscard]] std::vector<SubsystemInfo> list_subsystems(std::string_view category = {}) const;
    [[nodiscard]] InspectorSnapshot take_snapshot(const SnapshotFilter& filter = {});
    [[nodiscard]] Result<PropertyEntry> get_property(std::string_view subsystem_id,
                                                     std::string_view key) const;
    [[nodiscard]] Result<PropertyChange> set_property(std::string_view subsystem_id,
                                                      std::string_view key,
                                                      std::string_view value);
    [[nodiscard]] BatchModifyResult set_properties(std::span<const ModifyRequest> requests);
    [[nodiscard]] InspectorStats stats() const noexcept;

private:
    [[nodiscard]] ISubsystemAdapter* find_adapter(std::string_view id) const noexcept;

    bool enabled_ = false;
    std::vector<std::unique_ptr<ISubsystemAdapter>> adapters_;
    u64 snapshot_calls_ = 0;
    u64 modify_calls_ = 0;
    f64 last_snapshot_ms_ = 0.0;
};

// Shared parsing and formatting helpers for adapter implementations.
[[nodiscard]] Result<bool> parse_bool(std::string_view text);
[[nodiscard]] Result<i64> parse_i64(std::string_view text);
[[nodiscard]] Result<f64> parse_f64(std::string_view text);
[[nodiscard]] Result<std::array<f32, 3>> parse_vec3(std::string_view text);

[[nodiscard]] std::string format_bool(bool v);
[[nodiscard]] std::string format_f64(f64 v, i32 precision = 4);
[[nodiscard]] std::string format_vec3(const std::array<f32, 3>& v, i32 precision = 3);

// JSON serialization helpers (Glaze).
[[nodiscard]] Result<std::string> snapshot_to_json(const InspectorSnapshot& snap);
[[nodiscard]] Result<std::string> stats_to_json(const InspectorStats& stats);
[[nodiscard]] Result<std::string> modify_result_to_json(const BatchModifyResult& res);

} // namespace yr::inspector
