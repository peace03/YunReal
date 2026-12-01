#include "yunreal/render/meshlet_pipeline.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("MeshletPipeline stub is constructible and reports empty stats", "[meshlet][stub]") {
    yr::render::MeshletPipeline pipeline;
    const auto stats = pipeline.last_cull_stats();
    CHECK(stats.meshlets_total == 0);
    CHECK_FALSE(stats.used_mesh_shader);
}
