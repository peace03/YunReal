#pragma once

// Item 239 (Phase G2-c): what the player adds to a running cutscene (runtime sequence.*): the blocking
// input context with hold-to-skip, subtitles and the skip prompt. No cutscene = no work, no pixels.

#include <string_view>

namespace yr::platform {
class InputActionSystem;
}
namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

class PlayerHudOverlay;

/// Before every fixed step: pushes / pops the "sequence" context and skips on the held action.
void step_sequence_input(runtime::EngineRuntime& runtime, platform::InputActionSystem& input);

/// Once per frame after the steps: subtitles, prompt, and hiding the gameplay HUD meanwhile.
class SequenceOverlay {
public:
    void update(const runtime::EngineRuntime& runtime, PlayerHudOverlay& hud, std::string_view locale);

private:
    bool shown_ = false;
};

} // namespace yr::player
