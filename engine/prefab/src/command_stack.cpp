#include "yunreal/prefab/command_stack.hpp"
#include "yunreal/prefab/schema_validator.hpp"

#include <algorithm>
#include <glaze/glaze.hpp>
#include <utility>

namespace yr::prefab {

CommandStack::CommandStack(u32 max_depth, u64 merge_window_ms) noexcept
    : max_depth_((std::max)(1u, max_depth)), merge_window_ms_(merge_window_ms) {}

void CommandStack::set_executor(EditOpExecutor executor) {
    executor_ = std::move(executor);
}

void CommandStack::set_max_depth(u32 max_depth) noexcept {
    max_depth_ = (std::max)(1u, max_depth);
    while (undo_stack_.size() > max_depth_) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

Result<void> CommandStack::apply_ops_forward(std::span<const EditOp> ops) {
    if (!executor_) {
        return {};
    }
    usize applied = 0;
    for (usize i = 0; i < ops.size(); ++i) {
        if (auto r = executor_(ops[i], true); !r) {
            // Roll back already-applied ops in reverse order so state remains consistent.
            while (applied > 0u) {
                --applied;
                (void)executor_(ops[applied], false);
            }
            return r;
        }
        ++applied;
    }
    return {};
}

Result<void> CommandStack::apply_ops_backward(std::span<const EditOp> ops) {
    if (!executor_) {
        return {};
    }
    std::vector<usize> undone;
    undone.reserve(ops.size());
    for (usize i = ops.size(); i > 0u; --i) {
        const usize idx = i - 1u;
        if (auto r = executor_(ops[idx], false); !r) {
            // Re-apply already-undone ops forward to leave state intact.
            for (usize k = undone.size(); k > 0u; --k) {
                (void)executor_(ops[undone[k - 1u]], true);
            }
            return r;
        }
        undone.push_back(idx);
    }
    return {};
}

bool CommandStack::can_merge_with_top(const EditCommand& incoming) const noexcept {
    if (undo_stack_.empty() || incoming.merge_key.empty()) {
        return false;
    }
    const EditCommand& top = undo_stack_.back();
    if (top.merge_key != incoming.merge_key) {
        return false;
    }
    if (merge_window_ms_ > 0u && incoming.timestamp_ms >= top.timestamp_ms &&
        (incoming.timestamp_ms - top.timestamp_ms) > merge_window_ms_) {
        return false;
    }
    if (top.ops.size() != incoming.ops.size()) {
        return false;
    }
    for (usize i = 0; i < top.ops.size(); ++i) {
        const auto& a = top.ops[i];
        const auto& b = incoming.ops[i];
        if (a.kind != b.kind || a.target_id != b.target_id || a.node_path != b.node_path ||
            a.property_path != b.property_path) {
            return false;
        }
    }
    return true;
}

u64 CommandStack::push_or_merge(EditCommand cmd, bool allow_merge) {
    redo_stack_.clear();
    if (allow_merge && can_merge_with_top(cmd)) {
        EditCommand& top = undo_stack_.back();
        for (usize i = 0; i < top.ops.size(); ++i) {
            top.ops[i].after_json = cmd.ops[i].after_json;
        }
        top.timestamp_ms = cmd.timestamp_ms;
        if (!cmd.label.empty()) {
            top.label = cmd.label;
        }
        ++top.merge_count;
        ++total_merged_;
        return top.id;
    }

    if (cmd.id == 0u) {
        cmd.id = next_id_++;
    } else if (cmd.id >= next_id_) {
        next_id_ = cmd.id + 1u;
    }
    const u64 assigned = cmd.id;
    undo_stack_.push_back(std::move(cmd));
    while (undo_stack_.size() > max_depth_) {
        undo_stack_.erase(undo_stack_.begin());
    }
    return assigned;
}

Result<u64> CommandStack::execute(EditCommand cmd, bool allow_merge) {
    const ValidationReport rep = validate_edit_command(cmd);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid EditCommand (" + rep.errors.front().path + "): " +
                              rep.errors.front().message);
    }
    if (auto r = apply_ops_forward(cmd.ops); !r) {
        return std::unexpected(r.error());
    }
    ++total_executed_;
    return push_or_merge(std::move(cmd), allow_merge);
}

Result<u64> CommandStack::record_applied(EditCommand cmd, bool allow_merge) {
    const ValidationReport rep = validate_edit_command(cmd);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid EditCommand (" + rep.errors.front().path + "): " +
                              rep.errors.front().message);
    }
    ++total_executed_;
    return push_or_merge(std::move(cmd), allow_merge);
}

Result<EditCommand> CommandStack::undo() {
    if (undo_stack_.empty()) {
        return make_error(ErrorCode::NotFound, "Undo stack is empty.");
    }
    EditCommand cmd = undo_stack_.back();
    if (auto r = apply_ops_backward(cmd.ops); !r) {
        return std::unexpected(r.error());
    }
    undo_stack_.pop_back();
    redo_stack_.push_back(cmd);
    ++total_undone_;
    return cmd;
}

Result<EditCommand> CommandStack::redo() {
    if (redo_stack_.empty()) {
        return make_error(ErrorCode::NotFound, "Redo stack is empty.");
    }
    EditCommand cmd = redo_stack_.back();
    if (auto r = apply_ops_forward(cmd.ops); !r) {
        return std::unexpected(r.error());
    }
    redo_stack_.pop_back();
    undo_stack_.push_back(cmd);
    ++total_redone_;
    return cmd;
}

Result<void> CommandStack::begin_transaction(std::string label,
                                             std::string source,
                                             std::string merge_key) {
    if (active_tx_.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "A compound transaction is already open.");
    }
    if (label.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Transaction label must not be empty.");
    }
    active_tx_ = EditCommand{
        .schema_version = std::string(kEditSchemaVersion),
        .label = std::move(label),
        .source = std::move(source),
        .merge_key = std::move(merge_key),
    };
    active_tx_executed_.clear();
    return {};
}

Result<void> CommandStack::push_transaction_op(EditOp op, bool execute_immediately) {
    if (!active_tx_.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "No open transaction.");
    }
    if (execute_immediately && executor_) {
        if (auto r = executor_(op, true); !r) {
            return r;
        }
        active_tx_executed_.push_back(op);
    }
    active_tx_->ops.push_back(std::move(op));
    return {};
}

Result<u64> CommandStack::commit_transaction(u64 timestamp_ms, bool allow_merge) {
    if (!active_tx_.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "No open transaction to commit.");
    }
    EditCommand tx = std::move(*active_tx_);
    const bool already_executed = !active_tx_executed_.empty();
    active_tx_.reset();
    active_tx_executed_.clear();
    tx.timestamp_ms = timestamp_ms;

    if (already_executed) {
        return record_applied(std::move(tx), allow_merge);
    }
    return execute(std::move(tx), allow_merge);
}

Result<void> CommandStack::abort_transaction() {
    if (!active_tx_.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "No open transaction to abort.");
    }
    const auto res = apply_ops_backward(active_tx_executed_);
    active_tx_.reset();
    active_tx_executed_.clear();
    return res;
}

void CommandStack::clear() noexcept {
    undo_stack_.clear();
    redo_stack_.clear();
    active_tx_.reset();
    active_tx_executed_.clear();
}

CommandStackStats CommandStack::stats() const noexcept {
    return CommandStackStats{
        .undo_depth = static_cast<u32>(undo_stack_.size()),
        .redo_depth = static_cast<u32>(redo_stack_.size()),
        .max_depth = max_depth_,
        .total_executed = total_executed_,
        .total_undone = total_undone_,
        .total_redone = total_redone_,
        .total_merged = total_merged_,
        .in_transaction = active_tx_.has_value(),
    };
}

Result<std::string> CommandStack::export_history_json() const {
    EditHistoryDocument doc{};
    doc.schema = "https://yunreal.dev/schemas/yun.edit_command.schema.json";
    doc.schema_version = std::string(kEditSchemaVersion);
    doc.kind = "edit_history";
    doc.next_id = next_id_;
    doc.merge_window_ms = merge_window_ms_;
    doc.max_depth = max_depth_;
    doc.undo_stack = undo_stack_;
    doc.redo_stack = redo_stack_;

    std::string out;
    if (auto ec = glz::write_json(doc, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize EditHistoryDocument.");
    }
    return out;
}

Result<void> CommandStack::import_history_json(std::string_view json_text, bool replay_undo_stack) {
    EditHistoryDocument doc{};
    if (auto ec = glz::read_json(doc, json_text); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse EditHistoryDocument JSON.",
                          glz::format_error(ec, json_text));
    }
    const ValidationReport rep = validate_edit_history(doc);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid EditHistoryDocument (" + rep.errors.front().path + "): " +
                              rep.errors.front().message);
    }

    if (replay_undo_stack && executor_) {
        usize replayed = 0;
        for (const auto& cmd : doc.undo_stack) {
            if (auto r = apply_ops_forward(cmd.ops); !r) {
                while (replayed > 0u) {
                    --replayed;
                    (void)apply_ops_backward(doc.undo_stack[replayed].ops);
                }
                return r;
            }
            ++replayed;
        }
    }

    max_depth_ = (std::max)(1u, doc.max_depth);
    merge_window_ms_ = doc.merge_window_ms;
    next_id_ = (std::max)(u64{1}, doc.next_id);
    undo_stack_ = std::move(doc.undo_stack);
    redo_stack_ = std::move(doc.redo_stack);
    active_tx_.reset();
    active_tx_executed_.clear();
    return {};
}

EditOpExecutor make_world_edit_executor(ecs::World* world,
                                        PrefabRegistry* prefabs,
                                        SubsystemPropertySetter subsystem_setter) {
    return [world, prefabs, setter = std::move(subsystem_setter)](const EditOp& op,
                                                                   bool forward) -> Result<void> {
        const std::string_view value_json = forward ? op.after_json : op.before_json;

        if (op.kind == "set_property") {
            if (!world) {
                return make_error(ErrorCode::InvalidArgument, "set_property requires a live ecs::World.");
            }
            if (prefabs) {
                if (auto owner = prefabs->find_entity_ownership(op.target_id)) {
                    auto r = prefabs->set_instance_override(
                        owner->instance_guid, owner->target_node_path, op.property_path, value_json,
                        world, value_json == "null" ? "remove" : "replace");
                    if (!r) return std::unexpected(r.error());
                    return {};
                }
            }
            return PrefabRegistry::write_entity_property_json(*world, op.target_id, op.property_path,
                                                              value_json);
        }

        if (op.kind == "set_prefab_override") {
            if (!prefabs) {
                return make_error(ErrorCode::InvalidArgument,
                                  "set_prefab_override requires a PrefabRegistry.");
            }
            if (!forward && value_json == "null") {
                // Undo of a newly added override reverts to source if override exists; ignore NotFound.
                auto rev = prefabs->revert_instance_override(op.target_id, op.node_path, op.property_path, world);
                if (!rev && rev.error().code != ErrorCode::NotFound) {
                    return std::unexpected(rev.error());
                }
                return {};
            }
            auto r = prefabs->set_instance_override(op.target_id, op.node_path, op.property_path,
                                                    value_json, world,
                                                    value_json == "null" ? "remove" : "replace");
            if (!r) return std::unexpected(r.error());
            return {};
        }

        if (op.kind == "revert_prefab_override") {
            if (!prefabs) {
                return make_error(ErrorCode::InvalidArgument,
                                  "revert_prefab_override requires a PrefabRegistry.");
            }
            if (forward) {
                auto r = prefabs->revert_instance_override(op.target_id, op.node_path, op.property_path, world);
                if (!r) return std::unexpected(r.error());
                return {};
            }
            auto r = prefabs->set_instance_override(op.target_id, op.node_path, op.property_path,
                                                    op.before_json, world, "replace");
            if (!r) return std::unexpected(r.error());
            return {};
        }

        if (op.kind == "edit_prefab_source") {
            if (!prefabs) {
                return make_error(ErrorCode::InvalidArgument,
                                  "edit_prefab_source requires a PrefabRegistry.");
            }
            auto r = prefabs->edit_source_property(op.target_id, op.node_path, op.property_path,
                                                   value_json, world);
            if (!r) return std::unexpected(r.error());
            return {};
        }

        if (op.kind == "spawn_prefab_instance" || op.kind == "remove_prefab_instance") {
            if (!prefabs) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Prefab instance spawn/remove requires a PrefabRegistry.");
            }
            const bool should_exist = (op.kind == "spawn_prefab_instance") ? forward : !forward;
            if (should_exist) {
                const std::string_view desc_json =
                    (op.kind == "spawn_prefab_instance") ? op.after_json : op.before_json;
                auto inst = parse_prefab_instance_json(desc_json);
                if (!inst) return std::unexpected(inst.error());
                if (world) {
                    auto spawned = prefabs->instantiate_into_world(std::move(*inst), *world);
                    if (!spawned) return std::unexpected(spawned.error());
                } else {
                    if (auto r = prefabs->register_instance(std::move(*inst)); !r) return r;
                }
            } else {
                (void)prefabs->remove_instance(op.target_id, world);
            }
            return {};
        }

        if (op.kind == "set_subsystem_property") {
            if (!setter) {
                return make_error(ErrorCode::UnsupportedFeature,
                                  "No F3-A SubsystemInspector callback bound to CommandStack.");
            }
            // Subsystem inspector expects plain string values (unwrap JSON string quotes if quoted).
            std::string val_str(value_json);
            if (val_str.size() >= 2u && val_str.front() == '"' && val_str.back() == '"') {
                std::string unquoted;
                if (!glz::read_json(unquoted, val_str)) {
                    val_str = std::move(unquoted);
                }
            }
            return setter(op.target_id, op.property_path, val_str);
        }

        return make_error(ErrorCode::InvalidArgument, "Unsupported EditOp kind: " + op.kind);
    };
}

} // namespace yr::prefab
