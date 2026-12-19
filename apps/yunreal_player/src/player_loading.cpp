#include "player_loading.hpp"

#include "player_hud.hpp"
#include "player_input.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <vector>

namespace yr::player {

namespace {

constexpr f32 kBarWidth = 900.0f; // virtual pixels
constexpr i32 kKeyEscape = 27;    // SDLK_ESCAPE

} // namespace

std::string loading_tree_json(const runtime::PreloadProgress& progress) {
    const f32 frac = progress.total == 0u
                         ? 1.0f
                         : std::clamp(static_cast<f32>(progress.done) / static_cast<f32>(progress.total), 0.0f, 1.0f);
    return std::format(
        R"({{"type":"panel","size":[1920,1080],"anchor":[0.5,0.5],"children":[)"
        R"({{"type":"panel","anchor":[0.5,0.5],"size":[8000,8000],"background":[0.02,0.03,0.05,1]}},)"
        R"({{"type":"text","anchor":[0.5,0.62],"text":"불러오는 중 {} / {}","fontSize":30,"color":[0.9,0.92,0.95,1]}},)"
        R"({{"type":"panel","anchor":[0.5,0.68],"size":[{},12],"background":[1,1,1,0.15],"cornerRadius":6,)"
        R"("children":[{{"type":"panel","anchor":[0,0],"size":[{:.3f},12],"background":[0.95,0.75,0.25,1],)"
        R"("cornerRadius":6}}]}}]}})",
        progress.done, progress.total, kBarWidth, std::max(kBarWidth * frac, 0.001f));
}

bool loading_event_quits(const platform::Event& ev) noexcept {
    return ev.type == platform::EventType::Quit ||
           (ev.type == platform::EventType::KeyDown && ev.key_code == kKeyEscape);
}

bool run_loading_screen(platform::IWindow& window,
                        runtime::EngineRuntime& runtime,
                        PlayerHostServices& host,
                        PlayerHudOverlay& hud,
                        const std::function<void()>& present,
                        bool prewarm) {
    const auto preload_start = std::chrono::steady_clock::now();
    runtime.begin_preload();
    std::vector<platform::Event> events;
    bool open = true;
    for (;;) {
        window.poll_events(events);
        for (const auto& ev : events) {
            host.input.handle_event(ev); // keep held-key state consistent for the game afterwards
            open = open && !loading_event_quits(ev);
        }
        if (!open || window.should_close()) {
            open = false;
            break;
        }
        const runtime::PreloadProgress progress = runtime.poll_preload();
        if (progress.finished) {
            const std::chrono::duration<double> preload_s = std::chrono::steady_clock::now() - preload_start;
            yr::log_info(std::format("Scene preload: {:.2f} s, {} assets", preload_s.count(), progress.total));
            if (prewarm) {
                // Phase B2: lazy builds and pipeline creation behind the loading overlay (already
                // presented at 100 %), not in the first gameplay frame.
                const auto t0 = std::chrono::steady_clock::now();
                if (auto r = runtime.prewarm_frames(2); !r) {
                    yr::log_warn("Scene prewarm failed: " + describe(r.error()));
                } else {
                    const std::chrono::duration<double> dt = std::chrono::steady_clock::now() - t0;
                    yr::log_info(std::format("Scene prewarm: {:.2f} s, {} pipelines created", dt.count(), *r));
                }
            }
            break;
        }
        const script::ScriptUiCommand draw{.kind = script::ScriptUiCommand::Kind::Draw,
                                           .id = kLoadingUiId,
                                           .json = loading_tree_json(progress)};
        (void)hud.apply_ui_commands(std::span(&draw, 1u));
        present();
    }
    const script::ScriptUiCommand remove{.kind = script::ScriptUiCommand::Kind::Remove, .id = kLoadingUiId};
    (void)hud.apply_ui_commands(std::span(&remove, 1u));
    return open;
}

} // namespace yr::player
