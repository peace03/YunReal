// Phase I-4: runtime state of SurfaceFx / ScreenFx (runtime_fx.cpp, runtime_fx_mcp.cpp). Created by
// the first enabled effect or fx tool call; a scene without effects never has it.
#pragma once

#include "runtime_internal.hpp"

#include "yunreal/ecs/surface_fx.hpp"
#include "yunreal/render/fluid_texture.hpp"
#include "yunreal/render/screen_fx.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::runtime {

/// One expanding refraction ring (screen_fx.shockwave).
struct FxShockwave {
    bool world = false;
    std::array<f32, 3> center{0.5f, 0.5f, 0.0f}; ///< screen UV, or metres when `world`
    f32 strength = 0.6f;    ///< 0-1
    f32 radius = 0.8f;      ///< final radius: screen heights, or metres when `world`
    f32 width = 0.2f;       ///< ring thickness, share of the radius
    f32 duration_s = 0.8f;
    f32 dispersion = 0.3f;
    f32 glow = 0.1f;
    std::optional<f32> progress; ///< fixed 0-1 position (captures); else it plays once
    f32 age_s = 0.0f;
};

struct EngineRuntime::Impl::FxRuntime {
    render::FluidTextureCache fluids;
    render::ScreenFxPass scene_pass;
    render::ScreenFxPass ui_pass; ///< own copies: the UI target has another size and format
    f64 clock_s = 0.0; ///< real seconds: runs in slow motion and while the game is paused
    std::vector<FxShockwave> waves;

    /// surface_fx.set / screen_fx.set `animate`: progress of a dissolve or of the screen reveal.
    struct Tween {
        std::string entity; ///< "" = ScreenFx.reveal
        f32 from = 0.0f;
        f32 to = 1.0f;
        f32 duration_s = 1.0f;
        f32 elapsed_s = 0.0f;
    };
    std::vector<Tween> tweens;

    /// Fluid playback position, integrated so a speed change does not jump.
    struct Phase {
        f64 clock_s = 0.0;
        f32 frame = 0.0f;
        std::array<f32, 2> scroll{0.0f, 0.0f};
    };
    std::unordered_map<u64, Phase> phases; ///< by entity id; 0 = ScreenFx

    struct Transition {
        bool active = false;
        f32 progress = 0.0f;
        std::optional<f32> held; ///< screen_fx.transition progress: stay there
        ecs::FxTransition look;
        u64 scene_id = 0;       ///< world_stream transition being followed (0 = none)
        bool waiting = false;   ///< snapshot up, the new level still warms behind it
        std::string source;     ///< "tool" | "scene" | "hold"
    } transition;
    u64 seen_scene_id = 0; ///< last world_stream transition handled

    f32 hold = 0.0f;        ///< input progress 0-1
    f32 charge = 0.0f;      ///< eased hold shown on screen
    bool hold_fired = false;

    /// This frame's passes (built by begin_fx_frame).
    render::ScreenFxFrame scene_frame;
    render::ScreenFxFrame ui_frame;
    rhi::TextureHandle screen_fluid{};
    std::unordered_set<std::string> warned;
    std::string last_error;

    [[nodiscard]] Phase& advance_phase(u64 key, f32 fps, f32 speed, const std::array<f32, 2>& scroll_per_s);
};

} // namespace yr::runtime
