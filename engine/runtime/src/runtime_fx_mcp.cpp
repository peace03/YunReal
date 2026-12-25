// Phase I-4 MCP tools: surface_fx.set / get, screen_fx.set / get / shockwave / transition / hold and the
// preset catalogue fx.presets. Component edits are partial: only the given keys change.
#include "runtime_fx.hpp"
#include "runtime_fx_presets.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace fx_json {

struct SurfaceParams {
    std::string entity;
    std::string preset;
    std::optional<glz::raw_json> dissolve;
    std::optional<glz::raw_json> fluid;
    std::optional<glz::raw_json> see_through;
    std::optional<f32> animate_to;
    f32 duration_s = 1.0f;
    bool remove = false;
};

struct ScreenParams {
    std::string preset;
    std::optional<glz::raw_json> reveal;
    std::optional<glz::raw_json> distortion;
    std::optional<glz::raw_json> backdrop;
    std::optional<glz::raw_json> transition;
    std::optional<f32> animate_to;
    f32 duration_s = 1.0f;
    bool snapshot = false;
    bool remove = false;
};

struct PresetSurface {
    std::optional<glz::raw_json> dissolve, fluid, see_through;
};
struct PresetScreen {
    std::optional<glz::raw_json> reveal, distortion, backdrop, transition;
};

struct ShockwaveParams {
    std::optional<std::array<f32, 2>> uv;
    std::optional<std::array<f32, 3>> position;
    std::string entity;
    f32 strength = 0.6f;
    f32 radius = 0.8f;
    f32 width = 0.2f;
    f32 duration_s = 0.8f;
    f32 dispersion = 0.3f;
    f32 glow = 0.1f;
    std::optional<f32> progress;
    bool clear = false;
};

struct TransitionParams {
    std::optional<f32> duration_s;
    std::string mask;
    std::optional<f32> refraction;
    std::optional<std::array<f32, 2>> center;
    std::optional<f32> progress;
    bool cancel = false;
};

struct HoldParams {
    f32 progress = 0.0f;
};

struct EntityParams {
    std::string entity;
};

struct SurfaceResponse {
    bool ok = true;
    std::string entity;
    ecs::SurfaceFx surface_fx;
    bool active = false;      ///< something of it is drawn
    bool animating = false;
    std::string renderer;     ///< mesh | character | none
    std::string note;
};

struct SurfaceList {
    bool ok = true;
    std::vector<SurfaceResponse> entities;
    u32 fluid_textures = 0;
    u64 fluid_bytes = 0;
};

struct ScreenResponse {
    bool ok = true;
    ecs::ScreenFx screen_fx;
    bool scene_pass_active = false;
    bool ui_pass_active = false;
    bool has_snapshot = false;
    bool animating = false;
    u32 shockwaves = 0;
    bool transition_active = false;
    f32 transition_progress = 0.0f;
    std::string transition_source;
    f32 hold = 0.0f;
    u32 fluid_textures = 0;
    u64 fluid_bytes = 0;
    std::string note;
};

struct PresetInfo {
    std::string name;
    std::string target;
    std::string use_for;
    glz::raw_json params;
};
struct PresetList {
    bool ok = true;
    std::vector<PresetInfo> presets;
};

template <class T>
[[nodiscard]] Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    if (params.empty()) return p;
    if (auto e = glz::read_json(p, params)) { // unknown keys fail: a misspelt parameter must not pass silently
        return make_error(ErrorCode::ParseError, std::string(tool) + ": " + glz::format_error(e, params));
    }
    return p;
}

/// Overwrites the keys of `part` in `target`; the others keep their value.
template <class T>
[[nodiscard]] Result<void> merge(T& target, const std::optional<glz::raw_json>& part, const char* name) {
    if (!part) return {};
    if (auto e = glz::read_json(target, part->str)) {
        return make_error(ErrorCode::ParseError, std::string(name) + ": " + glz::format_error(e, part->str));
    }
    return {};
}

template <class T>
[[nodiscard]] Result<std::string> write(const T& value) {
    std::string out;
    if (glz::write_json(value, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the effect state.");
    return out;
}

template <class P>
[[nodiscard]] Result<P> preset(std::string_view name, std::string_view target) {
    P p{};
    if (name.empty()) return p;
    for (const auto& entry : fx_presets::kPresets) {
        if (entry.name != name) continue;
        if (entry.target != target) {
            return make_error(ErrorCode::InvalidArgument, "Preset '" + std::string(name) + "' is a " + std::string(entry.target) +
                                                              " effect. Fix: use " + std::string(entry.target) + "_fx.set.");
        }
        if (glz::read_json(p, entry.json)) return make_error(ErrorCode::ParseError, "Broken preset " + std::string(name) + ".");
        return p;
    }
    return make_error(ErrorCode::NotFound, "Unknown preset '" + std::string(name) + "'. Fix: list them with fx.presets.");
}

[[nodiscard]] Result<void> check(const char* name, f32 v, f32 lo, f32 hi) {
    if (std::isfinite(v) && v >= lo && v <= hi) return {};
    return make_error(ErrorCode::InvalidArgument, std::string(name) + " must be " + std::to_string(lo) + " to " + std::to_string(hi) + ".");
}

constexpr const char* kSurfaceSchema =
    R"({"type":"object","required":["entity"],"additionalProperties":false,"properties":{"entity":{"type":"string","description":"entity id with a MeshRenderer or SkinnedCharacter"},"preset":{"type":"string","description":"start from a surface preset of fx.presets; the other keys override it"},"dissolve":{"type":"object","description":"enabled, progress 0 intact .. 1 gone, mask noise|fluid|sweep|radial|cutaway, space object|world|uv, noise_scale_m, noise_amount, direction [x,y,z], origin, invert, target (cutaway), radius_m, edge_width, edge_color, edge_intensity, stealth 0-1, stealth_refraction, cut_shadow, seed"},"fluid":{"type":"object","description":"enabled, source ink|smoke|fire, viscosity 0-1, speed, resolution 32|64|128|256, seed, color_a, color_b, intensity, opacity, tiling [u,v], scroll [u,v], space uv|object|world, fresnel"},"see_through":{"type":"object","description":"enabled, color, intensity, opacity, radius (0 = whole screen), center [u,v]"},"animate_to":{"type":"number","minimum":0,"maximum":1,"description":"run dissolve.progress to this value"},"duration_s":{"type":"number","minimum":0,"default":1},"remove":{"type":"boolean","default":false}}})";
constexpr const char* kScreenSchema =
    R"({"type":"object","additionalProperties":false,"properties":{"preset":{"type":"string","description":"start from a screen preset of fx.presets"},"reveal":{"type":"object","description":"enabled, progress 1 visible .. 0 covered, layer scene|ui, mask noise|fluid|sweep|radial, cover color|snapshot|fluid|scan, cover_color, noise_scale, noise_amount, angle_deg, center, invert, edge_width, edge_color, edge_intensity, seed"},"distortion":{"type":"object","description":"enabled, kind heat|underwater|glass, layer scene|all, strength 0-1, scale, speed, dispersion, rect [x0,y0,x1,y1], softness, tint, tint_amount"},"backdrop":{"type":"object","description":"enabled, source ink|smoke|fire, viscosity, speed, resolution, seed, color_a, color_b, opacity, tiling, rect, softness"},"transition":{"type":"object","description":"enabled, duration_s, mask, refraction, noise_amount, edge_width, edge_color, edge_intensity, center, hold_action"},"animate_to":{"type":"number","minimum":0,"maximum":1,"description":"run reveal.progress to this value"},"duration_s":{"type":"number","minimum":0,"default":1},"snapshot":{"type":"boolean","default":false,"description":"freeze the current image now, for reveal.cover = snapshot"},"remove":{"type":"boolean","default":false}}})";
constexpr const char* kShockwaveSchema =
    R"({"type":"object","additionalProperties":false,"properties":{"uv":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"description":"screen centre, default [0.5,0.5]"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"world centre (m); radius is then in metres"},"entity":{"type":"string","description":"world centre at this entity"},"strength":{"type":"number","minimum":0,"maximum":1,"default":0.6},"radius":{"type":"number","minimum":0.01,"maximum":1000,"default":0.8,"description":"final radius: screen heights, metres in the world"},"width":{"type":"number","minimum":0.01,"maximum":1,"default":0.2,"description":"share of the radius"},"duration_s":{"type":"number","minimum":0.05,"maximum":30,"default":0.8},"dispersion":{"type":"number","minimum":0,"maximum":1,"default":0.3},"glow":{"type":"number","minimum":0,"maximum":1,"default":0.1},"progress":{"type":"number","minimum":0,"maximum":1,"description":"hold the ring at this point (captures) until clear"},"clear":{"type":"boolean","default":false,"description":"remove every ring first"}}})";

} // namespace fx_json

using namespace fx_json;

Result<std::string> EngineRuntime::Impl::surface_fx_json(flecs::entity e, std::string name, std::string note) {
    SurfaceResponse r{.entity = std::move(name), .note = std::move(note)};
    if (const auto* s = e.try_get<ecs::SurfaceFx>()) r.surface_fx = *s;
    const auto& s = r.surface_fx;
    r.active = (s.dissolve.enabled && s.dissolve.progress > 0.0f) || s.fluid.enabled || s.see_through.enabled;
    r.renderer = e.has<ecs::SkinnedCharacter>() ? "character" : e.has<ecs::MeshRenderer>() ? "mesh" : "none";
    r.animating = fx_rt && std::ranges::any_of(fx_rt->tweens, [&](const auto& t) { return t.entity == r.entity; });
    return write(r);
}

Result<std::string> EngineRuntime::Impl::surface_fx_set_json(std::string_view params) {
    auto p = parse<SurfaceParams>(params, "surface_fx.set");
    if (!p) return std::unexpected(p.error());
    const u64 id = detail::find_scene_entity<ecs::Transform>(world, p->entity);
    if (id == 0) return make_error(ErrorCode::NotFound, "surface_fx.set: no entity '" + p->entity + "'.");
    flecs::entity e(world.raw(), id);
    if (fx_rt) std::erase_if(fx_rt->tweens, [&](const auto& t) { return t.entity == p->entity; });
    if (p->remove) {
        e.remove<ecs::SurfaceFx>();
        return surface_fx_json(e, p->entity, "removed");
    }
    ecs::SurfaceFx s = e.has<ecs::SurfaceFx>() ? e.get<ecs::SurfaceFx>() : ecs::SurfaceFx{};
    auto base = preset<PresetSurface>(p->preset, "surface");
    if (!base) return std::unexpected(base.error());
    const auto apply = [&](const auto& from) -> Result<void> {
        if (auto r = merge(s.dissolve, from.dissolve, "dissolve"); !r) return r;
        if (auto r = merge(s.fluid, from.fluid, "fluid"); !r) return r;
        return merge(s.see_through, from.see_through, "see_through");
    };
    if (auto r = apply(*base); !r) return std::unexpected(r.error());
    if (auto r = apply(*p); !r) return std::unexpected(r.error());
    if (auto r = ecs::validate_surface_fx(s); !r) return std::unexpected(r.error());
    if (p->animate_to) {
        if (auto r = check("animate_to", *p->animate_to, 0.0f, 1.0f); !r) return std::unexpected(r.error());
        if (auto r = check("duration_s", p->duration_s, 0.0f, 600.0f); !r) return std::unexpected(r.error());
        s.dissolve.enabled = true;
        ensure_fx().tweens.push_back({.entity = p->entity, .from = s.dissolve.progress, .to = *p->animate_to, .duration_s = p->duration_s});
    }
    std::string note;
    if (!e.has<ecs::MeshRenderer>() && !e.has<ecs::SkinnedCharacter>()) {
        note = "the entity has no MeshRenderer or SkinnedCharacter: nothing is drawn with it";
    } else if (s.dissolve.enabled && s.dissolve.mask == "cutaway" &&
               (s.dissolve.target.empty() || detail::find_scene_entity<ecs::Transform>(world, s.dissolve.target) == 0)) {
        note = "dissolve.target names no entity: the cutaway stays closed";
    }
    e.set<ecs::SurfaceFx>(s);
    return surface_fx_json(e, p->entity, std::move(note));
}

Result<std::string> EngineRuntime::Impl::surface_fx_get_json(std::string_view params) {
    auto p = parse<EntityParams>(params, "surface_fx.get");
    if (!p) return std::unexpected(p.error());
    if (!p->entity.empty()) {
        const u64 id = detail::find_scene_entity<ecs::Transform>(world, p->entity);
        if (id == 0) return make_error(ErrorCode::NotFound, "surface_fx.get: no entity '" + p->entity + "'.");
        return surface_fx_json(flecs::entity(world.raw(), id), p->entity, {});
    }
    SurfaceList list;
    world.raw().each([&](flecs::entity e, const ecs::SurfaceFx& s) {
        const std::string name = e.name().c_str();
        list.entities.push_back({.entity = name,
                                 .surface_fx = s,
                                 .active = (s.dissolve.enabled && s.dissolve.progress > 0.0f) || s.fluid.enabled || s.see_through.enabled,
                                 .animating = fx_rt && std::ranges::any_of(fx_rt->tweens, [&](const auto& t) { return t.entity == name; }),
                                 .renderer = e.has<ecs::SkinnedCharacter>() ? "character" : e.has<ecs::MeshRenderer>() ? "mesh" : "none"});
    });
    if (fx_rt) {
        list.fluid_textures = static_cast<u32>(fx_rt->fluids.size());
        list.fluid_bytes = fx_rt->fluids.gpu_bytes();
    }
    return write(list);
}

Result<std::string> EngineRuntime::Impl::screen_fx_json(std::string note) {
    ScreenResponse r{.screen_fx = screen_fx().value_or(ecs::ScreenFx{}), .note = std::move(note)};
    if (fx_rt) {
        const FxRuntime& fx = *fx_rt;
        r.scene_pass_active = fx.scene_frame.active();
        r.ui_pass_active = fx.ui_frame.active();
        r.has_snapshot = fx.scene_pass.has_snapshot();
        r.animating = std::ranges::any_of(fx.tweens, [](const auto& t) { return t.entity.empty(); });
        r.shockwaves = static_cast<u32>(fx.waves.size());
        r.transition_active = fx.transition.active;
        r.transition_progress = fx.transition.progress;
        r.transition_source = fx.transition.source;
        r.hold = fx.hold;
        r.fluid_textures = static_cast<u32>(fx.fluids.size());
        r.fluid_bytes = fx.fluids.gpu_bytes();
    }
    return write(r);
}

Result<std::string> EngineRuntime::Impl::screen_fx_set_json(std::string_view params) {
    auto p = parse<ScreenParams>(params, "screen_fx.set");
    if (!p) return std::unexpected(p.error());
    flecs::entity target;
    world.raw().each([&](flecs::entity e, const ecs::ScreenFx&) {
        if (!target.is_valid()) target = e;
    });
    if (p->remove) {
        if (target.is_valid()) target.remove<ecs::ScreenFx>();
        if (fx_rt) {
            std::erase_if(fx_rt->tweens, [](const auto& t) { return t.entity.empty(); });
            fx_rt->waves.clear();
            fx_rt->transition = {};
            fx_rt->hold = fx_rt->charge = 0.0f;
            if (device) fx_rt->scene_pass.drop_snapshot(*device);
        }
        return screen_fx_json("removed");
    }
    ecs::ScreenFx s = target.is_valid() ? target.get<ecs::ScreenFx>() : ecs::ScreenFx{};
    auto base = preset<PresetScreen>(p->preset, "screen");
    if (!base) return std::unexpected(base.error());
    const auto apply = [&](const auto& from) -> Result<void> {
        if (auto r = merge(s.reveal, from.reveal, "reveal"); !r) return r;
        if (auto r = merge(s.distortion, from.distortion, "distortion"); !r) return r;
        if (auto r = merge(s.backdrop, from.backdrop, "backdrop"); !r) return r;
        return merge(s.transition, from.transition, "transition");
    };
    if (auto r = apply(*base); !r) return std::unexpected(r.error());
    if (auto r = apply(*p); !r) return std::unexpected(r.error());
    if (auto r = ecs::validate_screen_fx(s); !r) return std::unexpected(r.error());
    if (p->animate_to) {
        if (auto r = check("animate_to", *p->animate_to, 0.0f, 1.0f); !r) return std::unexpected(r.error());
        if (auto r = check("duration_s", p->duration_s, 0.0f, 600.0f); !r) return std::unexpected(r.error());
        s.reveal.enabled = true;
    }
    if (p->snapshot) {
        if (auto r = fx_snapshot(); !r) return std::unexpected(r.error());
    }
    if (p->animate_to || p->reveal) {
        if (fx_rt) std::erase_if(fx_rt->tweens, [](const auto& t) { return t.entity.empty(); });
    }
    if (p->animate_to) {
        ensure_fx().tweens.push_back({.from = s.reveal.progress, .to = *p->animate_to, .duration_s = p->duration_s});
    }
    if (!target.is_valid()) target = world.raw().entity("ScreenFx");
    target.set<ecs::ScreenFx>(s);
    std::string note;
    if (s.reveal.enabled && s.reveal.cover == "snapshot" && s.reveal.layer == "scene" && !(fx_rt && fx_rt->scene_pass.has_snapshot())) {
        note = "no snapshot yet: cover_color is shown. Fix: pass snapshot = true while the image to keep is on screen";
    }
    return screen_fx_json(std::move(note));
}

Result<std::string> EngineRuntime::Impl::screen_fx_shockwave_json(std::string_view params) {
    auto p = parse<ShockwaveParams>(params, "screen_fx.shockwave");
    if (!p) return std::unexpected(p.error());
    struct Limit {
        const char* name;
        f32 v, lo, hi;
    };
    for (const Limit& l : {Limit{"strength", p->strength, 0.0f, 1.0f}, Limit{"radius", p->radius, 0.01f, 1000.0f},
                           Limit{"width", p->width, 0.01f, 1.0f}, Limit{"duration_s", p->duration_s, 0.05f, 30.0f},
                           Limit{"dispersion", p->dispersion, 0.0f, 1.0f}, Limit{"glow", p->glow, 0.0f, 1.0f},
                           Limit{"progress", p->progress.value_or(0.0f), 0.0f, 1.0f}}) {
        if (auto r = check(l.name, l.v, l.lo, l.hi); !r) return std::unexpected(r.error());
    }
    FxShockwave w{.strength = p->strength, .radius = p->radius, .width = p->width, .duration_s = p->duration_s,
                  .dispersion = p->dispersion, .glow = p->glow, .progress = p->progress};
    if (!p->entity.empty()) {
        const u64 id = detail::find_scene_entity<ecs::Transform>(world, p->entity);
        if (id == 0) return make_error(ErrorCode::NotFound, "screen_fx.shockwave: no entity '" + p->entity + "'.");
        const flecs::entity e(world.raw(), id);
        const Mat4 m = ecs::world_matrix(e, e.get<ecs::Transform>());
        w.world = true;
        w.center = {m[3][0], m[3][1], m[3][2]};
    } else if (p->position) {
        w.world = true;
        w.center = *p->position;
    } else if (p->uv) {
        w.center = {(*p->uv)[0], (*p->uv)[1], 0.0f};
    }
    for (const f32 v : w.center) {
        if (!std::isfinite(v)) return make_error(ErrorCode::InvalidArgument, "screen_fx.shockwave: the centre must be finite.");
    }
    if (p->clear && fx_rt) fx_rt->waves.clear();
    // {"clear": true} alone only clears.
    const bool only_clear = p->clear && !p->uv && !p->position && p->entity.empty() && !p->progress;
    if (!only_clear) {
        auto& waves = ensure_fx().waves;
        if (waves.size() >= render::kScreenFxMaxRings) waves.erase(waves.begin()); // the oldest makes room
        waves.push_back(w);
    }
    return screen_fx_json({});
}

Result<std::string> EngineRuntime::Impl::screen_fx_transition_json(std::string_view params) {
    auto p = parse<TransitionParams>(params, "screen_fx.transition");
    if (!p) return std::unexpected(p.error());
    if (p->cancel) {
        if (fx_rt) fx_rt->transition = {};
        return screen_fx_json("cancelled");
    }
    ecs::ScreenFx probe;
    probe.transition = screen_fx().value_or(ecs::ScreenFx{}).transition;
    ecs::FxTransition& look = probe.transition;
    if (p->duration_s) look.duration_s = *p->duration_s;
    if (!p->mask.empty()) look.mask = p->mask;
    if (p->refraction) look.refraction = *p->refraction;
    if (p->center) look.center = *p->center;
    if (auto r = ecs::validate_screen_fx(probe); !r) return std::unexpected(r.error());
    if (p->progress) {
        if (auto r = check("progress", *p->progress, 0.0f, 1.0f); !r) return std::unexpected(r.error());
    }
    // A held transition that is running keeps its picture: only its progress moves.
    const bool keep = p->progress && fx_rt && fx_rt->transition.active && fx_rt->transition.held;
    if (!keep) {
        if (auto r = start_fx_transition(look, "tool"); !r) return std::unexpected(r.error());
    }
    fx_rt->transition.look = look;
    fx_rt->transition.held = p->progress;
    if (p->progress) fx_rt->transition.progress = *p->progress;
    return screen_fx_json("the image shown until now is frozen; change the scene or mode, then keep stepping");
}

void EngineRuntime::Impl::register_fx_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime) {
    registry.register_tool({.name = "fx.presets",
                            .description = "Phase I-4 catalogue of shader effect presets (dissolve, cloak, cutaway, shield, portal, "
                                           "scan reveal, heat, underwater, fluid backdrop, transitions) with what each is for. Pick by "
                                           "the brief, then pass `preset` to surface_fx.set (target surface) or screen_fx.set (screen).",
                            .input_schema_json = R"({"type":"object","additionalProperties":false,"properties":{}})"},
                           [](std::string_view) -> Result<std::string> {
                               PresetList list;
                               for (const auto& p : fx_presets::kPresets) {
                                   list.presets.push_back({.name = std::string(p.name), .target = std::string(p.target),
                                                           .use_for = std::string(p.use_for), .params = {std::string(p.json)}});
                               }
                               return write(list);
                           });
    registry.register_tool({.name = "surface_fx.set",
                            .description = "Phase I-4 effects of one mesh or character, all off by default: dissolve / reveal with a "
                                           "glowing edge (also stealth cloak and wall cutaway), the engine's 2D fluid simulation as a "
                                           "material layer (shield, portal, smoke), see-through silhouette. Only the given keys change; "
                                           "animate_to runs the dissolve over duration_s of game time.",
                            .input_schema_json = kSurfaceSchema},
                           [this](std::string_view p) { return surface_fx_set_json(p); });
    registry.register_tool({.name = "surface_fx.get",
                            .description = "Phase I-4 effect state of one entity, or of every entity with a SurfaceFx (entity omitted), and "
                                           "the GPU memory of the fluid textures.",
                            .input_schema_json = R"({"type":"object","additionalProperties":false,"properties":{"entity":{"type":"string"}}})"},
                           [this](std::string_view p) { return surface_fx_get_json(p); });
    registry.register_tool({.name = "screen_fx.set",
                            .description = "Phase I-4 screen effects, all off by default: reveal of the 3D image or of the frontend UI, "
                                           "heat / underwater / glass refraction, fluid backdrop under the UI (lobby, menu), look of scene "
                                           "transitions and holds. Only the given keys change; animate_to runs the reveal in real time.",
                            .input_schema_json = kScreenSchema},
                           [this](std::string_view p) { return screen_fx_set_json(p); });
    registry.register_tool({.name = "screen_fx.get",
                            .description = "Phase I-4 screen effect settings and state: passes that ran, rings, transition progress, hold.",
                            .input_schema_json = R"({"type":"object","additionalProperties":false,"properties":{}})"},
                           [this](std::string_view) { return screen_fx_json({}); });
    registry.register_tool({.name = "screen_fx.shockwave",
                            .description = "Phase I-4 refraction ring that expands once: explosion, landing, ability, UI confirm. Centre on "
                                           "the screen (uv) or in the world (position / entity). At most 8 at a time.",
                            .input_schema_json = kShockwaveSchema},
                           [this](std::string_view p) { return screen_fx_shockwave_json(p); });
    registry.register_tool({.name = "screen_fx.transition",
                            .description = "Phase I-4 mode or scene change: freezes the image on screen and lets the new one appear through a "
                                           "refracting reveal. Call it, change the scene, keep stepping. progress holds it at a point "
                                           "(captures); omitted keys come from ScreenFx.transition. Engine scene transitions use it by "
                                           "themselves while ScreenFx.transition.enabled (with cover = none).",
                            .input_schema_json =
                                R"({"type":"object","additionalProperties":false,"properties":{"duration_s":{"type":"number","minimum":0.05,"maximum":30},"mask":{"type":"string","enum":["noise","fluid","sweep","radial"]},"refraction":{"type":"number","minimum":0,"maximum":1},"center":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"progress":{"type":"number","minimum":0,"maximum":1},"cancel":{"type":"boolean","default":false}}})"},
                           [this](std::string_view p) { return screen_fx_transition_json(p); });
    registry.register_tool({.name = "screen_fx.hold",
                            .description = "Phase I-4 charge of a held input 0-1: the image is drawn in towards ScreenFx.transition.center and a "
                                           "shockwave fires at 1. The player feeds it from the Hold action named in "
                                           "ScreenFx.transition.hold_action; 0 releases it.",
                            .input_schema_json =
                                R"({"type":"object","required":["progress"],"additionalProperties":false,"properties":{"progress":{"type":"number","minimum":0,"maximum":1}}})"},
                           [this, &runtime](std::string_view params) -> Result<std::string> {
                               auto p = parse<HoldParams>(params, "screen_fx.hold");
                               if (!p) return std::unexpected(p.error());
                               if (auto r = check("progress", p->progress, 0.0f, 1.0f); !r) return std::unexpected(r.error());
                               runtime.set_fx_hold(p->progress);
                               return screen_fx_json({});
                           });
}

} // namespace yr::runtime
