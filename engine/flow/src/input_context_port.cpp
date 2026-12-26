#include "yunreal/flow/input_context_port.hpp"

#include <algorithm>

namespace yr::flow {

PlatformInputContextPort::PlatformInputContextPort(platform::InputActionSystem* input)
    : input_(input) {
    if (input_ && !input_->context().empty()) {
        base_context_ = input_->context();
    }
}

void PlatformInputContextPort::register_default_flow_contexts(platform::InputActionSystem& input) {
    using platform::ActionDef;
    using platform::ActionKind;

    const std::vector<ActionDef> ui_nav_actions = {
        {.name = "ui_up", .kind = ActionKind::Button, .bindings = {"key:up", "key:w", "pad:dpup", "pad:lefty-"}},
        {.name = "ui_down", .kind = ActionKind::Button, .bindings = {"key:down", "key:s", "pad:dpdown", "pad:lefty+"}},
        {.name = "ui_left", .kind = ActionKind::Button, .bindings = {"key:left", "key:a", "pad:dpleft", "pad:leftx-"}},
        {.name = "ui_right", .kind = ActionKind::Button, .bindings = {"key:right", "key:d", "pad:dpright", "pad:leftx+"}},
        {.name = "ui_confirm", .kind = ActionKind::Button, .bindings = {"key:return", "key:space", "pad:a"}},
        {.name = "ui_cancel", .kind = ActionKind::Button, .bindings = {"key:escape", "key:backspace", "pad:b"}},
        {.name = "ui_tab_next", .kind = ActionKind::Button, .bindings = {"key:tab", "pad:rightshoulder"}},
        {.name = "ui_tab_prev", .kind = ActionKind::Button, .bindings = {"pad:leftshoulder"}},
        {.name = "ui_pause", .kind = ActionKind::Button, .bindings = {"key:escape", "pad:start"}},
    };

    for (std::string_view ctx : {"ui_title", "ui_saveload", "ui_loading", "ui_pause",
                                 "ui_settings", "ui_camera", "ui_ending", "ui_focus_lost"}) {
        input.define(ctx, ui_nav_actions);
    }

    // Over a gameplay script's own contexts (FlowHostProfile::system_layer): pause and nothing else.
    input.define(kFlowSystemContext, {
        {.name = "ui_pause", .kind = ActionKind::Button, .bindings = {"key:escape", "pad:start"}},
    });
    input.define("gameplay", {
        {.name = "move_x", .kind = ActionKind::Axis, .bindings = {"-key:a", "key:d", "pad:leftx"}},
        {.name = "move_y", .kind = ActionKind::Axis, .bindings = {"-key:s", "key:w", "pad:lefty"}},
        {.name = "ui_pause", .kind = ActionKind::Button, .bindings = {"key:escape", "pad:start"}},
        {.name = "interact", .kind = ActionKind::Button, .bindings = {"key:e", "pad:a"}},
    });
}

std::optional<ui::UiNavAction> PlatformInputContextPort::poll_nav_action(
    const platform::InputActionSystem& input) {
    if (input.action_pressed("ui_up")) return ui::UiNavAction::Up;
    if (input.action_pressed("ui_down")) return ui::UiNavAction::Down;
    if (input.action_pressed("ui_left")) return ui::UiNavAction::Left;
    if (input.action_pressed("ui_right")) return ui::UiNavAction::Right;
    if (input.action_pressed("ui_confirm")) return ui::UiNavAction::Confirm;
    if (input.action_pressed("ui_cancel")) return ui::UiNavAction::Cancel;
    if (input.action_pressed("ui_tab_next")) return ui::UiNavAction::TabNext;
    if (input.action_pressed("ui_tab_prev")) return ui::UiNavAction::TabPrev;
    if (input.action_pressed("ui_pause")) return ui::UiNavAction::Pause;
    return std::nullopt;
}

InputContextSnapshot PlatformInputContextPort::capture() const {
    InputContextSnapshot snap;
    snap.base_context = (input_ && !input_->context().empty()) ? input_->context() : base_context_;
    if (input_) {
        // The real stack: gameplay scripts push layers too, and those must survive a Pause.
        const auto& layers = input_->layers();
        for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
            snap.pushed_layers.push_back({.context = it->context, .priority = it->priority, .block_lower = it->block_lower});
        }
    } else {
        snap.pushed_layers = pushed_meta_;
    }
    return snap;
}

Result<void> PlatformInputContextPort::push_layer(std::string_view context_name,
                                                  i32 priority,
                                                  bool block_lower) {
    if (fail_next_) {
        fail_next_ = false;
        return make_error(ErrorCode::Unknown, "Injected input context push failure.");
    }
    if (context_name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Input context name cannot be empty.");
    }
    if (input_) {
        input_->push_context(context_name, priority, block_lower);
    }
    std::erase_if(pushed_meta_, [&](const auto& l) { return l.context == context_name; });
    pushed_meta_.push_back({.context = std::string(context_name), .priority = priority, .block_lower = block_lower});
    return {};
}

Result<void> PlatformInputContextPort::pop_layer(std::string_view context_name) {
    if (fail_next_) {
        fail_next_ = false;
        return make_error(ErrorCode::Unknown, "Injected input context pop failure.");
    }
    if (input_) {
        input_->pop_context(context_name);
    }
    std::erase_if(pushed_meta_, [&](const auto& l) { return l.context == context_name; });
    return {};
}

Result<void> PlatformInputContextPort::set_base_context(std::string_view context_name) {
    if (fail_next_) {
        fail_next_ = false;
        return make_error(ErrorCode::Unknown, "Injected input base context failure.");
    }
    if (context_name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Base input context name cannot be empty.");
    }
    if (input_) {
        input_->restore_contexts(context_name, {}); // a new base starts clean, whoever pushed the layers
    }
    pushed_meta_.clear();
    base_context_ = std::string(context_name);
    return {};
}

Result<void> PlatformInputContextPort::restore(const InputContextSnapshot& snapshot) {
    if (fail_next_) {
        fail_next_ = false;
        return make_error(ErrorCode::Unknown, "Injected input context restore failure.");
    }
    if (input_) {
        std::vector<platform::ContextLayer> layers;
        for (auto it = snapshot.pushed_layers.rbegin(); it != snapshot.pushed_layers.rend(); ++it) {
            layers.push_back({.context = it->context, .priority = it->priority, .block_lower = it->block_lower});
        }
        input_->restore_contexts(snapshot.base_context.empty() ? input_->context() : snapshot.base_context,
                                 std::move(layers));
    }
    base_context_ = snapshot.base_context;
    pushed_meta_ = snapshot.pushed_layers;
    return {};
}

std::string PlatformInputContextPort::active_context() const {
    const auto st = context_stack();
    return st.empty() ? base_context_ : st.front();
}

std::vector<std::string> PlatformInputContextPort::context_stack() const {
    if (input_) {
        return input_->context_stack();
    }
    // Headless mock order matches G1-a: highest priority first, base context last.
    std::vector<InputContextSnapshot::PushedLayer> sorted = pushed_meta_;
    std::ranges::stable_sort(sorted, [](const auto& a, const auto& b) { return a.priority > b.priority; });
    std::vector<std::string> out;
    out.reserve(sorted.size() + 1u);
    for (const auto& l : sorted) out.push_back(l.context);
    if (!base_context_.empty()) out.push_back(base_context_);
    return out;
}

} // namespace yr::flow
