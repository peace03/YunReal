// Phase I-4 effect presets (fx.presets, `preset` of surface_fx.set / screen_fx.set). Data only: each is
// the JSON the same tool accepts, so a preset can be read, copied and changed.
#pragma once

#include <array>
#include <string_view>

namespace yr::runtime::fx_presets {

struct Preset {
    std::string_view name;
    std::string_view target; ///< surface | screen
    std::string_view use_for;
    std::string_view json;
};

inline constexpr std::array kPresets{
    Preset{"burn_away", "surface", "an object burns or crumbles away, or assembles when run backwards",
           R"({"dissolve":{"enabled":true,"mask":"noise","noise_scale_m":0.18,"edge_width":0.12,"edge_color":[1,0.2,0.02],"edge_intensity":6}})"},
    Preset{"hologram_build", "surface", "an object prints itself upward: spawning, crafting, scanning",
           R"({"dissolve":{"enabled":true,"mask":"sweep","direction":[0,-1,0],"noise_amount":0.12,"noise_scale_m":0.06,"edge_width":0.1,"edge_color":[0.04,0.5,1],"edge_intensity":5}})"},
    Preset{"frost_shatter", "surface", "pale crystalline break-up spreading from a hit point (set dissolve.origin)",
           R"({"dissolve":{"enabled":true,"mask":"radial","noise_amount":0.45,"noise_scale_m":0.3,"edge_width":0.06,"edge_color":[0.7,0.9,1],"edge_intensity":5}})"},
    Preset{"stealth_cloak", "surface", "a character or vehicle turns into a refracting outline",
           R"({"dissolve":{"enabled":true,"mask":"noise","noise_scale_m":0.35,"edge_width":0.05,"edge_color":[0.4,0.8,1],"edge_intensity":3,"stealth":1,"stealth_refraction":0.4}})"},
    Preset{"wall_cutaway", "surface", "a wall opens a hole so the character behind it stays visible (set dissolve.target)",
           R"({"dissolve":{"enabled":true,"mask":"cutaway","progress":1,"radius_m":1.6,"noise_amount":0.15,"noise_scale_m":0.2,"edge_width":0.04,"edge_intensity":0}})"},
    Preset{"xray_silhouette", "surface", "allies, targets or quest items stay readable through walls",
           R"({"see_through":{"enabled":true,"color":[0.25,0.8,1],"intensity":1.5,"opacity":0.7}})"},
    Preset{"energy_shield", "surface", "force field on a transparent dome or panel",
           R"({"fluid":{"enabled":true,"source":"ink","viscosity":0.15,"speed":1.2,"space":"object","tiling":[0.45,0.45],"color_a":[0.1,0.7,1],"color_b":[0.02,0.1,0.8],"intensity":1.6,"opacity":0.75,"fresnel":0.6}})"},
    Preset{"portal", "surface", "swirling surface of a gate, screen or magic pool",
           R"({"fluid":{"enabled":true,"source":"ink","viscosity":0.35,"speed":1.6,"space":"uv","tiling":[1,1],"color_a":[1,0.22,0.75],"color_b":[0.05,0.005,0.22],"intensity":0.9,"opacity":1}})"},
    Preset{"smoke_wall", "surface", "slow smoke or mist over a blended plane",
           R"({"fluid":{"enabled":true,"source":"smoke","viscosity":0.1,"speed":0.7,"space":"uv","color_a":[0.55,0.56,0.6],"color_b":[0.12,0.12,0.14],"intensity":0.6,"opacity":0.9}})"},
    Preset{"scan_reveal", "screen", "the world appears out of a wireframe scan: detective vision, boot-up, loading in",
           R"({"reveal":{"enabled":true,"mask":"sweep","cover":"scan","noise_amount":0.08,"edge_width":0.05,"cover_color":[0,0.02,0.04],"edge_color":[0.25,0.85,1]}})"},
    Preset{"ink_wipe", "screen", "organic wipe to a flat colour: chapter card, memory, death",
           R"({"reveal":{"enabled":true,"mask":"fluid","cover":"color","cover_color":[0.02,0.02,0.03],"edge_width":0.12,"edge_intensity":0.25,"edge_color":[0.5,0.5,0.6]},"backdrop":{"viscosity":0.3,"speed":0.4}})"},
    Preset{"ui_dissolve", "screen", "the frontend UI (menu, HUD) appears or disappears over the running image",
           R"({"reveal":{"enabled":true,"layer":"ui","mask":"noise","noise_scale":0.08,"edge_width":0.08,"edge_color":[0.35,0.8,1],"edge_intensity":0.8}})"},
    Preset{"heat_haze", "screen", "hot air over fire, engines or desert ground (narrow it with distortion.rect)",
           R"({"distortion":{"enabled":true,"kind":"heat","strength":0.5,"speed":1,"softness":0.15}})"},
    Preset{"underwater", "screen", "the camera is below the surface",
           R"({"distortion":{"enabled":true,"kind":"underwater","strength":0.7,"speed":0.8,"dispersion":0.3,"tint":[0.35,0.75,0.85],"tint_amount":0.55}})"},
    Preset{"frosted_panel", "screen", "ribbed glass behind a menu panel (set distortion.rect)",
           R"({"distortion":{"enabled":true,"kind":"glass","strength":0.6,"scale":0.6,"dispersion":0.2,"softness":0.01}})"},
    Preset{"lobby_fluid", "screen", "moving colour under a main menu, lobby or loading screen",
           R"({"backdrop":{"enabled":true,"source":"ink","viscosity":0.4,"speed":0.35,"tiling":0.8,"color_a":[0.16,0.5,0.72],"color_b":[0.03,0.05,0.14],"opacity":1}})"},
    Preset{"ripple_transition", "screen", "scene and mode changes (also holds) run through a refracting radial reveal",
           R"({"transition":{"enabled":true,"mask":"radial","duration_s":1.2,"refraction":0.6,"noise_amount":0.2,"edge_color":[0.25,0.6,1],"edge_intensity":0.9}})"},
};

} // namespace yr::runtime::fx_presets
