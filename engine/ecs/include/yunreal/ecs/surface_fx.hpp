#pragma once

// Phase I-4 general-purpose shader effects. Everything is off by default: a scene without these
// components, or with every `enabled` false, creates no pipeline, texture or pass.
//   SurfaceFx  on a MeshRenderer / SkinnedCharacter entity: dissolve, fluid texture, see-through
//   ScreenFx   on any one entity (the first one wins): layer reveal, refraction, fluid backdrop

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>

namespace yr::ecs {

/// Dissolve / reveal of one object. progress 0 = intact (the ordinary pipeline draws it),
/// 1 = gone (nothing is drawn). Animate progress either way to appear or disappear.
struct DissolveFx {
    bool enabled = false;
    f32 progress = 0.0f;
    /// noise | fluid (the density of `SurfaceFx.fluid`) | sweep (along `direction`) | radial (from
    /// `origin`) | cutaway (hole between the camera and `target`, so walls stop hiding it)
    std::string mask = "noise";
    std::string space = "object";                ///< object | world | uv: where noise and shapes live
    f32 noise_scale_m = 0.25f;                   ///< noise feature size (m; UV units with space = uv)
    f32 noise_amount = 0.35f;                    ///< 0-1 noise share of sweep / radial / cutaway
    std::array<f32, 3> direction{0.0f, 1.0f, 0.0f}; ///< sweep: this side goes last
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};    ///< radial: centre in `space`
    bool invert = false;                         ///< sweep / radial start from the other end
    std::string target;                          ///< cutaway: entity id to keep visible
    f32 radius_m = 1.2f;                         ///< cutaway: hole radius at progress 1
    f32 edge_width = 0.08f;                      ///< glowing band, share of the mask range
    std::array<f32, 3> edge_color{1.0f, 0.25f, 0.03f};
    f32 edge_intensity = 6.0f;                   ///< HDR emissive of the band (feeds bloom)
    f32 stealth = 0.0f;                          ///< 0-1: the dissolved part stays as a refracting cloak
    f32 stealth_refraction = 0.35f;              ///< 0-1 how far the cloak bends the background
    bool cut_shadow = true;                      ///< the shadow dissolves with the object
    u32 seed = 0;
};

/// The engine's baked 2D fluid simulation (render/fluid_texture.hpp) as a layer of any material.
struct FluidSurfaceFx {
    bool enabled = false;
    std::string source = "ink"; ///< ink (tiles) | smoke | fire (one upright plume)
    f32 viscosity = 0.1f;       ///< 0 thin and curly .. 1 syrup; a change bakes another texture
    f32 speed = 1.0f;           ///< playback rate; 0 freezes
    u32 resolution = 128;       ///< texels per side of a frame: 32 | 64 | 128 | 256
    u32 seed = 0;
    std::array<f32, 3> color_a{0.15f, 0.75f, 1.0f}; ///< linear colour where the fluid is bright
    std::array<f32, 3> color_b{0.02f, 0.08f, 0.35f}; ///< ... and where it is dark
    f32 intensity = 2.0f;       ///< HDR emissive multiplier (0 = lit albedo only)
    f32 opacity = 1.0f;         ///< 0-1 cover over the base material
    std::array<f32, 2> tiling{1.0f, 1.0f}; ///< repeats per UV unit (per metre with object / world)
    std::array<f32, 2> scroll{0.0f, 0.0f}; ///< UV per second
    std::string space = "uv";   ///< uv | object | world (triplanar)
    f32 fresnel = 0.0f;         ///< 0-1: fade the face-on part (shield rim)
};

/// The object shows through whatever hides it (x-ray silhouette).
struct SeeThroughFx {
    bool enabled = false;
    std::array<f32, 3> color{0.25f, 0.8f, 1.0f};
    f32 intensity = 1.5f;
    f32 opacity = 0.6f;
    f32 radius = 0.0f; ///< screen-height share of a round window around `center`; 0 = whole screen
    std::array<f32, 2> center{0.5f, 0.5f}; ///< screen UV
};

struct SurfaceFx {
    DissolveFx dissolve;
    FluidSurfaceFx fluid;
    SeeThroughFx see_through;
};

/// Reveal of a whole screen layer. progress 1 = the layer is fully visible (no pass runs),
/// 0 = fully covered.
struct RevealFx {
    bool enabled = false;
    f32 progress = 1.0f;
    std::string layer = "scene"; ///< scene (3D image) | ui (the frontend UI over the image)
    std::string mask = "noise";  ///< noise | fluid | sweep | radial
    /// What hides the layer: color | snapshot (the image frozen by screen_fx.snapshot or a
    /// transition) | fluid | scan (depth / normal hologram). The ui layer is always uncovered onto
    /// the image below it.
    std::string cover = "color";
    std::array<f32, 3> cover_color{0.0f, 0.0f, 0.0f};
    f32 noise_scale = 0.12f;  ///< feature size, share of the screen height
    f32 noise_amount = 0.25f; ///< 0-1 noise share of sweep / radial
    f32 angle_deg = 0.0f;     ///< sweep direction: 0 = left to right, 90 = top to bottom
    std::array<f32, 2> center{0.5f, 0.5f}; ///< radial centre (screen UV)
    bool invert = false;
    f32 edge_width = 0.05f;
    std::array<f32, 3> edge_color{0.3f, 0.85f, 1.0f};
    f32 edge_intensity = 1.5f;
    u32 seed = 0;
};

/// Continuous refraction of the image. Shockwave rings are events (screen_fx.shockwave).
struct DistortionFx {
    bool enabled = false;
    std::string kind = "heat";   ///< heat | underwater | glass
    std::string layer = "scene"; ///< scene | all (the frontend UI too)
    f32 strength = 0.5f;         ///< 0-1
    f32 scale = 1.0f;            ///< pattern size multiplier
    f32 speed = 1.0f;
    f32 dispersion = 0.0f;       ///< 0-1 colour fringes
    std::array<f32, 4> rect{0.0f, 0.0f, 1.0f, 1.0f}; ///< screen UV x0, y0, x1, y1
    f32 softness = 0.1f;         ///< fade at the rect border (UV); screen borders never fade
    std::array<f32, 3> tint{0.35f, 0.75f, 0.85f};
    f32 tint_amount = 0.0f;      ///< 0-1
};

/// Fluid drawn over the 3D image and under the UI: lobby and menu backgrounds, panels.
struct FluidBackdropFx {
    bool enabled = false;
    std::string source = "ink";
    f32 viscosity = 0.3f;
    f32 speed = 0.5f;
    u32 resolution = 128;
    u32 seed = 0;
    std::array<f32, 3> color_a{0.1f, 0.45f, 0.7f};
    std::array<f32, 3> color_b{0.02f, 0.04f, 0.12f};
    f32 opacity = 1.0f;
    f32 tiling = 1.0f; ///< repeats per screen height
    std::array<f32, 4> rect{0.0f, 0.0f, 1.0f, 1.0f};
    f32 softness = 0.0f;
};

/// Look of scene / mode transitions. While enabled every scene transition of the engine
/// (EngineRuntime::begin_scene_transition) is shown with it, and so is a held input action.
struct FxTransition {
    bool enabled = false;
    f32 duration_s = 1.2f;
    std::string mask = "radial"; ///< as RevealFx.mask
    f32 refraction = 0.6f;       ///< 0-1 lens distortion, strongest half way
    f32 noise_amount = 0.25f;
    f32 edge_width = 0.06f;
    std::array<f32, 3> edge_color{0.25f, 0.6f, 1.0f};
    f32 edge_intensity = 0.9f;
    std::array<f32, 2> center{0.5f, 0.5f};
    /// Input action with the Hold trigger (yr.define trigger = "Hold"): the image charges up while
    /// it is held and a shockwave fires when the hold completes. Empty = none.
    std::string hold_action;
};

struct ScreenFx {
    RevealFx reveal;
    DistortionFx distortion;
    FluidBackdropFx backdrop;
    FxTransition transition;
};

/// Range and enum check (the limits of schemas/yun.scene.schema.json); the message names the field.
[[nodiscard]] Result<void> validate_surface_fx(const SurfaceFx& fx);
[[nodiscard]] Result<void> validate_screen_fx(const ScreenFx& fx);

/// Mask threshold of a dissolve: a point with mask value m is gone when m < t and glows for
/// t <= m < t + band. progress 0 leaves every m >= 0 untouched, 1 removes every m <= 1.
struct FxThreshold {
    f32 t = 0.0f;
    f32 band = 0.0f;
};
[[nodiscard]] FxThreshold fx_threshold(f32 progress, f32 edge_width) noexcept;

} // namespace yr::ecs
