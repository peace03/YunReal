// AI VFX P3: AI authoring layer on top of recipe v0 -- motif presets, semantic knobs, style
// profiles and the static linter. Everything here rewrites VfxRecipe data; the renderer is unchanged
// except for the two layer fields it adds (emission burst, toon bands).
#include "yunreal/render/vfx_recipe.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace yr::render {

namespace {

// Layer JSON fragments; the layer's own keys are deep-merged over them (vfx_recipe.cpp).
// ponytail: presets live in code so parse_vfx_recipe keeps its (json, schema) signature; move them to
// a data file next to the schema when packs (P6) need user-defined motifs.
constexpr std::array<std::pair<std::string_view, std::string_view>, 10> kMotifPresets{{
    {"burst", R"({"renderer":"sprite","count":400,"lifetime_sec":1.2,"lifetime_jitter":0.4,"emission":"burst",
        "emitter":{"shape":"sphere","radius":0.1,"spread":2.0,"speed":[1.5,3.5]},
        "forces":{"drag":1.5,"gravity":[0,-1.5,0]},
        "size":[0.18,0.05],"color_start":[1.0,0.7,0.3,1.0],"color_end":[1.0,0.3,0.1,0.0],
        "intensity":2.0,"blend":"additive"})"},
    {"sustained", R"({"renderer":"sprite","count":600,"lifetime_sec":1.5,"lifetime_jitter":0.3,
        "emitter":{"shape":"disc","radius":0.4,"spread":0.3,"speed":[0.6,1.2]},
        "forces":{"drag":1.5,"vortex":{"lift":1.4},"noise":{"strength":0.4,"frequency":2.0}},
        "size":[0.3,0.08],"color_start":[1.0,0.55,0.2,0.8],"color_end":[0.8,0.2,0.1,0.0],
        "intensity":1.5,"fade_in":0.1,"blend":"additive"})"},
    {"trail", R"({"renderer":"ribbon","count":24,"ribbon_points":24,"lifetime_sec":1.6,"lifetime_jitter":0.2,
        "emitter":{"shape":"ring","radius":0.6,"speed":[0.3,0.5]},
        "forces":{"drag":4.0,"vortex":{"tangential":3.0,"lift":0.8,"core_radius":0.4}},
        "size":[0.08,0.02],"color_start":[0.5,0.85,1.0,0.9],"color_end":[0.6,0.9,1.0,0.0],
        "intensity":2.5,"fade_in":0.1,"blend":"additive"})"},
    {"field", R"({"renderer":"sprite","count":1200,"lifetime_sec":2.5,"lifetime_jitter":0.3,
        "emitter":{"shape":"ring","radius":0.4,"spread":0.2,"speed":[0.2,0.6]},
        "forces":{"drag":4.0,"vortex":{"tangential":4.0,"radial":0.4,"lift":1.4,"core_radius":0.3},
                  "noise":{"strength":0.3,"frequency":2.0}},
        "size":[0.1,0.25],"color_start":[0.45,0.65,1.0,0.4],"color_end":[0.75,0.9,1.0,0.0],
        "intensity":1.0,"fade_in":0.15,"blend":"additive"})"},
    {"ambient", R"({"renderer":"sprite","count":300,"lifetime_sec":4.0,"lifetime_jitter":0.5,
        "emitter":{"shape":"disc","radius":2.5,"spread":1.0,"speed":[0.05,0.2]},
        "forces":{"drag":0.5,"gravity":[0,0.15,0],"noise":{"strength":0.15,"frequency":0.8}},
        "size":[0.07,0.07],"color_start":[1.0,0.9,0.7,0.9],"color_end":[1.0,0.8,0.6,0.0],
        "intensity":1.5,"fade_in":0.3,"blend":"additive"})"},
    {"impact", R"({"renderer":"sprite","count":300,"lifetime_sec":0.9,"lifetime_jitter":0.4,"emission":"burst",
        "emitter":{"shape":"disc","radius":0.15,"direction":[0,1,0],"spread":0.9,"speed":[2.0,5.0]},
        "forces":{"drag":0.8,"gravity":[0,-9.8,0]},
        "size":[0.12,0.04],"color_start":[1.0,0.85,0.5,1.0],"color_end":[1.0,0.4,0.1,0.0],
        "intensity":2.5,"blend":"additive"})"},
    // P4 environment motifs (colours are sRGB hex, resolved by vfx_palette.cpp after the merge).
    {"rain", R"({"renderer":"sprite","count":2400,"lifetime_sec":0.6,
        "emitter":{"shape":"disc","position":[0,7,0],"radius":4.0,"direction":[0.06,-1,0.03],"spread":0.01,"speed":[9,11]},
        "forces":{"gravity":[0,-9.8,0],"ground":{"response":"die"}},
        "size":[0.02,0.02],"orient":"velocity","stretch":0.03,"aspect":3,"mask":"spark",
        "color_start":"#9fb4cf@0.6","color_end":"#9fb4cf@0.6","fade_in":0.05,"soft":0.05})"},
    {"smoke", R"({"renderer":"sprite","count":140,"lifetime_sec":4.0,"lifetime_jitter":0.3,
        "emitter":{"shape":"disc","radius":0.15,"spread":0.25,"speed":[0.3,0.6]},
        "forces":{"drag":0.6,"vortex":{"lift":0.8},"noise":{"strength":0.3,"frequency":1.2}},
        "size":[0.3,1.6],"mask":"puff","color_start":"#5f5a56@0.5","color_end":"#8d8985@0",
        "fade_in":0.15,"lit":0.7,"soft":0.3})"},
    {"embers", R"({"renderer":"sprite","count":90,"lifetime_sec":2.0,"lifetime_jitter":0.5,
        "emitter":{"shape":"disc","radius":0.25,"spread":0.4,"speed":[0.8,1.6]},
        "forces":{"drag":1.0,"vortex":{"tangential":0.4,"lift":1.3,"core_radius":0.5},"noise":{"strength":0.7,"frequency":2.5}},
        "size":[0.035,0.015],"orient":"velocity","stretch":0.04,"aspect":1.5,"mask":"spark",
        "color_start":[4.0,1.4,0.3,1.0],"color_end":[1.6,0.25,0.05,0.0],"blend":"additive"})"},
    {"spray", R"({"renderer":"sprite","count":500,"lifetime_sec":1.6,"lifetime_jitter":0.3,
        "emitter":{"shape":"disc","radius":1.0,"spread":0.45,"speed":[2.5,5.0]},
        "forces":{"gravity":[0,-9.8,0],"drag":0.3,"ground":{"response":"die"}},
        "size":[0.05,0.09],"orient":"velocity","stretch":0.02,
        "color_start":"#f2f7fa@0.8","color_end":"#d8e6ee@0","lit":0.6,"soft":0.1})"},
}};

[[nodiscard]] bool in_far_lod(const VfxLayerDesc& l) { return vfx_layer_in_lod(l, 2); }

[[nodiscard]] VfxKnobs combine(const VfxKnobs& a, const VfxKnobs& b) {
    return {.intensity = a.intensity * b.intensity, .scale = a.scale * b.scale, .speed = a.speed * b.speed,
            .density = a.density * b.density, .lifetime = a.lifetime * b.lifetime,
            .readability = (std::min)(a.readability + b.readability, 1.0f),
            .color = {.hue = a.color.hue + b.color.hue, .saturation = a.color.saturation * b.color.saturation}};
}

void scale3(std::array<f32, 3>& v, f32 k) {
    for (f32& x : v) x *= k;
}

[[nodiscard]] u32 scaled_count(u32 count, f32 k) {
    return static_cast<u32>(std::clamp(std::lround(static_cast<f64>(count) * k), 1L, 262144L));
}

/// Hue rotation around the grey axis, then chroma around Rec.709 luma; rgb stays >= 0.
void recolor(std::array<f32, 4>& c, const VfxColorKnob& k) {
    if (k.hue != 0.0f) {
        const f32 a = k.hue * std::numbers::pi_v<f32> / 180.0f;
        const f32 cs = std::cos(a);
        const f32 t = (1.0f - cs) / 3.0f;
        const f32 sn = std::sin(a) * std::sqrt(1.0f / 3.0f);
        const std::array<f32, 3> in{c[0], c[1], c[2]};
        c[0] = (cs + t) * in[0] + (t - sn) * in[1] + (t + sn) * in[2];
        c[1] = (t + sn) * in[0] + (cs + t) * in[1] + (t - sn) * in[2];
        c[2] = (t - sn) * in[0] + (t + sn) * in[1] + (cs + t) * in[2];
    }
    if (k.saturation != 1.0f) {
        const f32 luma = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
        for (usize i = 0; i < 3; ++i) c[i] = luma + (c[i] - luma) * k.saturation;
    }
    for (usize i = 0; i < 3; ++i) c[i] = std::clamp(c[i], 0.0f, 64.0f);
}

void bake_layer(VfxLayerDesc& l, const VfxKnobs& k) {
    auto& e = l.emitter;
    auto& f = l.forces;
    if (k.scale != 1.0f) { // lengths and velocities together: same shape in the same time, k times larger
        const f32 s = k.scale;
        scale3(e.position, s);
        e.radius *= s;
        e.speed[0] *= s, e.speed[1] *= s;
        scale3(f.gravity, s);
        scale3(f.vortex.origin, s);
        f.vortex.tangential *= s, f.vortex.radial *= s, f.vortex.lift *= s, f.vortex.core_radius *= s;
        f.noise.strength *= s, f.noise.frequency /= s;
        l.size[0] *= s, l.size[1] *= s;
        l.soft *= s;
        f.ground.height *= s; // P4: the ground moves with the emitters it catches
    }
    if (k.speed != 1.0f) { // time runs k times faster: same paths, shorter lives
        const f32 v = k.speed;
        e.speed[0] *= v, e.speed[1] *= v;
        scale3(f.gravity, v * v);
        f.vortex.tangential *= v, f.vortex.radial *= v, f.vortex.lift *= v;
        f.noise.strength *= v;
        f.drag *= v;
        l.lifetime_sec /= v;
        l.stretch /= v; // P4: same streak length at the faster speed
    }
    if (k.lifetime != 1.0f) { // emission rate count / lifetime is kept
        l.lifetime_sec *= k.lifetime;
        l.count = scaled_count(l.count, k.lifetime);
    }
    l.lifetime_sec = std::clamp(l.lifetime_sec, 0.01f, 60.0f);
    if (k.density != 1.0f) l.count = scaled_count(l.count, k.density);
    if (k.intensity != 1.0f) {
        l.intensity = (std::min)(l.intensity * k.intensity, 64.0f);
        l.emissive = (std::min)(l.emissive * k.intensity, 64.0f);
    }
    if (k.color.hue != 0.0f || k.color.saturation != 1.0f) {
        recolor(l.color_start, k.color);
        recolor(l.color_end, k.color);
    }
    if (k.readability > 0.0f && in_far_lod(l)) { // only what the minimum zoom shows
        const f32 r = k.readability;
        l.size[0] *= 1.0f + r, l.size[1] *= 1.0f + r;
        l.count = scaled_count(l.count, 1.0f + r);
        l.color_start[3] += (1.0f - l.color_start[3]) * 0.5f * r;
        l.color_end[3] += (1.0f - l.color_end[3]) * 0.5f * r;
    }
    l.knobs = {};
}

[[nodiscard]] f32 length_sq(const std::array<f32, 3>& v) { return v[0] * v[0] + v[1] * v[1] + v[2] * v[2]; }

[[nodiscard]] f32 max_alpha(const VfxLayerDesc& l) { return (std::max)(l.color_start[3], l.color_end[3]); }

} // namespace

std::string_view vfx_motif_preset(std::string_view motif) noexcept {
    for (const auto& [name, json] : kMotifPresets) {
        if (name == motif) return json;
    }
    return {};
}

void bake_vfx_knobs(VfxRecipe& recipe) {
    const VfxKnobs rk = recipe.knobs;
    if (rk.scale != 1.0f) {
        scale3(recipe.bounds.min, rk.scale);
        scale3(recipe.bounds.max, rk.scale);
    }
    for (auto& l : recipe.layers) bake_layer(l, combine(rk, l.knobs));
    recipe.knobs = {};
}

Result<void> apply_vfx_style(VfxRecipe& recipe, std::string_view style) {
    if (std::ranges::find(kVfxStyleNames, style) == kVfxStyleNames.end()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Unknown VFX style \"" + std::string(style) + "\". Fix: use realistic | toon.");
    }
    recipe.style = std::string(style);
    if (style == "realistic") return {};
    // Toon / cel: 2-step hard sprite edges and light, strong flat colour. Additive glow is halved so
    // it stops blowing out to white (the hue stays visible), alpha fills become denser.
    for (auto& l : recipe.layers) {
        if (l.bands == 0) l.bands = 2;
        recolor(l.color_start, {.saturation = 1.8f});
        recolor(l.color_end, {.saturation = 1.8f});
        if (l.blend == "additive") {
            l.intensity *= 0.5f;
        } else {
            l.color_start[3] = (std::min)(l.color_start[3] * 1.5f, 1.0f);
            l.color_end[3] = (std::min)(l.color_end[3] * 1.5f, 1.0f);
        }
        l.emissive *= 0.5f;
    }
    return {};
}

std::vector<VfxLintIssue> lint_vfx_recipe(const VfxRecipe& r) {
    std::vector<VfxLintIssue> out;
    const auto warn = [&](std::string path, std::string message, std::string fix) {
        out.push_back({.severity = "warning", .path = std::move(path), .message = std::move(message), .fix = std::move(fix)});
    };
    bool any_far = false;
    u64 total = 0;
    for (usize i = 0; i < r.layers.size(); ++i) {
        const auto& l = r.layers[i];
        const std::string path = "$.layers[" + std::to_string(i) + "]";
        any_far = any_far || in_far_lod(l);
        total += l.count;
        if (max_alpha(l) <= 0.0f || l.intensity <= 0.0f || (l.size[0] <= 0.0f && l.size[1] <= 0.0f)) {
            warn(path, "layer \"" + l.name + "\" is never visible (alpha, intensity or size is 0 at both ends)",
                 "raise color_start alpha, intensity or size, or delete the layer");
        }
        const auto& p = l.emitter.position;
        for (usize a = 0; a < 3; ++a) {
            if (p[a] + l.emitter.radius < r.bounds.min[a] || p[a] - l.emitter.radius > r.bounds.max[a]) {
                warn(path + ".emitter.position", "emitter of \"" + l.name + "\" lies outside bounds, the review cameras frame the bounds",
                     "grow bounds.min/max to contain the emitter, or move emitter.position inside");
                break;
            }
        }
        if (l.emission == "burst") {
            const f32 phase = std::fmod(r.prewarm_sec, l.lifetime_sec) / l.lifetime_sec;
            if (phase > 0.7f * (1.0f - l.lifetime_jitter)) {
                warn("$.prewarm_sec", "the stills catch burst \"" + l.name + "\" at " + std::to_string(static_cast<int>(phase * 100.0f)) +
                                          "% of its lifetime, when most of it has faded",
                     std::format("set prewarm_sec to about {:.2f} (a quarter of lifetime_sec)", 0.25f * l.lifetime_sec));
            }
        }
        if (l.renderer == "ribbon" && (l.orient != "camera" || l.mask != "soft" || l.stretch > 0.0f || l.aspect != 1.0f)) {
            warn(path, "ribbon \"" + l.name + "\" ignores orient, stretch, aspect and mask (sprite-only fields)",
                 "remove them, or set renderer to \"sprite\"");
        }
        if (l.orient == "velocity" && l.emitter.speed[1] <= 0.0f && length_sq(l.forces.gravity) == 0.0f &&
            l.forces.vortex.lift == 0.0f && l.forces.vortex.tangential == 0.0f && l.forces.vortex.radial == 0.0f) {
            warn(path + ".orient", "\"" + l.name + "\" never moves, a velocity sprite has no direction to stretch along",
                 "give it emitter.speed or forces, or use orient \"camera\"");
        }
        if (l.forces.ground.response != "none" && p[1] - l.emitter.radius < l.forces.ground.height &&
            l.emitter.direction[1] <= 0.0f) {
            warn(path + ".forces.ground", "emitter of \"" + l.name + "\" starts at or below the ground and aims down, its particles hit the ground at once",
                 "raise emitter.position[1] above forces.ground.height, or aim emitter.direction up");
        }
        if (!l.flipbook.source.empty()) {
            if (l.renderer == "ribbon") {
                warn(path + ".flipbook", "ribbon \"" + l.name + "\" ignores flipbook (sprite-only field)",
                     "remove flipbook, or set renderer to \"sprite\"");
            } else {
                warn(path + ".flipbook", "flipbook of \"" + l.name + "\" plays in the main renderer only; vfx-review stills draw its mask",
                     "judge the flipbook in a scene capture (render.capture_aov), or ignore this for review-only recipes");
            }
        }
        if (l.renderer == "ribbon" && l.lifetime_sec * 25.0f < static_cast<f32>(l.ribbon_points)) {
            warn(path + ".ribbon_points", "ribbon \"" + l.name + "\" dies before it records ribbon_points samples (one per 1/25 s step)",
                 "lower ribbon_points to " + std::to_string(static_cast<int>(l.lifetime_sec * 25.0f)) + " or raise lifetime_sec");
        }
    }
    if (!any_far) {
        warn("$.layers", "no layer draws at the far LOD, the minimum-zoom readability gate will fail",
             "add \"far\" to a layer's lods, or add a silhouette layer with lods: [\"far\"]");
    }
    if (total > r.budget.high) {
        warn("$.budget.high", "layers hold " + std::to_string(total) + " particles, above budget.high " + std::to_string(r.budget.high) +
                                  "; every tier will be attenuated",
             "lower counts (or knobs.density), or raise budget.high");
    }
    return out;
}

} // namespace yr::render
