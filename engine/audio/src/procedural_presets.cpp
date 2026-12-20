// Item 175: procedural presets. Each is a small DSP graph whose drive slots map to engine
// parameters (see ProceduralParamInfo::binding); constants are tuned by ear and by the spectral
// checks in test_audio_2026.cpp.
#include "procedural_internal.hpp"

#include <numbers>

namespace yr::audio {

const std::vector<ProceduralPresetInfo>& procedural_presets() {
    static const std::vector<ProceduralPresetInfo> presets = {
        {"wind", "Gusty wind bed: brown/pink noise, gust-modulated band-pass and a resonant whistle at high strength.",
         true,
         {{"strength", 1.0f, 0.0f, 3.0f, "WindSettings.strength"},
          {"gust", 0.5f, 0.0f, 1.0f, "WindSettings.gust_strength"}}},
        {"leaves", "Leaf rustle of a tree or bush: gust-paced broadband leaf-contact grains over a faint airy bed, "
                   "scaled by wind.", false,
         {{"strength", 1.0f, 0.0f, 3.0f, "WindSettings.strength"}, {"density", 0.6f, 0.0f, 1.0f, ""}}},
        {"waves", "Sea surf: swell-period wash (deep water T = sqrt(2 pi L / g)), low rumble and whitecap hiss "
                  "growing as U^3.41 (Monahan).",
         true,
         {{"wind_speed", 8.0f, 0.0f, 30.0f, "WaterSurface.wind_speed_mps"},
          {"wave_height", 0.6f, 0.0f, 10.0f, "WaterSurface.wave_height_m"},
          {"wave_length", 40.0f, 1.0f, 400.0f, "WaterSurface.wave_length_m"},
          {"whitecaps", 0.0f, 0.0f, 1.0f, "WaterSurface.whitecaps_from_wind"}}},
        {"rain", "Rain: hiss, Poisson drop pings and puddle plinks.", true,
         {{"intensity", 0.5f, 0.0f, 1.0f, "SurfaceWetness.rain_intensity"},
          {"wetness", 0.5f, 0.0f, 1.0f, "SurfaceWetness.wetness"},
          {"puddles", 0.3f, 0.0f, 1.0f, "SurfaceWetness.puddle_coverage"}}},
        {"waterfall", "Waterfall roar: impact speed sqrt(lip^2 + 2 g drop) sets brightness and level, width the size.",
         false,
         {{"lip_speed", 1.5f, 0.0f, 20.0f, "Waterfall.lip_speed_mps"},
          {"drop", 10.0f, 0.0f, 200.0f, "Waterfall.path (top y - foot y)"},
          {"width", 3.0f, 0.0f, 50.0f, "Waterfall.width_m"}}},
        {"footsteps", "Footsteps triggered by movement (one step per stride): crunch, thud and wet splash by surface.",
         false,
         {{"hardness", 0.45f, 0.0f, 1.0f, "surface: grass 0.2, dirt 0.45, gravel 0.6, wood 0.7, stone 0.9"},
          {"wetness", 0.0f, 0.0f, 1.0f, "SurfaceWetness.wetness"},
          {"speed", 1.4f, 0.0f, 10.0f, "CharacterState.velocity / Transform motion"},
          {"stride", 0.75f, 0.3f, 2.0f, ""}}},
        {"impact", "Item 194 collision one-shot: noise click, struck resonant modes and a body thud; strength "
                   "(impulse) sets level and brightness, size (mass) lowers the modes, hardness (metal 1, wood 0.5) "
                   "the ring. Fires once and ends after len (0.9 s).",
         false,
         {{"strength", 0.5f, 0.0f, 1.0f, "contact impulse"},
          {"size", 0.5f, 0.0f, 1.0f, "effective mass"},
          {"hardness", 0.8f, 0.0f, 1.0f, ""}},
         0.9f},
        {"steam", "Item 195 pressure release one-shot: a sharp valve crack, then a high-passed hiss with a low "
                  "rush that bleeds off over len (2.5 s); pressure sets level and brightness.",
         false,
         {{"pressure", 0.7f, 0.0f, 1.0f, "PressureDoor equalizing"}},
         2.5f},
    };
    return presets;
}

const ProceduralPresetInfo* find_procedural_preset(std::string_view name) {
    for (const auto& p : procedural_presets()) {
        if (p.name == name) return &p;
    }
    return nullptr;
}

namespace dsp {

namespace {

i16 wind_chain(Builder& b, i16 strength, i16 gust) {
    const i16 g1 = b.add(Op::SmoothNoise, {}, {0.35f});
    const i16 g2 = b.add(Op::SmoothNoise, {}, {1.3f});
    const i16 gm = b.add(Op::Clamp, {b.map(b.mul(b.sum(g1, b.mulk(g2, 0.4f)), gust), 0.6f, 1.0f)}, {0.1f, 3.0f});
    const i16 level = b.mul(b.pow(b.mulk(strength, 0.7f), 1.5f), gm);
    const i16 base = b.filter(Op::Lp, b.add(Op::Brown), b.map(level, 500.0f, 120.0f), 0.7f);
    const i16 rush = b.filter(Op::Bp, b.add(Op::Pink), b.map(level, 900.0f, 300.0f), 0.7f);
    const i16 wob = b.map(b.add(Op::SmoothNoise, {}, {0.2f}), 0.35f, 1.0f);
    const i16 whistle = b.filter(Op::Bp, b.add(Op::Pink), b.map(b.mul(level, wob), 700.0f, 500.0f), 9.0f);
    const i16 whistle_lv = b.mulk(b.pow(level, 2.0f), 0.25f);
    return b.mulk(b.mul(b.sum(base, b.mulk(rush, 0.6f), b.mul(whistle, whistle_lv)), level), 0.8f);
}

i16 leaves_chain(Builder& b, i16 strength, i16 density) {
    // Phase B1 owner feedback ("bubbling, like a broom"): the old chain was a steady 4.5 kHz band
    // of white noise under a pow3 flutter (a broom swish, centroid ~8 kHz) plus resonant pings
    // (water drops). A rustle is many short broadband leaf-on-leaf contacts whose density follows
    // the gusts: two grain layers (soft 1.5/22 ms and crisp 0.5/7 ms noise bursts, random level,
    // Poisson-timed, no resonance) over a faint airy bed, all band-limited to 0.6-6 kHz.
    const i16 g_slow = b.add(Op::SmoothNoise, {}, {0.22f});
    const i16 g_fast = b.add(Op::SmoothNoise, {}, {0.75f});
    const i16 gust = b.add(Op::Clamp, {b.map(b.sum(g_slow, b.mulk(g_fast, 0.45f)), 0.42f, 0.55f)}, {0.08f, 1.0f});
    const i16 drive = b.add(Op::Tanh, {strength, -1, -1}, {0.75f});
    const i16 act = b.mul(drive, gust);
    const i16 dens = b.map(density, 0.8f, 0.4f);
    const i16 rate_soft = b.map(b.mul(act, dens), 360.0f, 6.0f);
    const i16 rate_fine = b.map(b.mul(act, dens), 220.0f, 2.0f);
    const i16 env_soft = b.add(Op::Env, {b.add(Op::Dust, {rate_soft, -1, -1}), -1, -1}, {0.0015f, 0.022f, 0.75f});
    const i16 env_fine = b.add(Op::Env, {b.add(Op::Dust, {rate_fine, -1, -1}), -1, -1}, {0.0005f, 0.007f, 0.85f});
    const i16 body = b.filterk(Op::Lp, b.filterk(Op::Hp, b.add(Op::Pink), 650.0f, 0.6f), 4800.0f, 0.6f);
    const i16 tick = b.filterk(Op::Lp, b.filterk(Op::Hp, b.add(Op::White), 1900.0f, 0.6f), 6500.0f, 0.6f);
    const i16 bed = b.mul(b.filterk(Op::Lp, b.filterk(Op::Hp, b.add(Op::Pink), 450.0f, 0.6f), 3200.0f, 0.6f),
                          b.mulk(b.pow(act, 1.5f), 0.22f));
    const i16 grains = b.sum(b.mulk(b.mul(body, env_soft), 1.1f), b.mulk(b.mul(tick, env_fine), 0.32f), bed);
    // Level follows the wind like the old chain (tanh drive): calm air barely whispers; gusts swell
    // the whole canopy (grain density alone averages out into a steady hiss).
    return b.mul(grains, b.mul(b.map(drive, 0.95f, 0.08f), b.map(gust, 0.8f, 0.2f)));
}

i16 waves_chain(Builder& b, i16 wind, i16 hs, i16 length, i16 caps) {
    const i16 swell_hz = b.pow(b.map(length, 2.0f * std::numbers::pi_v<f32> / 9.81f, 0.01f), -0.5f);
    const i16 swell = b.pow(b.map(b.add(Op::Sine, {swell_hz, -1, -1}), 0.5f, 0.5f), 2.0f);
    const i16 hs_level = b.add(Op::Tanh, {hs, -1, -1}, {1.2f});
    const i16 wash = b.mul(b.filter(Op::Lp, b.add(Op::Pink), b.map(swell, 2500.0f, 350.0f), 0.7f),
                           b.mul(b.map(swell, 0.8f, 0.2f), hs_level));
    const i16 rumble = b.mul(b.filterk(Op::Lp, b.add(Op::Brown), 200.0f, 0.7f), b.mulk(hs_level, 0.5f));
    const i16 caps_level = b.add(Op::Clamp, {b.mul(b.pow(b.map(wind, 1.0f / 12.0f, 0.0f), 3.41f), b.map(caps, 0.7f, 0.3f))},
                                 {0.0f, 2.0f});
    const i16 chop = b.pow(b.map(b.add(Op::SmoothNoise, {}, {3.0f}), 0.5f, 0.5f), 2.0f);
    const i16 hiss = b.mul(b.mul(b.filterk(Op::Bp, b.add(Op::White), 2800.0f, 0.6f), chop), b.mulk(caps_level, 0.25f));
    return b.sum(wash, rumble, hiss);
}

i16 rain_chain(Builder& b, i16 intensity, i16 wet, i16 puddles) {
    const i16 hiss = b.mul(b.filterk(Op::Lp, b.filterk(Op::Hp, b.add(Op::Pink), 1200.0f, 0.7f), 9000.0f, 0.7f),
                           b.mulk(b.pow(intensity, 0.8f), 0.5f));
    const i16 drops = b.mulk(b.add(Op::Ping, {b.add(Op::Dust, {b.map(intensity, 900.0f, 0.0f), -1, -1})}, {1800.0f, 5500.0f, 0.006f}),
                             0.35f);
    const i16 plink_rate = b.mul(b.map(intensity, 80.0f, 0.0f), b.map(puddles, 1.0f, 0.1f));
    const i16 plinks = b.mul(b.add(Op::Ping, {b.add(Op::Dust, {plink_rate, -1, -1})}, {500.0f, 1500.0f, 0.03f}),
                             b.map(wet, 0.18f, 0.06f));
    return b.sum(hiss, drops, plinks);
}

i16 waterfall_chain(Builder& b, i16 lip, i16 drop, i16 width) {
    const i16 v = b.pow(b.sum(b.mul(lip, lip), b.map(drop, 2.0f * 9.81f, 0.0f)), 0.5f);
    const i16 w = b.pow(b.map(width, 1.0f / 3.0f, 0.0f), 0.5f);
    const i16 loud = b.add(Op::Tanh, {b.mul(b.map(v, 1.0f / 15.0f, 0.0f), w)}, {1.0f});
    const i16 roar = b.filter(Op::Lp, b.add(Op::Pink), b.map(v, 120.0f, 500.0f), 0.7f);
    const i16 spray = b.mul(b.filter(Op::Bp, b.add(Op::White), b.map(v, 80.0f, 2500.0f), 0.7f),
                            b.map(b.add(Op::SmoothNoise, {}, {6.0f}), 0.25f, 0.5f));
    const i16 rumble = b.mulk(b.filterk(Op::Lp, b.add(Op::Brown), 110.0f, 0.7f), 1.2f);
    return b.mul(b.sum(roar, spray, rumble), loud);
}

i16 impact_chain(Builder& b, i16 strength, i16 size, i16 hard) {
    const i16 trig = b.add(Op::Trig);
    const i16 level = b.map(b.pow(strength, 0.7f), 0.85f, 0.15f);
    const i16 click = b.mul(b.filter(Op::Bp, b.add(Op::White), b.map(b.mul(hard, strength), 5000.0f, 900.0f), 0.9f),
                            b.add(Op::Env, {trig, -1, -1}, {0.0004f, 0.035f, 0.1f}));
    const i16 ring_hi = b.mul(b.add(Op::Ping, {trig, -1, -1}, {1400.0f, 2900.0f, 0.35f}), b.mul(hard, b.map(size, -0.8f, 1.0f)));
    const i16 ring_mid = b.mul(b.add(Op::Ping, {trig, -1, -1}, {380.0f, 720.0f, 0.45f}), b.map(hard, 0.8f, 0.4f));
    const i16 ring_lo = b.mul(b.add(Op::Ping, {trig, -1, -1}, {95.0f, 170.0f, 0.5f}), size);
    const i16 thud = b.mul(b.mul(b.add(Op::Sine, {b.map(size, -30.0f, 85.0f), -1, -1}),
                                 b.add(Op::Env, {trig, -1, -1}, {0.002f, 0.14f, 0.15f})),
                           b.map(size, 0.6f, 0.15f));
    // Each struck mode peaks near 1: keep the sum under full scale at strength 1.
    return b.mul(b.sum(b.mulk(click, 0.5f), b.mulk(b.sum(ring_hi, ring_mid, ring_lo), 0.22f), b.mulk(thud, 0.5f)), level);
}

i16 steam_chain(Builder& b, i16 pressure) {
    const i16 trig = b.add(Op::Trig);
    const i16 level = b.map(b.pow(pressure, 0.8f), 0.8f, 0.2f);
    const i16 crack = b.mul(b.filterk(Op::Bp, b.add(Op::White), 2600.0f, 1.2f), b.add(Op::Env, {trig, -1, -1}, {0.001f, 0.05f, 0.0f}));
    const i16 bleed = b.add(Op::Env, {trig, -1, -1}, {0.04f, 1.6f, 0.0f});
    const i16 flutter = b.map(b.add(Op::SmoothNoise, {}, {9.0f}), 0.15f, 0.85f);
    const i16 hiss = b.mul(b.filter(Op::Hp, b.add(Op::White), b.map(pressure, 2500.0f, 2000.0f), 0.7f), b.mul(bleed, flutter));
    const i16 rush = b.mul(b.filterk(Op::Lp, b.add(Op::Pink), 450.0f, 0.7f), bleed);
    return b.mul(b.sum(b.mulk(crack, 0.6f), b.mulk(hiss, 0.45f), b.mulk(rush, 0.35f)), level);
}

i16 footsteps_chain(Builder& b, i16 hard, i16 wet, i16 speed) {
    const i16 trig = b.add(Op::Trig);
    const i16 level = b.add(Op::Tanh, {b.map(speed, 0.6f, 0.1f)}, {1.0f});
    const i16 e_fast = b.add(Op::Env, {trig, -1, -1}, {0.001f, 0.06f, 0.25f});
    const i16 crunch = b.mul(b.filter(Op::Bp, b.add(Op::White), b.map(hard, 3500.0f, 600.0f), 1.0f), e_fast);
    const i16 thud = b.mul(b.mul(b.add(Op::Sine, {b.map(hard, 40.0f, 60.0f), -1, -1}),
                                 b.add(Op::Env, {trig, -1, -1}, {0.002f, 0.09f, 0.2f})),
                           b.map(hard, -0.5f, 0.8f));
    const i16 splash = b.mul(b.mul(b.filterk(Op::Bp, b.add(Op::White), 1400.0f, 0.8f),
                                   b.add(Op::Env, {trig, -1, -1}, {0.004f, 0.16f, 0.3f})),
                             b.mulk(b.pow(wet, 1.5f), 0.9f));
    return b.mul(b.sum(crunch, thud, splash), level);
}

} // namespace

GraphDesc build_preset(const ProceduralSpec& spec, bool stereo) {
    Builder b;
    const i16 p0 = b.param(0), p1 = b.param(1), p2 = b.param(2), p3 = b.param(3);
    const auto chain = [&]() -> i16 {
        const std::string& n = spec.preset;
        if (n == "wind") return wind_chain(b, p0, p1);
        if (n == "leaves") return leaves_chain(b, p0, p1);
        if (n == "waves") return waves_chain(b, p0, p1, p2, p3);
        if (n == "rain") return rain_chain(b, p0, p1, p2);
        if (n == "waterfall") return waterfall_chain(b, p0, p1, p2);
        if (n == "impact") return impact_chain(b, p0, p1, p2);
        if (n == "steam") return steam_chain(b, p0);
        return footsteps_chain(b, p0, p1, p2);
    };
    b.g.out_l = chain();
    // Stereo: a second chain with its own noise states (decorrelated); shared parameters/trigger.
    if (stereo && spec.preset != "footsteps" && spec.preset != "impact" &&
        spec.preset != "steam") b.g.out_r = chain();
    return std::move(b.g);
}

} // namespace dsp

} // namespace yr::audio
