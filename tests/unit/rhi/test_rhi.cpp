#include <catch2/catch_test_macros.hpp>

#include "yunreal/platform/file_watch.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_device.hpp"

TEST_CASE("Platform RHI Phase 1 test scaffold", "[rhi]") {
    yr::platform::FileWatcher watcher;
    REQUIRE(watcher.tracked_count() == 0);
}
