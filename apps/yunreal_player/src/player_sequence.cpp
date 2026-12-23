#include "player_sequence.hpp"

#include "player_hud.hpp"

#include "yunreal/platform/input_actions.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::player {

namespace sequence_ui {

struct Node {
    std::string type;
    std::array<f32, 2> anchor{0.0f, 0.0f};
    std::array<f32, 2> offset{0.0f, 0.0f};
    f32 padding = 0.0f;
    f32 gap = 0.0f;
    std::string align = "center";
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    std::string text;
    f32 fontSize = 32.0f;
    f32 wrapWidth = 0.0f;
    std::vector<Node> children;
};

} // namespace sequence_ui

void step_sequence_input(runtime::EngineRuntime& runtime, platform::InputActionSystem& input) {
    runtime.sync_sequence_input(input);
    if (runtime.sequence_blocks_input() && input.action_pressed(runtime::kSequenceSkipAction) && runtime.skip_sequence()) {
        runtime.sync_sequence_input(input); // gameplay reads its input in this very step
    }
}

void SequenceOverlay::update(const runtime::EngineRuntime& runtime, PlayerHudOverlay& hud, std::string_view locale) {
    const runtime::SequenceView view = runtime.sequence_view(locale);
    if (!view.active && !shown_) return;
    hud.set_script_hidden(view.active && !view.authoring);
    shown_ = view.active;
    script::ScriptUiCommand command{.kind = script::ScriptUiCommand::Kind::Remove, .id = std::string(PlayerHudOverlay::kSequenceTree)};
    if (view.active) {
        // One stack anchored to the bottom centre: a panel root would shrink to its content.
        sequence_ui::Node root{.type = "stack", .anchor = {0.5f, 1.0f}, .offset = {0.0f, -40.0f}, .gap = 8.0f};
        for (const auto& s : view.subtitles) {
            if (s.text.empty()) continue;
            root.children.push_back({.type = "subtitle", .padding = 10.0f,
                                     .text = s.speaker.empty() ? s.text : s.speaker + ": " + s.text, .wrapWidth = 1200.0f});
        }
        if (view.skippable && view.blocks_input && !view.authoring) {
            root.children.push_back({.type = "text", .color = {1.0f, 1.0f, 1.0f, 0.6f},
                                     .text = locale.starts_with("ko") ? "Space / B 길게 눌러 건너뛰기" : "Hold Space / B to skip",
                                     .fontSize = 22.0f});
        }
        if (!root.children.empty()) {
            command.kind = script::ScriptUiCommand::Kind::Draw;
            (void)glz::write_json(root, command.json);
        }
    }
    (void)hud.apply_ui_commands(std::span(&command, 1u));
}

} // namespace yr::player
