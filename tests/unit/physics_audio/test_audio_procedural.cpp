// Item 175: procedural DSP presets (format independence, parameter response, engine drive) and
// the acoustic geometry primitives (BVH ray hits, Eyring room estimate, edge diffraction paths).
#include "yunreal/audio/acoustics.hpp"
#include "yunreal/audio/procedural.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace yr;
using namespace yr::audio;

namespace {

PcmAnalysis analyze(const std::string& clip, std::vector<f32> drive = {}, f32 trigger_hz = 0.0f, u32 channels = 1) {
    auto pcm = render_procedural(clip, 2.0f, 48000, channels, drive, trigger_hz);
    REQUIRE(pcm.has_value());
    for (const f32 s : pcm->samples) REQUIRE(std::isfinite(s));
    return analyze_pcm(*pcm);
}

} // namespace

TEST_CASE("175 procedural clip ids parse presets, fixed parameters and reject junk", "[audio][175][procedural]") {
    auto spec = parse_procedural_clip("proc:wind?strength=2.5&gain=0.5&seed=7");
    REQUIRE(spec.has_value());
    CHECK(spec->preset == "wind");
    CHECK(spec->values[0] == 2.5f);
    CHECK(spec->fixed[0]);
    CHECK_FALSE(spec->fixed[1]);
    CHECK(spec->gain == 0.5f);
    CHECK(spec->seed == 7);
    CHECK(parse_procedural_clip("proc:wind?strength=99")->values[0] == 3.0f); // clamped
    CHECK_FALSE(parse_procedural_clip("proc:thunder").has_value());
    CHECK_FALSE(parse_procedural_clip("proc:wind?bogus=1").has_value());
    CHECK_FALSE(parse_procedural_clip("proc:wind?strength=nan").has_value());
    CHECK_FALSE(parse_procedural_clip("proc:wind?strength").has_value());
    REQUIRE(procedural_presets().size() == 6);
    // Engine drive binding (audio_gather.cpp) relies on this order.
    const char* order[] = {"wind", "leaves", "waves", "rain", "waterfall", "footsteps"};
    for (usize i = 0; i < 6; ++i) CHECK(procedural_presets()[i].name == order[i]);
    for (const auto& p : procedural_presets()) {
        CHECK(p.params.size() <= kProceduralSlots);
        CHECK(analyze("proc:" + p.name, {}, p.name == "footsteps" ? 2.0f : 0.0f).rms > 1e-3f);
    }
}

TEST_CASE("175 procedural presets follow their physical drive parameters", "[audio][175][procedural]") {
    // Wind: louder and brighter with strength.
    const PcmAnalysis calm = analyze("proc:wind?strength=0.4");
    const PcmAnalysis gale = analyze("proc:wind?strength=2.5");
    CHECK(gale.rms > 3.0f * calm.rms);
    CHECK(gale.spectral_centroid_hz > calm.spectral_centroid_hz);
    // Waterfall: impact speed sqrt(lip^2 + 2 g h) -> taller drop is louder and brighter.
    const PcmAnalysis low = analyze("proc:waterfall?drop=1");
    const PcmAnalysis high = analyze("proc:waterfall?drop=40");
    CHECK(high.rms > 1.5f * low.rms);
    CHECK(high.spectral_centroid_hz > low.spectral_centroid_hz);
    // Rain: intensity adds energy.
    CHECK(analyze("proc:rain?intensity=0.9").rms > 2.0f * analyze("proc:rain?intensity=0.1").rms);
    // Waves: whitecaps grow as U^3.41 -> a stormy sea is brighter.
    CHECK(analyze("proc:waves?wind_speed=20&whitecaps=1").spectral_centroid_hz >
          analyze("proc:waves?wind_speed=3&whitecaps=1").spectral_centroid_hz);
    // Footsteps: stone clicks are brighter than grass; no trigger = silence.
    CHECK(analyze("proc:footsteps?hardness=0.9", {}, 2.0f).spectral_centroid_hz >
          analyze("proc:footsteps?hardness=0.2", {}, 2.0f).spectral_centroid_hz);
    CHECK(analyze("proc:footsteps").rms < 1e-4f);
    // Unfixed slots follow the engine drive.
    CHECK(analyze("proc:wind", {2.5f}).rms > 3.0f * analyze("proc:wind", {0.4f}).rms);
}

TEST_CASE("175 procedural graphs are format independent: mono voice or decorrelated stereo bed",
          "[audio][175][procedural]") {
    auto stereo = render_procedural("proc:rain?intensity=0.7", 1.0f, 48000, 2);
    auto mono = render_procedural("proc:rain?intensity=0.7", 1.0f, 44100, 1);
    auto quad = render_procedural("proc:rain?intensity=0.7", 1.0f, 48000, 4);
    REQUIRE(stereo.has_value());
    REQUIRE(mono.has_value());
    REQUIRE(quad.has_value());
    CHECK(mono->samples.size() == 44100);
    CHECK(quad->samples.size() == 4 * 48000);
    double lr = 0.0, ll = 0.0, rr = 0.0;
    for (usize i = 0; i < stereo->samples.size(); i += 2) {
        lr += static_cast<double>(stereo->samples[i]) * stereo->samples[i + 1];
        ll += static_cast<double>(stereo->samples[i]) * stereo->samples[i];
        rr += static_cast<double>(stereo->samples[i + 1]) * stereo->samples[i + 1];
    }
    CHECK(std::abs(lr / std::sqrt(ll * rr)) < 0.3); // L/R decorrelated (wide bed)
}

TEST_CASE("175 engine drive: WindSettings and movement feed procedural voices", "[audio][175][procedural]") {
    const auto wind_rms = [](f32 strength) {
        AudioEngine e;
        REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
        ecs::World w;
        auto l = w.create_entity("listener");
        l.set<ecs::Transform>({});
        l.set<ecs::AudioListener>({});
        auto wind = w.create_entity("wind");
        wind.set<ecs::WindSettings>({.strength = strength});
        auto bed = w.create_entity("bed");
        bed.set<ecs::AmbientLayer>({.clip = "proc:wind"});
        for (int i = 0; i < 10; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)e.render_pcm(9600);
        auto pcm = e.render_pcm(48000);
        REQUIRE(pcm.has_value());
        CHECK(e.stats().procedural_voices == 1);
        return analyze_pcm(*pcm).rms;
    };
    CHECK(wind_rms(2.5f) > 3.0f * wind_rms(0.4f));

    const auto steps_rms = [](f32 speed) {
        AudioEngine e;
        REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
        ecs::World w;
        auto l = w.create_entity("listener");
        l.set<ecs::Transform>({});
        l.set<ecs::AudioListener>({});
        auto walker = w.create_entity("walker");
        walker.set<ecs::AudioSource>({.clip = "proc:footsteps?hardness=0.9", .looping = true});
        f64 acc = 0.0;
        for (int i = 0; i < 60; ++i) {
            const f32 x = speed * static_cast<f32>(i) / 60.0f;
            walker.set<ecs::Transform>({.position = {x, 0.0f, -2.0f}});
            REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
            auto pcm = e.render_pcm(800);
            REQUIRE(pcm.has_value());
            acc += analyze_pcm(*pcm).rms;
        }
        return acc;
    };
    CHECK(steps_rms(1.5f) > 20.0 * (steps_rms(0.0f) + 1e-6));
}

TEST_CASE("175 acoustic geometry: BVH hits, Eyring room estimate and edge diffraction", "[audio][175][acoustics]") {
    AcousticGeometry geo; // 12 m wide, 4 m high wall standing in the ground slab
    geo.build({{.center = Vec3(0, 1, -4), .half_extents = Vec3(6.0f, 2.0f, 0.2f)},
               {.center = Vec3(0, -1, -4), .half_extents = Vec3(10.0f, 0.5f, 10.0f)}});
    REQUIRE(geo.triangle_count() == 24);
    const auto hit = geo.raycast(Vec3(0.0f), Vec3(0, 0, -1), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(std::abs(hit->distance - 3.8f) < 1e-3f);
    CHECK(hit->normal.z > 0.99f);
    CHECK_FALSE(geo.raycast(Vec3(0.0f), Vec3(0, 0, 1), 100.0f).has_value());

    // Wall between listener and source: the shortest detour goes over both top edges (3 m up),
    // 2 * sqrt(3^2 + 3.8^2) + 0.4 = 10.08 m (the 2-edge path over a thick wall).
    const SoundPath p = find_sound_path(geo, Vec3(0, 0, 0), Vec3(0, 0, -8));
    CHECK(p.occluded);
    CHECK(p.diffracted);
    CHECK(p.path_length_m > 9.9f);
    CHECK(p.path_length_m < 10.4f);
    CHECK(p.apparent_position.y > 1.0f); // heard from above the wall
    CHECK(p.gain < 0.3f);
    CHECK(p.lowpass_hz < 2000.0f);
    CHECK(maekawa_attenuation_db(0.0f, 500.0f) > 4.7f); // 10 log10(3) at grazing incidence
    CHECK(maekawa_attenuation_db(1.0f, 500.0f) > maekawa_attenuation_db(0.1f, 500.0f));
    // Clear line: untouched.
    const SoundPath clear = find_sound_path(geo, Vec3(0, 0, 0), Vec3(5, 0, 0));
    CHECK_FALSE(clear.occluded);
    CHECK(clear.gain == 1.0f);

    // Closed 12 x 4 x 10 m shoebox (absorption 0.1): Eyring RT60 = 0.161 V / (-S ln(1 - a)).
    AcousticGeometry room;
    const f32 a = 0.1f;
    room.build({{.center = Vec3(0, -2.1f, 0), .half_extents = Vec3(6.2f, 0.1f, 5.2f), .absorption = a},
                {.center = Vec3(0, 2.1f, 0), .half_extents = Vec3(6.2f, 0.1f, 5.2f), .absorption = a},
                {.center = Vec3(-6.1f, 0, 0), .half_extents = Vec3(0.1f, 2.2f, 5.2f), .absorption = a},
                {.center = Vec3(6.1f, 0, 0), .half_extents = Vec3(0.1f, 2.2f, 5.2f), .absorption = a},
                {.center = Vec3(0, 0, -5.1f), .half_extents = Vec3(6.2f, 2.2f, 0.1f), .absorption = a},
                {.center = Vec3(0, 0, 5.1f), .half_extents = Vec3(6.2f, 2.2f, 0.1f), .absorption = a}});
    AcousticTracer tracer;
    for (int i = 0; i < 16; ++i) tracer.trace(room, Vec3(0.5f, 0.2f, -0.3f), 16);
    const RoomEstimate est = tracer.room();
    const f32 v = 12.0f * 4.0f * 10.0f, s = 2.0f * (12.0f * 4.0f + 12.0f * 10.0f + 4.0f * 10.0f);
    const f32 expected = 0.161f * v / (-s * std::log(1.0f - a));
    INFO("rt60 " << est.rt60_s << " expected " << expected << " volume " << est.volume_m3);
    CHECK(est.enclosure == 1.0f);
    CHECK(std::abs(est.volume_m3 / v - 1.0f) < 0.25f);
    CHECK(std::abs(est.rt60_s / expected - 1.0f) < 0.3f);
    CHECK(tracer.early_taps().size() >= 4);
    AcousticTracer open;
    open.trace(AcousticGeometry{}, Vec3(0.0f), 64);
    CHECK(open.room().enclosure == 0.0f);
    CHECK(open.room().rt60_s == 0.0f);
}
