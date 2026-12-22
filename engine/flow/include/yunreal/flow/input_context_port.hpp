#pragma once

// Item 235 (Phase G1-b): Non-owning port to G1-a's yr::platform::InputActionSystem context stack.
// engine/flow never duplicates an input context stack; it directly pushes/pops prioritized layers
// (input_priority::kUi > kCutscene > kVehicle > kMovement) on InputActionSystem and captures/restores
// the exact stack snapshot inside atomic transactions.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/ui/ui_backend.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::flow {

/// Snapshot of G1-a InputActionSystem's context stack captured before a screen transition.
struct InputContextSnapshot {
    std::string base_context;
    struct PushedLayer {
        std::string context;
        i32 priority = 0;
        bool block_lower = false;
        [[nodiscard]] bool operator==(const PushedLayer&) const = default;
    };
    std::vector<PushedLayer> pushed_layers; ///< bottom-to-top push order

    [[nodiscard]] std::string top_context() const {
        return pushed_layers.empty() ? base_context : pushed_layers.back().context;
    }

    [[nodiscard]] bool operator==(const InputContextSnapshot&) const = default;
};

/// Thin port over G1-a's input context stack for rollback-safe atomic transactions.
class IInputContextPort {
public:
    virtual ~IInputContextPort() = default;

    [[nodiscard]] virtual InputContextSnapshot capture() const = 0;
    [[nodiscard]] virtual Result<void> push_layer(std::string_view context_name,
                                                  i32 priority,
                                                  bool block_lower) = 0;
    [[nodiscard]] virtual Result<void> pop_layer(std::string_view context_name) = 0;
    [[nodiscard]] virtual Result<void> set_base_context(std::string_view context_name) = 0;
    [[nodiscard]] virtual Result<void> restore(const InputContextSnapshot& snapshot) = 0;
    [[nodiscard]] virtual std::string active_context() const = 0;
    [[nodiscard]] virtual std::vector<std::string> context_stack() const = 0;
};

/// Direct adapter to G1-a's yr::platform::InputActionSystem (item 234).
class PlatformInputContextPort final : public IInputContextPort {
public:
    explicit PlatformInputContextPort(platform::InputActionSystem* input = nullptr);

    void set_input(platform::InputActionSystem* input) noexcept { input_ = input; }
    [[nodiscard]] platform::InputActionSystem* input() const noexcept { return input_; }

    /// Registers standard keyboard + gamepad navigation bindings for UI contexts and gameplay pause.
    static void register_default_flow_contexts(platform::InputActionSystem& input);

    /// Polls semantic UiNavAction edges from G1-a's active input context for this step.
    [[nodiscard]] static std::optional<ui::UiNavAction> poll_nav_action(
        const platform::InputActionSystem& input);

    /// Test hook: next mutating call fails cleanly without modifying state.
    void fail_next_for_test(bool enable) noexcept { fail_next_ = enable; }

    [[nodiscard]] InputContextSnapshot capture() const override;
    [[nodiscard]] Result<void> push_layer(std::string_view context_name,
                                          i32 priority,
                                          bool block_lower) override;
    [[nodiscard]] Result<void> pop_layer(std::string_view context_name) override;
    [[nodiscard]] Result<void> set_base_context(std::string_view context_name) override;
    [[nodiscard]] Result<void> restore(const InputContextSnapshot& snapshot) override;
    [[nodiscard]] std::string active_context() const override;
    [[nodiscard]] std::vector<std::string> context_stack() const override;

private:
    platform::InputActionSystem* input_ = nullptr;
    // Mirrors layer metadata (priority, block_lower) pushed through this port so restore()
    // can replay G1-a push_context()/pop_context() accurately on rollback/OnPop/OnFocusLost.
    std::string base_context_ = "gameplay";
    std::vector<InputContextSnapshot::PushedLayer> pushed_meta_;
    bool fail_next_ = false;
};

} // namespace yr::flow
