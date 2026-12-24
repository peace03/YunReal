#pragma once

// Phase H-b lens droplets: what is on the camera lens (rain film, water splash, dust), advanced by
// the simulation step from the weather rain weight, the camera pitch and the cover above the camera.
// Pure model: the runtime feeds it, the PostFX pass draws it. Disabled = always empty.

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"

#include <array>
#include <string_view>

namespace yr::ecs {

struct LensState {
    f32 wet = 0.0f;    ///< 0-1 rain film coverage
    f32 splash = 0.0f; ///< 0-1 water splash coverage
    f32 dust = 0.0f;   ///< 0-1 dust coverage
    f32 life_s = 0.0f; ///< seconds of rain that reached the lens (drop life cycles; frozen when dry)
    f32 flow = 0.0f;   ///< integrated trickle distance
    std::array<f32, 2> splash_uv{0.5f, 0.75f};
    u32 splash_count = 0; ///< pattern seed of the water splash
    u32 dust_count = 0;

    [[nodiscard]] bool active() const noexcept { return wet > 0.0f || splash > 0.0f || dust > 0.0f; }
};

struct LensInput {
    f32 rain = 0.0f;       ///< live weather rain weight 0-1
    f32 forward_y = 0.0f;  ///< camera forward y: -1 straight down .. 1 straight up
    f32 indoor = 0.0f;     ///< 0 open sky .. 1 fully covered
};

/// Share of the rain a lens catches at this pitch: 0.1 looking down, 0.6 level, 1 looking up.
[[nodiscard]] f32 lens_rain_exposure(f32 forward_y) noexcept;

/// One simulation step. lens_droplets_enabled = false clears the state.
void advance_lens(LensState& s, const PostProcessVolume& vol, const LensInput& in, f32 dt) noexcept;

enum class LensSplashKind : u8 { Water, Dust };
[[nodiscard]] bool parse_lens_splash_kind(std::string_view name, LensSplashKind& out) noexcept;

/// camera.splash: adds a splash of `intensity` 0-1 that hit the lens at `uv` (0,0 = top left).
void splash_lens(LensState& s, LensSplashKind kind, f32 intensity, std::array<f32, 2> uv) noexcept;

} // namespace yr::ecs
