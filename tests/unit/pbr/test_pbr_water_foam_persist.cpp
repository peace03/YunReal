// 2.5-B3 acceptance (FFT ocean finish): crest foam persists after the crest has passed and fades
// with foam_decay_s (FFT only, off = bit-identical), and whitecaps_from_wind moves the whitecap
// coverage with the wind speed (Monahan) while 8 m/s keeps the given threshold bit for bit.
#include "test_pbr_water_rig.hpp"

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

render::PbrWaterData choppy_fft() {
    return render::PbrWaterData{.time_seconds = 5.0f,
                                .wave_mode = render::WaterWaveMode::Fft,
                                .wave_height_m = 1.2f,
                                .wave_length_m = 8.0f,
                                .choppiness = 1.0f,
                                .shore_foam_depth_m = 0.0f,
                                .crest_foam_threshold = 0.0f,
                                .crest_foam_intensity = 1.0f,
                                .reflection_mode = render::WaterReflectionMode::Ibl,
                                .caustics_intensity = 0.0f};
}

/// Pixels `on` brightens over `off` (foam is the bright part under a dark sky, no sun).
u32 foam_pixels(const water_test::Frame& on, const water_test::Frame& off, u32 w, u32 h) {
    u32 n = 0;
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            n += pbr_test::luminance(on.at(x, y)) > pbr_test::luminance(off.at(x, y)) + 0.005f ? 1u : 0u;
        }
    }
    return n;
}

} // namespace

TEST_CASE("FFT crest foam persists after the crest and fades with foam_decay_s", "[pbr][water][foam][fft][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 30.0f, 0.001f), Vec3(0.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    const render::PbrLightData dark = water_test::sun_light(0.0f);
    constexpr f32 kEnd = 6.0f;
    // Foam pixels of the frame at kEnd after running 1 s of 1/20 s frames with `decay`.
    const auto run = [&](f32 decay) {
        auto w = choppy_fft();
        w.foam_decay_s = decay;
        water_test::Frame last;
        for (f32 t = kEnd - 1.0f; t <= kEnd + 1e-4f; t += 0.05f) {
            w.time_seconds = t;
            rig.pbr.set_water(w);
            last = rig.render(cam, dark);
        }
        auto off = w;
        off.crest_foam_intensity = 0.0f;
        off.foam_decay_s = 0.0f;
        rig.pbr.set_water(off);
        return foam_pixels(last, rig.render(cam, dark), rig.width, rig.height);
    };
    const u32 instant = run(0.0f);
    const u32 short_decay = run(0.15f);
    const u32 long_decay = run(4.0f);
    INFO("foam pixels instant " << instant << " decay 0.15 s " << short_decay << " decay 4 s " << long_decay);
    REQUIRE(instant > 50u);
    CHECK(long_decay > instant + instant / 3u); // trails left behind by crests that already broke
    CHECK(long_decay > short_decay);            // and they fade faster with a shorter decay

    // Off: bit-identical to never setting it; Gerstner waves ignore it.
    auto w = choppy_fft();
    w.time_seconds = kEnd;
    rig.pbr.set_water(w);
    const auto plain = rig.render(cam, dark);
    w.foam_decay_s = 0.0f;
    rig.pbr.set_water(w);
    CHECK(rig.render(cam, dark).hdr == plain.hdr);
    w.wave_mode = render::WaterWaveMode::Gerstner;
    rig.pbr.set_water(w);
    const auto gerstner = rig.render(cam, dark);
    w.foam_decay_s = 4.0f;
    rig.pbr.set_water(w);
    CHECK(rig.render(cam, dark).hdr == gerstner.hdr);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Whitecap coverage follows the wind speed (Monahan) when opted in", "[pbr][water][foam][vulkan]") {
    // CPU: zero shift when off or at 8 m/s, monotonic in the wind, clamped.
    render::PbrWaterData w = choppy_fft();
    w.wind_speed_mps = 14.0f;
    CHECK(render::water::whitecap_threshold_shift(w) == 0.0f);
    w.whitecaps_from_wind = true;
    const auto shift = [&](f32 u) {
        w.wind_speed_mps = u;
        return render::water::whitecap_threshold_shift(w);
    };
    CHECK(shift(8.0f) == Catch::Approx(0.0f).margin(1e-6));
    CHECK(shift(4.0f) < shift(6.0f));
    CHECK(shift(6.0f) < 0.0f);
    CHECK(shift(10.0f) > 0.0f);
    CHECK(shift(12.0f) < shift(14.0f));
    CHECK(shift(13.0f) == Catch::Approx(0.0625f * 3.41f * std::log2(13.0f / 8.0f)).margin(1e-5));
    CHECK(shift(40.0f) == Catch::Approx(0.4f));
    CHECK(shift(0.0f) == Catch::Approx(-0.4f));
    CHECK(std::isfinite(shift(std::nanf(""))));

    water_test::Rig rig;
    if (!rig.init(true)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 30.0f, 0.001f), Vec3(0.0f, 0.0f, 0.0f), rig.width, rig.height, true);
    const render::PbrLightData dark = water_test::sun_light(0.0f);
    // Manual spectrum: the waves stay the same, only the whitecap threshold follows the wind.
    const auto frame = [&](f32 wind, bool from_wind, f32 intensity = 1.0f) {
        auto s = choppy_fft();
        s.wind_speed_mps = wind;
        s.whitecaps_from_wind = from_wind;
        s.crest_foam_intensity = intensity;
        rig.pbr.set_water(s);
        return rig.render(cam, dark);
    };
    const auto off = frame(8.0f, false, 0.0f);
    const auto given = frame(8.0f, false);
    CHECK(frame(8.0f, true).hdr == given.hdr);
    const u32 calm = foam_pixels(frame(4.0f, true), off, rig.width, rig.height);
    const u32 moderate = foam_pixels(given, off, rig.width, rig.height);
    const u32 strong = foam_pixels(frame(14.0f, true), off, rig.width, rig.height);
    INFO("whitecap pixels 4 m/s " << calm << " 8 m/s " << moderate << " 14 m/s " << strong);
    CHECK(calm < moderate);
    CHECK(strong > moderate + moderate / 4u);
    REQUIRE(rig.device->validation_error_count() == 0u);
}
