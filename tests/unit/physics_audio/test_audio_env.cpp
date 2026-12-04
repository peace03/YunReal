// ECR-G10 audio realism: occlusion, doppler, attenuation models, reverb zones, ambience mixer,
// one-shots and the master volume (F2) regression. Null backend + render_pcm only.
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::audio;

namespace {

constexpr u32 kRate = 48000;

AudioEngine make_engine(u32 max_ambient_oneshots = 8, u64 seed = 1) {
    AudioEngine e;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    desc.max_ambient_oneshots = max_ambient_oneshots;
    desc.seed = seed;
    REQUIRE(e.initialize(desc).has_value());
    e.set_listener({});
    return e;
}

double rms(const std::vector<f32>& s) {
    double acc = 0.0;
    for (const f32 x : s) acc += static_cast<double>(x) * x;
    return s.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(s.size()));
}

double render_rms(AudioEngine& e, u32 frames) {
    auto pcm = e.render_pcm(frames);
    REQUIRE(pcm.has_value());
    return rms(pcm->samples);
}

/// Left-channel frequency from rising zero crossings.
double zc_frequency(const PcmSnapshot& pcm) {
    const usize frames = pcm.samples.size() / pcm.channels;
    usize first = 0, last = 0, count = 0;
    for (usize i = 1; i < frames; ++i) {
        if (pcm.samples[(i - 1) * pcm.channels] < 0.0f && pcm.samples[i * pcm.channels] >= 0.0f) {
            if (count == 0) first = i;
            last = i;
            ++count;
        }
    }
    return count < 2 ? 0.0 : static_cast<double>(count - 1) * kRate / static_cast<double>(last - first);
}

flecs::entity add_listener(ecs::World& w, Vec3 p = Vec3(0.0f)) {
    auto l = w.create_entity("listener");
    l.set<ecs::Transform>({.position = {p.x, p.y, p.z}});
    l.set<ecs::AudioListener>({});
    return l;
}

} // namespace

TEST_CASE("G10 occlusion low-passes and attenuates only when the query reports a blocker",
          "[audio][g10][occlusion]") {
    const auto measure = [](const char* clip, f32 occ, bool enabled) {
        AudioEngine e = make_engine();
        e.set_occlusion_query([occ](const Vec3&, const Vec3&, u64) { return occ; });
        ecs::World w;
        add_listener(w);
        auto src = w.create_entity("src");
        src.set<ecs::Transform>({.position = {0.0f, 0.0f, -2.0f}});
        src.set<ecs::AudioSource>({.clip = clip, .looping = true, .occlusion_enabled = enabled});
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)render_rms(e, 4800); // filter / gain smoothing settle
        return render_rms(e, 9600);
    };
    const double base_low = measure("tone:200", 0.0f, false);
    const double base_high = measure("tone:4000", 0.0f, false);
    REQUIRE(base_low > 0.01);
    // Query 0 on an occlusion-enabled voice: same as before.
    CHECK(std::abs(measure("tone:200", 0.0f, true) / base_low - 1.0) < 0.02);
    CHECK(std::abs(measure("tone:4000", 0.0f, true) / base_high - 1.0) < 0.02);

    const double low_ratio = measure("tone:200", 1.0f, true) / base_low;
    const double high_ratio = measure("tone:4000", 1.0f, true) / base_high;
    INFO("200 Hz ratio " << low_ratio << ", 4 kHz ratio " << high_ratio);
    CHECK(low_ratio < 0.35);              // -12 dB gain (0.25) + slight LPF
    CHECK(high_ratio < 0.5 * low_ratio); // high frequencies are cut much harder
}

TEST_CASE("G10 doppler follows c/(c-v) and ignores teleports", "[audio][g10][doppler]") {
    constexpr f32 kDt = 0.1f;
    constexpr u32 kFrames = static_cast<u32>(kRate * kDt);
    const auto run = [&](f32 speed, f32 doppler, int teleport_step) {
        AudioEngine e = make_engine();
        ecs::World w;
        add_listener(w);
        auto src = w.create_entity("car");
        f32 z = -150.0f;
        src.set<ecs::Transform>({.position = {0.0f, 0.0f, z}});
        src.set<ecs::AudioSource>({.clip = "tone:1000", .looping = true, .doppler_factor = doppler});
        std::vector<double> freqs;
        for (int step = 0; step < 10; ++step) {
            z += step == teleport_step ? 100.0f : speed * kDt; // 1000 m/s jump = teleport
            src.set<ecs::Transform>({.position = {0.0f, 0.0f, z}});
            REQUIRE(e.update(w, kDt).has_value());
            auto pcm = e.render_pcm(kFrames);
            REQUIRE(pcm.has_value());
            freqs.push_back(zc_frequency(*pcm));
        }
        return freqs;
    };
    const double expected = 1000.0 * 343.3 / (343.3 - 20.0);
    const auto approach = run(20.0f, 1.0f, -1);
    for (usize i = 2; i < approach.size(); ++i) {
        INFO("block " << i << " freq " << approach[i] << " expected " << expected);
        CHECK(std::abs(approach[i] / expected - 1.0) < 0.03);
    }
    const auto off = run(20.0f, 0.0f, -1); // doppler_factor 0 (default): no shift
    CHECK(std::abs(off[5] / 1000.0 - 1.0) < 0.02);

    const auto jump = run(0.0f, 1.0f, 4);
    for (usize i = 1; i < jump.size(); ++i) {
        INFO("teleport block " << i << " freq " << jump[i]);
        CHECK(std::abs(jump[i] / 1000.0 - 1.0) < 0.03);
    }
}

TEST_CASE("G10 attenuation models match their curves at three distances", "[audio][g10][attenuation]") {
    struct Case {
        const char* name;
        f32 rolloff;
        double at5, at20;
    };
    const Case cases[] = {
        {"inverse", 1.0f, 1.0 / 5.0, 1.0 / 20.0},
        {"linear", 1.0f, 1.0 - 4.0 / 49.0, 1.0 - 19.0 / 49.0},
        {"exponential", 2.0f, 1.0 / 25.0, 1.0 / 400.0},
        {"none", 1.0f, 1.0, 1.0},
    };
    for (const Case& c : cases) {
        const auto loud = [&](f32 d) {
            AudioEngine e = make_engine();
            REQUIRE(e.play_tone(440.0f, 5.0f, {.position = Vec3(0, 0, -d),
                                               .attenuation = parse_attenuation(c.name),
                                               .rolloff = c.rolloff})
                        .has_value());
            (void)render_rms(e, 2400); // spatializer gain smoothing
            return render_rms(e, 9600);
        };
        const double ref = loud(1.0f);
        INFO(c.name);
        REQUIRE(ref > 0.01);
        CHECK(std::abs(loud(5.0f) / ref / c.at5 - 1.0) < 0.05);
        CHECK(std::abs(loud(20.0f) / ref / c.at20 - 1.0) < 0.05);
    }
    CHECK(parse_attenuation("bogus") == Attenuation::Inverse);
}

namespace {

/// Tone burst then silence; returns the tail RMS (after the dry signal stopped).
double reverb_tail(bool in_zone, f32 decay_s, bool spatial) {
    AudioEngine e = make_engine();
    ecs::World w;
    add_listener(w);
    auto zone = w.create_entity("cave");
    zone.set<ecs::Transform>({.position = {in_zone ? 0.0f : 100.0f, 0.0f, 0.0f}});
    zone.set<ecs::ReverbZone>({.half_extents = {10.0f, 10.0f, 10.0f}, .decay_time_s = decay_s, .wet = 0.5f});
    REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    REQUIRE(e.play_tone(800.0f, 0.2f, {.position = Vec3(0, 0, -2), .spatial = spatial}).has_value());
    (void)render_rms(e, kRate / 4);  // burst (+ a little)
    (void)render_rms(e, kRate / 4);  // skip the early part of the tail
    return render_rms(e, kRate / 2); // tail window 0.5 .. 1.0 s
}

} // namespace

TEST_CASE("G10 reverb zones add a decay-dependent tail only for spatial voices", "[audio][g10][reverb]") {
    const double inside = reverb_tail(true, 2.0f, true);
    const double outside = reverb_tail(false, 2.0f, true);
    INFO("inside " << inside << " outside " << outside);
    CHECK(inside > 1e-3);
    CHECK(inside > 20.0 * outside);

    const double short_tail = reverb_tail(true, 0.6f, true);
    const double long_tail = reverb_tail(true, 4.0f, true);
    INFO("decay 0.6 s " << short_tail << " decay 4 s " << long_tail);
    CHECK(long_tail > 2.0 * short_tail);

    CHECK(reverb_tail(true, 2.0f, false) < 1e-4); // non-spatial / UI bypasses the reverb bus
}

TEST_CASE("G10 crossing a reverb zone boundary has no block-to-block jumps", "[audio][g10][reverb]") {
    AudioEngine e = make_engine();
    ecs::World w;
    auto listener = add_listener(w, Vec3(-20.0f, 0.0f, 0.0f));
    auto zone = w.create_entity("hall");
    zone.set<ecs::Transform>({});
    zone.set<ecs::ReverbZone>({.shape = "sphere", .radius = 5.0f, .blend_distance_m = 2.0f, .wet = 0.6f});
    auto src = w.create_entity("radio");
    src.set<ecs::AudioSource>({.clip = "tone:500", .looping = true});
    constexpr f32 kDt = 1.0f / 60.0f;
    double prev = -1.0;
    double worst = 1.0;
    for (int step = 0; step < 150; ++step) { // 15 m/s from x = -20 to x = +17.5
        const f32 x = -20.0f + 0.25f * static_cast<f32>(step);
        listener.set<ecs::Transform>({.position = {x, 0.0f, 0.0f}});
        src.set<ecs::Transform>({.position = {x, 0.0f, -2.0f}}); // moves with the listener
        REQUIRE(e.update(w, kDt).has_value());
        const double r = render_rms(e, 800);
        if (prev > 0.0) worst = (std::max)(worst, (std::max)(r / prev, prev / r));
        prev = r;
        if (step == 90) CHECK(e.stats().reverb_wet > 0.3f); // well inside after the fade
    }
    INFO("worst block ratio " << worst);
    CHECK(worst < 1.25);
}

TEST_CASE("G10 ambient layers cross-fade with equal power and keep looping at zero gain",
          "[audio][g10][ambience]") {
    const auto sweep = [](f32 range_min, f32 range_max) {
        AudioEngine e = make_engine();
        ecs::World w;
        add_listener(w);
        auto layer = w.create_entity("rain_bed");
        layer.set<ecs::AmbientLayer>({.clip = "tone:300", .parameter = "rain", .range_min = range_min,
                                      .range_max = range_max, .fade_width = 0.2f, .fade_seconds = 0.0f});
        std::vector<double> gains;
        e.set_ambience_parameter("rain", range_min < 0.25f ? 0.25f : 0.75f); // fully inside
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        const double full = render_rms(e, 2400);
        REQUIRE(full > 0.01);
        for (int i = 0; i <= 40; ++i) {
            e.set_ambience_parameter("rain", 0.3f + 0.01f * static_cast<f32>(i));
            REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
            gains.push_back(render_rms(e, 2400) / full);
            CHECK(e.stats().active_voices == 1u); // never stopped: loop phase kept at gain 0
        }
        return gains;
    };
    const auto a = sweep(0.0f, 0.5f);
    const auto b = sweep(0.5f, 1.0f);
    for (usize i = 0; i < a.size(); ++i) {
        INFO("step " << i << " a " << a[i] << " b " << b[i]);
        CHECK(std::abs(a[i] * a[i] + b[i] * b[i] - 1.0) < 0.05);
        if (i > 0) {
            CHECK(std::abs(a[i] - a[i - 1]) < 0.1);
            CHECK(std::abs(b[i] - b[i - 1]) < 0.1);
        }
    }
    CHECK(a.front() > 0.95);
    CHECK(a.back() < 0.05);
    CHECK(b.back() > 0.95);

    // fade_seconds ramps the gain over time instead of jumping.
    AudioEngine e = make_engine();
    ecs::World w;
    add_listener(w, Vec3(0.0f, 0.0f, 0.0f));
    auto layer = w.create_entity("summit_wind");
    layer.set<ecs::AmbientLayer>({.clip = "tone:300", .parameter = "altitude", .range_min = 100.0f,
                                  .range_max = 1000.0f, .fade_width = 0.0f, .fade_seconds = 1.0f});
    REQUIRE(e.update(w, 0.1f).has_value());
    CHECK(render_rms(e, 2400) < 1e-6); // altitude 0: silent
    w.raw().lookup("listener").set<ecs::Transform>({.position = {0.0f, 500.0f, 0.0f}});
    REQUIRE(e.update(w, 0.5f).has_value());
    const double half = render_rms(e, 2400);
    REQUIRE(e.update(w, 0.5f).has_value());
    const double full = render_rms(e, 2400);
    CHECK(half > 0.3 * full);
    CHECK(half < 0.7 * full);
}

namespace {

std::vector<int> oneshot_steps(u64 seed, u32 cap, f32 lo, f32 hi, u64* skipped = nullptr) {
    AudioEngine e = make_engine(cap, seed);
    ecs::World w;
    add_listener(w);
    auto birds = w.create_entity("birds");
    birds.set<ecs::AmbientOneShot>({.clips = {"tone:600", "tone:900"}, .interval_min_s = lo,
                                    .interval_max_s = hi, .radius_min_m = 5.0f, .radius_max_m = 10.0f});
    std::vector<int> steps;
    u64 played = 0;
    for (int step = 0; step < 600; ++step) {
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value()); // a skip is never an error
        (void)e.render_pcm(800);
        const AudioStats s = e.stats();
        if (s.oneshots_played + s.oneshots_skipped > played) steps.push_back(step);
        played = s.oneshots_played + s.oneshots_skipped;
        if (skipped != nullptr) *skipped = s.oneshots_skipped;
    }
    return steps;
}

} // namespace

TEST_CASE("G10 ambient one-shots are seeded, respect intervals and skip past the voice cap",
          "[audio][g10][ambience]") {
    const auto a = oneshot_steps(7, 8, 0.5f, 1.5f);
    const auto b = oneshot_steps(7, 8, 0.5f, 1.5f);
    REQUIRE(a.size() >= 6u);
    CHECK(a == b);
    CHECK(a != oneshot_steps(8, 8, 0.5f, 1.5f));
    for (usize i = 1; i < a.size(); ++i) {
        const double gap = static_cast<double>(a[i] - a[i - 1]) / 60.0;
        INFO("gap " << gap);
        CHECK(gap >= 0.5 - 1.0 / 60.0);
        CHECK(gap <= 1.5 + 1.0 / 60.0);
    }

    u64 skipped = 0;
    const auto dense = oneshot_steps(3, 1, 0.05f, 0.1f, &skipped); // 0.25 s tones, cap 1
    CHECK(!dense.empty());
    CHECK(skipped > 0u);
}

TEST_CASE("G10 F2: AudioListener volume multiplies the settings master volume", "[audio][g10][f2]") {
    const auto level = [](f32 master, f32 listener_volume) {
        AudioEngine e = make_engine();
        e.set_master_volume(master);
        ecs::World w;
        auto l = add_listener(w);
        l.set<ecs::AudioListener>({.master_volume = listener_volume});
        REQUIRE(e.play_tone(440.0f, 5.0f, {.spatial = false}).has_value());
        REQUIRE(e.sync_from_ecs(w).has_value());
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        const double r = render_rms(e, 4800);
        CHECK(e.master_volume() == master); // the settings value is never overwritten
        return r;
    };
    const double full = level(1.0f, 1.0f);
    REQUIRE(full > 0.01);
    CHECK(std::abs(level(0.25f, 1.0f) / full - 0.25) < 0.01);
    CHECK(std::abs(level(0.25f, 0.5f) / full - 0.125) < 0.01);
}

TEST_CASE("G10 audio components round-trip through the scene codec", "[audio][g10][ecs]") {
    constexpr const char* kScene = R"({
      "version": "1.0",
      "entities": [{
        "id": "crater",
        "components": {
          "AudioSource": {"clip": "wind.wav", "attenuation": "linear", "rolloff": 0.5,
                          "doppler_factor": 1.0, "occlusion_enabled": true, "occlusion_gain_db": -6.0},
          "ReverbZone": {"shape": "sphere", "radius": 40.0, "priority": 2, "decay_time_s": 4.0},
          "AmbientLayer": {"clip": "rain.ogg", "parameter": "rain", "range_min": 0.4},
          "AmbientOneShot": {"clips": ["gull1.wav", "gull2.wav"], "interval_min_s": 2.0}
        }
      }]
    })";
    ecs::World world;
    REQUIRE(ecs::load_scene_json(world, kScene).has_value());
    auto saved = ecs::save_scene_json(world);
    REQUIRE(saved.has_value());
    ecs::World reloaded;
    REQUIRE(ecs::load_scene_json(reloaded, *saved).has_value());
    auto e = reloaded.raw().lookup("crater");
    REQUIRE(e.is_valid());
    CHECK(e.get<ecs::AudioSource>().attenuation == "linear");
    CHECK(e.get<ecs::AudioSource>().occlusion_enabled);
    CHECK(e.get<ecs::AudioSource>().occlusion_gain_db == -6.0f);
    CHECK(e.get<ecs::ReverbZone>().shape == "sphere");
    CHECK(e.get<ecs::ReverbZone>().priority == 2);
    CHECK(e.get<ecs::AmbientLayer>().parameter == "rain");
    CHECK(e.get<ecs::AmbientOneShot>().clips.size() == 2u);
    CHECK(e.get<ecs::AmbientOneShot>().interval_min_s == 2.0f);
}

namespace {

bool all_finite(const PcmSnapshot& pcm) {
    for (const f32 s : pcm.samples) {
        if (!std::isfinite(s)) return false;
    }
    return true;
}

} // namespace

TEST_CASE("G10 review M1: a full voice pool never turns an AmbientLayer into an update error",
          "[audio][g10][regression]") {
    AudioEngine e;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    desc.max_voices = 1;
    REQUIRE(e.initialize(desc).has_value());
    ecs::World w;
    add_listener(w);
    auto src = w.create_entity("src");
    src.set<ecs::Transform>({});
    src.set<ecs::AudioSource>({.clip = "tone:440", .looping = true, .spatial = false});
    auto bed = w.create_entity("bed");
    bed.set<ecs::AmbientLayer>({.clip = "tone:300"});
    for (int i = 0; i < 10; ++i) {
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value()); // layer waits for a voice, quietly
        REQUIRE(e.render_pcm(800).has_value());
    }
    CHECK(e.stats().active_voices == 1u);
    src.destruct(); // the freed voice goes to the layer on a later update
    REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    CHECK(render_rms(e, 2400) > 0.01);
}

TEST_CASE("G10 review: non-finite dt and component fields never produce NaN audio",
          "[audio][g10][regression]") {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    const f32 inf = std::numeric_limits<f32>::infinity();
    AudioEngine e = make_engine();
    ecs::World w;
    add_listener(w);
    auto good = w.create_entity("good_zone");
    good.set<ecs::Transform>({});
    good.set<ecs::ReverbZone>({});
    auto bad = w.create_entity("bad_zone");
    bad.set<ecs::Transform>({});
    bad.set<ecs::ReverbZone>({.priority = 5, .decay_time_s = inf, .early_delay_ms = nan, .wet = nan});
    auto bed = w.create_entity("bed");
    bed.set<ecs::AmbientLayer>({.clip = "tone:300", .volume = nan, .parameter = "rain", .range_min = nan,
                                .fade_seconds = nan});
    auto bed2 = w.create_entity("bed2");
    bed2.set<ecs::AmbientLayer>({.clip = "tone:500", .parameter = "rain", .fade_seconds = nan});
    auto shots = w.create_entity("shots");
    shots.set<ecs::AmbientOneShot>({.clips = {"tone:700"}, .interval_min_s = nan, .interval_max_s = inf});
    auto src = w.create_entity("src");
    src.set<ecs::Transform>({.position = {0.0f, 0.0f, -2.0f}});
    src.set<ecs::AudioSource>({.clip = "tone:440", .looping = true, .doppler_factor = 1.0f});
    e.set_ambience_parameter("rain", 0.5f);
    for (const f32 dt : {1.0f / 60.0f, nan, inf, -1.0f, 1.0f / 60.0f, 0.0f, 1.0f / 60.0f}) {
        REQUIRE(e.update(w, dt).has_value());
        auto pcm = e.render_pcm(800);
        REQUIRE(pcm.has_value());
        CHECK(all_finite(*pcm));
        CHECK(std::isfinite(e.stats().reverb_wet));
        CHECK(std::isfinite(e.stats().reverb_decay_s));
    }
    CHECK(render_rms(e, 2400) > 0.01); // the healthy source and layer still play
}

TEST_CASE("G10 review: moving between zones with different early delays swaps the delay safely",
          "[audio][g10][regression]") {
    AudioEngine e = make_engine();
    ecs::World w;
    auto listener = add_listener(w);
    auto near_zone = w.create_entity("near");
    near_zone.set<ecs::Transform>({.position = {-10.0f, 0.0f, 0.0f}});
    near_zone.set<ecs::ReverbZone>({.blend_distance_m = 4.0f, .early_delay_ms = 10.0f, .early_gain = 0.5f});
    auto far_zone = w.create_entity("far");
    far_zone.set<ecs::Transform>({.position = {10.0f, 0.0f, 0.0f}});
    far_zone.set<ecs::ReverbZone>({.blend_distance_m = 4.0f, .early_delay_ms = 120.0f, .early_gain = 0.5f});
    auto src = w.create_entity("src");
    src.set<ecs::AudioSource>({.clip = "tone:600", .looping = true});
    for (int step = 0; step < 240; ++step) { // two full sweeps between the zones
        const f32 x = 15.0f * std::sin(static_cast<f32>(step) * 0.0523599f);
        listener.set<ecs::Transform>({.position = {x, 0.0f, 0.0f}});
        src.set<ecs::Transform>({.position = {x, 0.0f, -2.0f}});
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        auto pcm = e.render_pcm(800);
        REQUIRE(pcm.has_value());
        CHECK(all_finite(*pcm));
        CHECK(rms(pcm->samples) > 0.01);
    }
}

TEST_CASE("G10 review: the first active listener wins and removing it restores the volume",
          "[audio][g10][regression]") {
    AudioEngine e = make_engine();
    e.set_master_volume(0.5f);
    ecs::World w;
    auto first = add_listener(w);
    first.set<ecs::AudioListener>({.master_volume = 0.5f});
    auto second = w.create_entity("listener2");
    second.set<ecs::Transform>({});
    second.set<ecs::AudioListener>({.master_volume = 1.0f});
    REQUIRE(e.play_tone(440.0f, 5.0f, {.spatial = false}).has_value());
    REQUIRE(e.sync_from_ecs(w).has_value());
    const double quarter = render_rms(e, 4800);
    first.destruct();
    second.destruct();
    REQUIRE(e.sync_from_ecs(w).has_value()); // no listener: settings volume alone (0.5)
    const double half = render_rms(e, 4800);
    CHECK(std::abs(half / quarter - 2.0) < 0.05);
}
