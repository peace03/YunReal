// ECR-R01: the completed-submission epoch must not advance while a user command list records.
// Upload arenas tag pages with the epoch; an advance mid-recording (a wait_idle from a BLAS
// eviction, or a nested synchronous submit) let them recycle pages the unsubmitted list still
// reads, which corrupted constants and lost the device ~600 frames after a scene change.
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("ECR-R01: wait_idle and nested submits inside a recording keep the completed epoch", "[rhi][epoch]") {
    auto dev = yr::rhi::create_rhi_device({.headless = true, .enable_validation = false});
    if (!dev) {
        SKIP("Headless Vulkan unavailable: " << dev.error().message);
    }
    auto& device = **dev;
    const auto submit_empty = [&](bool sync) {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        (*cmd)->end();
        REQUIRE((sync ? device.submit(**cmd) : device.submit_async(**cmd)).has_value());
    };

    submit_empty(false);
    device.wait_idle();
    const yr::u64 before = device.completed_submission_count();
    CHECK(before == 1);

    auto frame = device.create_command_list();
    REQUIRE(frame.has_value());
    (*frame)->begin();
    submit_empty(true); // completes before submit() returns
    device.wait_idle();
    CHECK(device.completed_submission_count() == before); // deferred while `frame` records

    (*frame)->end();
    device.wait_idle();
    CHECK(device.completed_submission_count() == before + 1); // the nested submit, sampled now

    // A list destroyed while still open stops counting as recording.
    {
        auto abandoned = device.create_command_list();
        REQUIRE(abandoned.has_value());
        (*abandoned)->begin();
    }
    submit_empty(true);
    CHECK(device.completed_submission_count() == before + 2);
}
