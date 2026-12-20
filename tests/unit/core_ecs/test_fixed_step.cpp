// Item 194 (Phase C1): FixedStepClock / InputLatch, and the render interpolation comparison of
// PLAN.md 2.3 (144 Hz display over the 60 Hz simulation). YR_PHASE_C1_RESULTS=<dir> writes
// interp_jitter.json there (LOG.md numbers).
#include "yunreal/core/fixed_step.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

struct Jitter {
    double mean = 0.0;
    double stddev = 0.0;
    double zero_frames = 0.0; ///< share of displayed frames that did not move
};

Jitter jitter(const std::vector<double>& xs) {
    Jitter j;
    std::vector<double> d;
    for (std::size_t i = 1; i < xs.size(); ++i) d.push_back(xs[i] - xs[i - 1]);
    for (const double v : d) j.mean += v;
    j.mean /= static_cast<double>(d.size());
    for (const double v : d) {
        j.stddev += (v - j.mean) * (v - j.mean);
        if (std::abs(v) < 1e-9) j.zero_frames += 1.0;
    }
    j.stddev = std::sqrt(j.stddev / static_cast<double>(d.size()));
    j.zero_frames /= static_cast<double>(d.size());
    return j;
}

} // namespace

TEST_CASE("FixedStepClock: whole steps, alpha, backlog drop and pause", "[core][fixed-step][phase-c1]") {
    yr::FixedStepClock clock;
    // 144 Hz frames: 60 steps per second, never more than one per frame.
    yr::u32 total = 0;
    for (int i = 0; i < 144; ++i) {
        const yr::u32 n = clock.advance(1.0f / 144.0f);
        CHECK(n <= 1);
        total += n;
        CHECK(clock.alpha() >= 0.0f);
        CHECK(clock.alpha() < 1.0f);
    }
    CHECK((total == 59 || total == 60)); // float accumulation may leave the last step in the accumulator

    // A 2 s hitch is clamped to max_frame_dt (0.1 s = 6 steps) and stays within max_steps.
    yr::FixedStepClock hitch;
    const yr::u32 hitch_steps = hitch.advance(2.0f);
    CHECK((hitch_steps == 5 || hitch_steps == 6));
    // max_steps = 2: the rest of the backlog is dropped, not carried into the next frame.
    yr::FixedStepClock small({.fixed_dt = 1.0f / 60.0f, .max_steps = 2, .max_frame_dt = 0.1f});
    CHECK(small.advance(0.1f) == 2);
    CHECK(small.dropped_steps() >= 3);
    CHECK(small.accumulator() < 1.0f / 60.0f);
    CHECK(small.advance(0.0f) == 0);
    // Pause drops the backlog; non-finite frame times do nothing.
    yr::FixedStepClock paused;
    (void)paused.advance(0.01f);
    CHECK(paused.advance(0.05f, 0.0f) == 0);
    CHECK(paused.accumulator() == 0.0f);
    CHECK(paused.advance(std::nanf("")) == 0);
}

TEST_CASE("InputLatch: clicks between steps survive, motion splits across steps", "[core][fixed-step][phase-c1]") {
    yr::InputLatch latch;
    // A click pressed and released within one frame that ran no step reaches the next step.
    latch.push(1u, 3.0f, 0.0f);
    latch.push(0u, 1.0f, -2.0f);
    const yr::LatchedInput a = latch.consume(0, 1);
    CHECK(a.pressed == 1u);
    CHECK(a.released == 1u);
    CHECK(a.held == 0u);
    CHECK(a.dx == Catch::Approx(4.0f));
    CHECK(a.dy == Catch::Approx(-2.0f));
    // Consumed: the next step sees nothing new.
    const yr::LatchedInput b = latch.consume(0, 1);
    CHECK(b.pressed == 0u);
    CHECK(b.dx == 0.0f);
    // Held button + 3 steps in one frame: motion split evenly, the press only on the first step.
    latch.push(2u, 9.0f, 3.0f);
    const yr::LatchedInput s0 = latch.consume(0, 3);
    const yr::LatchedInput s1 = latch.consume(1, 3);
    const yr::LatchedInput s2 = latch.consume(2, 3);
    CHECK(s0.pressed == 2u);
    CHECK(s1.pressed == 0u);
    CHECK(s2.held == 2u);
    CHECK(s0.dx + s1.dx + s2.dx == Catch::Approx(9.0f));
    CHECK(s1.dy == Catch::Approx(1.0f));
}

TEST_CASE("Render interpolation: 144 Hz display of a 60 Hz body moving at 1 m/s", "[core][fixed-step][phase-c1]") {
    // The simulation steps a body at constant speed; the display shows either the latest step
    // (interpolation off) or lerp(previous, latest, alpha) (on). Smooth motion = equal per-frame
    // displacement (1/144 m), i.e. a standard deviation near zero.
    constexpr double kSpeed = 1.0;
    yr::FixedStepClock clock;
    double prev = 0.0;
    double cur = 0.0;
    std::vector<double> off;
    std::vector<double> on;
    for (int frame = 0; frame < 144 * 4; ++frame) {
        const yr::u32 n = clock.advance(1.0f / 144.0f);
        for (yr::u32 s = 0; s < n; ++s) {
            prev = cur;
            cur += kSpeed * (1.0 / 60.0);
        }
        if (cur == 0.0) continue; // before the first step there is nothing to interpolate
        off.push_back(cur);
        on.push_back(prev + (cur - prev) * static_cast<double>(clock.alpha()));
    }
    const Jitter j_off = jitter(off);
    const Jitter j_on = jitter(on);
    const double ideal = kSpeed / 144.0;
    INFO("off mean " << j_off.mean << " sd " << j_off.stddev << " zero " << j_off.zero_frames);
    INFO("on mean " << j_on.mean << " sd " << j_on.stddev << " zero " << j_on.zero_frames);
    CHECK(j_off.mean == Catch::Approx(ideal).epsilon(0.02));
    CHECK(j_on.mean == Catch::Approx(ideal).epsilon(0.02));
    CHECK(j_off.zero_frames > 0.5);      // most 144 Hz frames repeat the last step
    CHECK(j_on.zero_frames == 0.0);
    CHECK(j_on.stddev < 0.01 * ideal);   // float alpha only
    CHECK(j_off.stddev > 1.0 * ideal);

    if (const char* dir = std::getenv("YR_PHASE_C1_RESULTS")) {
        const std::string path = (std::filesystem::path(dir) / "interp_jitter.json").string();
        if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fprintf(f,
                         "{\"display_hz\":144,\"sim_hz\":60,\"speed_mps\":1.0,\"frames\":%zu,\"ideal_step_m\":%.6f,\n"
                         " \"off\":{\"mean_m\":%.6f,\"stddev_m\":%.6f,\"still_frames\":%.4f},\n"
                         " \"on\":{\"mean_m\":%.6f,\"stddev_m\":%.8f,\"still_frames\":%.4f}}\n",
                         off.size(), ideal, j_off.mean, j_off.stddev, j_off.zero_frames, j_on.mean, j_on.stddev,
                         j_on.zero_frames);
            std::fclose(f);
        }
    }
}
