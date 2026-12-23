#pragma once

// Phase G2-a: Undo/Redo Command Stack (Do / Undo / Merge) with compound transactions and
// validatable JSON round-trip for live human editing + AI/MCP interoperability.

#include "yunreal/core/result.hpp"
#include "yunreal/prefab/prefab_registry.hpp"
#include "yunreal/prefab/prefab_types.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::prefab {

/// Callback executed by CommandStack to apply an EditOp forward (`redo == true`, using after_json)
/// or backward (`redo == false`, using before_json). Must leave target unchanged on error.
using EditOpExecutor = std::function<Result<void>(const EditOp& op, bool forward)>;

/// Optional callback bridging `set_subsystem_property` ops to F3-A SubsystemInspector.
using SubsystemPropertySetter =
    std::function<Result<void>(std::string_view subsystem, std::string_view key, std::string_view value)>;

/// Creates the canonical reversible EditOpExecutor that mutates a live ecs::World,
/// PrefabRegistry (including sparse overrides and source propagation), and optional F3-A
/// subsystem inspector. Shared by human live-editing UI and AI/MCP tools.
[[nodiscard]] EditOpExecutor make_world_edit_executor(
    ecs::World* world,
    PrefabRegistry* prefabs,
    SubsystemPropertySetter subsystem_setter = {});

struct CommandStackStats {
    u32 undo_depth = 0;
    u32 redo_depth = 0;
    u32 max_depth = 256;
    u64 total_executed = 0;
    u64 total_undone = 0;
    u64 total_redone = 0;
    u64 total_merged = 0;
    bool in_transaction = false;
};

/// Reversible command stack supporting Do, Undo, Redo, continuous-drag Merge, compound
/// transactions, and validated JSON import/export for AI/MCP round-tripping.
class CommandStack {
public:
    explicit CommandStack(u32 max_depth = 256, u64 merge_window_ms = 500) noexcept;

    void set_executor(EditOpExecutor executor);
    void set_max_depth(u32 max_depth) noexcept;
    void set_merge_window_ms(u64 merge_window_ms) noexcept { merge_window_ms_ = merge_window_ms; }

    /// Validates, executes forward (atomically rolling back on partial failure), and pushes onto
    /// the undo stack (merging with top when merge_key matches within merge_window_ms).
    /// Returns the command ID (either the merged top's ID or the newly assigned ID).
    [[nodiscard]] Result<u64> execute(EditCommand cmd, bool allow_merge = true);

    /// Records an already-applied command without re-running the executor (for live UI drags
    /// whose mutation was already applied immediately, while still supporting Merge + Undo/Redo).
    [[nodiscard]] Result<u64> record_applied(EditCommand cmd, bool allow_merge = true);

    /// Undoes the most recent command on the undo stack. Returns the undone command.
    [[nodiscard]] Result<EditCommand> undo();

    /// Redoes the most recently undone command. Returns the redone command.
    [[nodiscard]] Result<EditCommand> redo();

    /// Compound transaction API: groups multiple ops into a single atomic undo step.
    [[nodiscard]] Result<void> begin_transaction(std::string label,
                                                 std::string source = "human",
                                                 std::string merge_key = {});
    [[nodiscard]] Result<void> push_transaction_op(EditOp op, bool execute_immediately = true);
    [[nodiscard]] Result<u64> commit_transaction(u64 timestamp_ms = 0, bool allow_merge = false);
    [[nodiscard]] Result<void> abort_transaction();

    void clear() noexcept;

    [[nodiscard]] bool can_undo() const noexcept { return !undo_stack_.empty(); }
    [[nodiscard]] bool can_redo() const noexcept { return !redo_stack_.empty(); }
    [[nodiscard]] std::span<const EditCommand> undo_stack() const noexcept { return undo_stack_; }
    [[nodiscard]] std::span<const EditCommand> redo_stack() const noexcept { return redo_stack_; }
    [[nodiscard]] CommandStackStats stats() const noexcept;

    /// Exports the full undo/redo history as a validatable EditHistoryDocument JSON string.
    [[nodiscard]] Result<std::string> export_history_json() const;

    /// Validates and imports an EditHistoryDocument JSON string. When `replay_undo_stack` is true,
    /// replays every undo_stack command forward through the executor to reconstruct live state.
    [[nodiscard]] Result<void> import_history_json(std::string_view json_text,
                                                   bool replay_undo_stack = false);

private:
    [[nodiscard]] Result<void> apply_ops_forward(std::span<const EditOp> ops);
    [[nodiscard]] Result<void> apply_ops_backward(std::span<const EditOp> ops);
    [[nodiscard]] bool can_merge_with_top(const EditCommand& incoming) const noexcept;
    u64 push_or_merge(EditCommand cmd, bool allow_merge);

    EditOpExecutor executor_;
    u32 max_depth_ = 256;
    u64 merge_window_ms_ = 500;
    u64 next_id_ = 1;

    std::vector<EditCommand> undo_stack_;
    std::vector<EditCommand> redo_stack_;

    std::optional<EditCommand> active_tx_;
    std::vector<EditOp> active_tx_executed_;

    u64 total_executed_ = 0;
    u64 total_undone_ = 0;
    u64 total_redone_ = 0;
    u64 total_merged_ = 0;
};

} // namespace yr::prefab
