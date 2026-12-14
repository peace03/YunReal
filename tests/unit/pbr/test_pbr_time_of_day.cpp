// SkyAtmosphere.time_of_day_h: CPU solar position (declination + hour angle, compass turned by
// north_heading_deg) that replaces the DirectionalLight rotation.
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;

namespace {
constexpr f32 kDeg = 0.017453292519943295f;
} // namespace

TEST_CASE("SkyAtmosphere time of day places the sun (solar position)", "[pbr][atmosphere][time_of_day]") {
    ecs::SkyAtmosphere s{};
    CHECK_FALSE(render::atmosphere::solar_direction(s).has_value()); // default -1: off
    auto dir = [&](f32 hour, f32 lat, f32 day, f32 north = 0.0f) {
        s.time_of_day_h = hour;
        s.latitude_deg = lat;
        s.day_of_year = day;
        s.north_heading_deg = north;
        const auto d = render::atmosphere::solar_direction(s);
        REQUIRE(d.has_value());
        CHECK(std::hypot((*d)[0], (*d)[1], (*d)[2]) == Catch::Approx(1.0f).margin(1e-4));
        return *d;
    };
    // Equator, March equinox (day 80): overhead at noon, rising in the east (+X) at 6 h.
    CHECK(dir(12.0f, 0.0f, 80.0f)[1] > 0.999f);
    const auto morning = dir(8.0f, 0.0f, 80.0f);
    CHECK(morning[0] > 0.8f);
    CHECK(std::asin(morning[1]) / kDeg == Catch::Approx(30.0f).margin(0.6));
    const auto evening = dir(16.0f, 0.0f, 80.0f);
    CHECK(evening[0] < -0.8f);
    CHECK(dir(18.5f, 0.0f, 80.0f)[1] < 0.0f); // after sunset
    // 60 N at the June solstice: noon sun 53.4 deg up, due south (+Z with north = -Z).
    const auto noon = dir(12.0f, 60.0f, 172.0f);
    CHECK(std::asin(noon[1]) / kDeg == Catch::Approx(53.44f).margin(0.2));
    CHECK(noon[2] > 0.59f);
    CHECK(std::abs(noon[0]) < 1e-3f);
    // north_heading_deg turns the compass with the Transform yaw: north at +X (yaw -90) puts the
    // noon sun (south) at -X.
    const auto turned = dir(12.0f, 60.0f, 172.0f, -90.0f);
    CHECK(turned[0] < -0.59f);
    CHECK(std::abs(turned[2]) < 1e-3f);
    // Non-finite input falls back to the defaults instead of NaN.
    s.time_of_day_h = 7.0f;
    s.latitude_deg = std::nanf("");
    const auto fallback = render::atmosphere::solar_direction(s);
    REQUIRE(fallback.has_value());
    CHECK(std::isfinite((*fallback)[1]));
}
