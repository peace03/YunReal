// Item 211 (Phase E1): yr::noise over FastNoise Lite v1.1.1.
#include "yunreal/core/noise.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace yr;
using namespace yr::noise;

namespace {

std::vector<f32> grid(const NoiseDesc& d, u32 w, u32 h, u32 threads = 1) {
    std::vector<f32> v(usize{w} * h);
    REQUIRE(fill_noise_2d(d, {.width = w, .height = h, .origin = {-37.5f, 12.25f}, .step = 0.75f}, v, threads).has_value());
    return v;
}

} // namespace

TEST_CASE("noise: FastNoise Lite wrapper is deterministic, bounded and thread invariant", "[noise][e1]") {
    const NoiseDesc fbm{.seed = 42, .frequency = 0.02f, .fractal = FractalType::FBm, .octaves = 3};
    const auto a = grid(fbm, 128, 96);
    const auto b = grid(fbm, 128, 96);
    const auto s = noise_map_stats(a);
    CHECK(s.hash == noise_map_stats(b).hash);
    CHECK(s.min >= -1.05f);
    CHECK(s.max <= 1.05f);
    CHECK(s.stddev > 0.05);
    CHECK(std::abs(s.mean) < 0.25);
    // Row bands on 4 threads produce the same bits as one thread.
    CHECK(noise_map_stats(grid(fbm, 128, 96, 4)).hash == s.hash);

    NoiseDesc other = fbm;
    other.seed = 43;
    CHECK(noise_map_stats(grid(other, 128, 96)).hash != s.hash);

    // The sampler and the grid agree; 3D sampling works.
    const NoiseSampler sampler(fbm);
    CHECK(sampler.sample(-37.5f + 5 * 0.75f, 12.25f + 7 * 0.75f) == a[7 * 128 + 5]);
    const NoiseSampler copy = sampler;
    CHECK(copy.sample(1.5f, 2.5f, 3.5f) == sampler.sample(1.5f, 2.5f, 3.5f));

    // Every type / fractal combination stays finite and roughly in [-1, 1].
    for (i32 t = 0; t < 6; ++t) {
        for (i32 f = 0; f < 4; ++f) {
            const NoiseDesc d{.seed = 7, .frequency = 0.05f, .type = static_cast<NoiseType>(t),
                              .fractal = static_cast<FractalType>(f), .octaves = 3};
            const auto st = noise_map_stats(grid(d, 32, 32));
            INFO("type " << t << " fractal " << f);
            CHECK(std::isfinite(st.mean));
            CHECK(st.min >= -1.5f);
            CHECK(st.max <= 1.5f);
        }
    }
}

TEST_CASE("noise: names and validation", "[noise][e1]") {
    CHECK(parse_noise_type("value_cubic").value() == NoiseType::ValueCubic);
    CHECK(parse_fractal_type("ping_pong").value() == FractalType::PingPong);
    CHECK(parse_cellular_distance("euclidean_sq").value() == CellularDistance::EuclideanSq);
    CHECK(parse_cellular_return("distance2_div").value() == CellularReturn::Distance2Div);
    CHECK_FALSE(parse_noise_type("simplex").has_value());
    CHECK_FALSE(validate({.frequency = 0.0f}).has_value());
    CHECK_FALSE(validate({.octaves = 0}).has_value());
    CHECK_FALSE(validate({.gain = NAN}).has_value());
    std::vector<f32> small(3);
    CHECK_FALSE(fill_noise_2d({}, {.width = 2, .height = 2}, small).has_value());
}

TEST_CASE("noise: 512^2 FBm 3 octaves timing", "[noise][e1][perf]") {
    const NoiseDesc fbm{.seed = 1337, .frequency = 0.01f, .fractal = FractalType::FBm, .octaves = 3};
    std::vector<f32> v(512u * 512u);
    f64 best = 1e9;
    for (int i = 0; i < 5; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(fill_noise_2d(fbm, {.width = 512, .height = 512}, v).has_value());
        best = (std::min)(best, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::printf("E1_NOISE_CPU fbm3_512 best_ms=%.3f\n", best);
#ifdef NDEBUG
    CHECK(best <= 30.0);
#endif
}
