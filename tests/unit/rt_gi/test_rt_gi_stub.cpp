#include "yunreal/render/rt_gi_pipeline.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("RtGiPipeline stub is constructible and reports empty stats", "[rt_gi][stub]") {
    yr::render::RtGiPipeline pipeline;
    const auto stats = pipeline.stats();
    CHECK(stats.blas_count == 0);
    CHECK_FALSE(stats.ray_query_supported);
}
