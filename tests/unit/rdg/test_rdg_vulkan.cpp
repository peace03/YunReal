#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::filesystem::path find_repo_file(const std::filesystem::path& rel_path) {
    std::filesystem::path current = std::filesystem::current_path();
    for (int i = 0; i < 8; ++i) {
        if (std::filesystem::exists(current / rel_path)) {
            return (current / rel_path).lexically_normal();
        }
        if (current.has_parent_path() && current.parent_path() != current) {
            current = current.parent_path();
        } else {
            break;
        }
    }
    std::filesystem::path from_src = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 8; ++i) {
        if (std::filesystem::exists(from_src / rel_path)) {
            return (from_src / rel_path).lexically_normal();
        }
        if (from_src.has_parent_path() && from_src.parent_path() != from_src) {
            from_src = from_src.parent_path();
        } else {
            break;
        }
    }
    return rel_path;
}

} // namespace

TEST_CASE("RenderGraph loads and compiles default_pbr.yun.rdg.json on headless Vulkan",
          "[rdg][vulkan][default_pbr]") {
    const auto rdg_path = find_repo_file("shaders/rdg/default_pbr.yun.rdg.json");
    REQUIRE(std::filesystem::exists(rdg_path));

    auto dev_res = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();

    yr::render::RenderGraph rdg;
    REQUIRE(rdg.load_from_file(rdg_path).has_value());
    REQUIRE(rdg.compile(device, 320, 180).has_value());

    const auto& stats = rdg.last_stats();
    REQUIRE(stats.total_passes == 12); // + ECR-G09 decals
    REQUIRE(stats.active_passes == 12);
    REQUIRE(stats.culled_passes == 0);
    REQUIRE(stats.allocated_textures > 0);

    // Verify key topological ordering constraints
    auto index_of = [&](const std::string& pass_name) -> std::ptrdiff_t {
        const auto it =
            std::find(stats.execution_order.begin(), stats.execution_order.end(), pass_name);
        REQUIRE(it != stats.execution_order.end());
        return std::distance(stats.execution_order.begin(), it);
    };
    REQUIRE(index_of("shadow_cascades") < index_of("deferred_lighting"));
    REQUIRE(index_of("gbuffer") < index_of("gtao"));
    REQUIRE(index_of("gbuffer") < index_of("decals"));
    REQUIRE(index_of("decals") < index_of("gtao"));
    REQUIRE(index_of("gtao") < index_of("deferred_lighting"));
    REQUIRE(index_of("deferred_lighting") < index_of("sky_atmosphere"));
    REQUIRE(index_of("sky_atmosphere") < index_of("volumetric_fog"));
    REQUIRE(index_of("volumetric_fog") < index_of("taa"));
    REQUIRE(index_of("taa") < index_of("dof"));
    REQUIRE(index_of("dof") < index_of("motion_blur"));
    REQUIRE(index_of("motion_blur") < index_of("bloom"));
    REQUIRE(index_of("bloom") < index_of("tonemap_agx"));

    // Verify AOV outputs and PostFX handles remain distinct and valid
    REQUIRE(rdg.get_texture("shadow_cascades").is_valid());
    REQUIRE(rdg.get_texture("gbuffer_albedo").is_valid());
    REQUIRE(rdg.get_texture("gbuffer_normal").is_valid());
    REQUIRE(rdg.get_texture("gbuffer_velocity").is_valid());
    REQUIRE(rdg.get_texture("depth").is_valid());
    REQUIRE(rdg.get_texture("gtao").is_valid());
    REQUIRE(rdg.get_texture("hdr_lit").is_valid());
    REQUIRE(rdg.get_texture("taa_output").is_valid());
    REQUIRE(rdg.get_texture("bloom_result").is_valid());
    REQUIRE(rdg.get_texture("final_ldr").is_valid());
    REQUIRE(rdg.get_texture("gbuffer_albedo") != rdg.get_texture("final_ldr"));

    rdg.release_gpu_resources(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("RenderGraph set_resource_extent overrides a JSON-declared fixed size",
          "[rdg][vulkan][default_pbr][extent]") {
    const auto rdg_path = find_repo_file("shaders/rdg/default_pbr.yun.rdg.json");
    REQUIRE(std::filesystem::exists(rdg_path));
    auto dev_res = yr::rhi::create_rhi_device({.backend = yr::rhi::BackendKind::Vulkan, .headless = true,
                                               .enable_validation = true});
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();

    yr::render::RenderGraph rdg;
    REQUIRE(rdg.load_from_file(rdg_path).has_value());
    REQUIRE(rdg.compile(device, 320, 180).has_value());
    CHECK(device.texture_extent(rdg.get_texture("shadow_cascades")).x == 2048u); // the JSON size

    REQUIRE(rdg.set_resource_extent("shadow_cascades", 1024u, 1024u).has_value());
    REQUIRE(rdg.compile(device, 320, 180).has_value());
    const auto extent = device.texture_extent(rdg.get_texture("shadow_cascades"));
    CHECK(extent.x == 1024u);
    CHECK(extent.y == 1024u);
    CHECK(device.texture_extent(rdg.get_texture("hdr_lit")).x == 320u); // screen-sized ones unchanged

    const auto zero = rdg.set_resource_extent("shadow_cascades", 0u, 1024u);
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error().code == yr::ErrorCode::InvalidArgument);
    const auto missing = rdg.set_resource_extent("no_such_resource", 64u, 64u);
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == yr::ErrorCode::NotFound);

    rdg.release_gpu_resources(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("RenderGraph executes multi-pass pipeline on headless Vulkan with readback and zero validation errors",
          "[rdg][vulkan][execution]") {
    auto dev_res = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();

    constexpr yr::u32 kWidth = 32;
    constexpr yr::u32 kHeight = 32;

    // Import an external output texture to verify external target keep-alive and readback
    auto ext_res = device.create_texture({
        .width = kWidth,
        .height = kHeight,
        .format = yr::rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "ExternalOutput",
    });
    REQUIRE(ext_res.has_value());
    const yr::rhi::TextureHandle external_out = *ext_res;

    constexpr const char* kMultiPassJson = R"({
        "version": "1.0",
        "name": "vulkan_multi_pass_test",
        "resources": [
            { "name": "stage_a", "kind": "texture_2d", "format": "RGBA8_UNORM", "transient": true, "render_target": true },
            { "name": "stage_b", "kind": "texture_2d", "format": "RGBA8_UNORM", "transient": true, "render_target": true },
            { "name": "stage_c", "kind": "texture_2d", "format": "RGBA8_UNORM", "transient": true, "render_target": true },
            { "name": "final_out", "kind": "texture_2d", "format": "RGBA8_UNORM", "transient": false, "render_target": true },
            { "name": "dead_tex", "kind": "texture_2d", "format": "RGBA8_UNORM", "transient": true, "render_target": true }
        ],
        "passes": [
            { "name": "present_copy", "type": "transfer", "reads": ["stage_c"], "writes": ["final_out"] },
            { "name": "dead_pass", "type": "graphics", "reads": [], "writes": ["dead_tex"] },
            { "name": "copy_b_to_c", "type": "transfer", "reads": ["stage_b"], "writes": ["stage_c"] },
            { "name": "copy_a_to_b", "type": "transfer", "reads": ["stage_a"], "writes": ["stage_b"] },
            { "name": "clear_stage_a", "type": "graphics", "reads": [], "writes": ["stage_a"] }
        ]
    })";

    yr::render::RenderGraph rdg;
    REQUIRE(rdg.load_from_json(kMultiPassJson).has_value());
    REQUIRE(rdg.import_external_texture("final_out", external_out).has_value());

    std::vector<std::string> run_order;
    bool dead_called = false;

    REQUIRE(rdg.set_pass_callback(
                   "clear_stage_a",
                   [&](yr::rhi::IRhiCommandList& cmd,
                       const yr::render::RdgExecutionContext& ctx) -> yr::Result<void> {
                       run_order.push_back("clear_stage_a");
                       const auto dst = ctx.texture("stage_a");
                       REQUIRE(dst.is_valid());
                       cmd.begin_render_pass({
                           .color_targets = {dst},
                           .clear_colors = {{.rgba = {0.25f, 0.50f, 0.75f, 1.0f},
                                             .should_clear = true}},
                           .width = ctx.width,
                           .height = ctx.height,
                           .debug_name = "ClearStageA",
                       });
                       cmd.end_render_pass();
                       return {};
                   })
                .has_value());

    REQUIRE(rdg.set_pass_callback(
                   "copy_a_to_b",
                   [&](yr::rhi::IRhiCommandList& cmd,
                       const yr::render::RdgExecutionContext& ctx) -> yr::Result<void> {
                       run_order.push_back("copy_a_to_b");
                       cmd.copy_texture(ctx.texture("stage_b"), ctx.texture("stage_a"));
                       return {};
                   })
                .has_value());

    REQUIRE(rdg.set_pass_callback(
                   "copy_b_to_c",
                   [&](yr::rhi::IRhiCommandList& cmd,
                       const yr::render::RdgExecutionContext& ctx) -> yr::Result<void> {
                       run_order.push_back("copy_b_to_c");
                       cmd.copy_texture(ctx.texture("stage_c"), ctx.texture("stage_b"));
                       return {};
                   })
                .has_value());

    REQUIRE(rdg.set_pass_callback(
                   "present_copy",
                   [&](yr::rhi::IRhiCommandList& cmd,
                       const yr::render::RdgExecutionContext& ctx) -> yr::Result<void> {
                       run_order.push_back("present_copy");
                       cmd.copy_texture(ctx.texture("final_out"), ctx.texture("stage_c"));
                       return {};
                   })
                .has_value());

    REQUIRE(rdg.set_pass_callback(
                   "dead_pass",
                   [&](yr::rhi::IRhiCommandList&, const yr::render::RdgExecutionContext&)
                       -> yr::Result<void> {
                       dead_called = true;
                       return {};
                   })
                .has_value());

    REQUIRE(rdg.compile(device, kWidth, kHeight).has_value());

    const auto& stats = rdg.last_stats();
    REQUIRE(stats.total_passes == 5);
    REQUIRE(stats.active_passes == 4);
    REQUIRE(stats.culled_passes == 1);
    REQUIRE(stats.allocated_textures == 2);
    REQUIRE(stats.aliased_reuses == 1);
    REQUIRE(rdg.get_texture("stage_a") == rdg.get_texture("stage_c"));
    REQUIRE(rdg.get_texture("final_out") == external_out);
    REQUIRE(stats.execution_order ==
            std::vector<std::string>{"clear_stage_a", "copy_a_to_b", "copy_b_to_c", "present_copy"});

    auto cmd_res = device.create_command_list();
    REQUIRE(cmd_res.has_value());
    auto& cmd = *cmd_res.value();

    cmd.begin();
    REQUIRE(rdg.execute(device, cmd).has_value());
    cmd.end();

    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    REQUIRE_FALSE(dead_called);
    REQUIRE(run_order == stats.execution_order);

    auto readback_res = device.readback_texture(external_out);
    REQUIRE(readback_res.has_value());
    const auto& pixels = readback_res.value();
    REQUIRE(pixels.size() == kWidth * kHeight * 4);

    auto near_byte = [](yr::u8 actual, int expected) {
        return std::abs(static_cast<int>(actual) - expected) <= 2;
    };
    REQUIRE(near_byte(pixels[0], 64));
    REQUIRE(near_byte(pixels[1], 128));
    REQUIRE(near_byte(pixels[2], 191));
    REQUIRE(near_byte(pixels[3], 255));

    // Cross-frame pool: recompiling the same graph (as the runtime does every frame) must
    // reuse the previous physical textures instead of destroying and re-creating them.
    const yr::rhi::TextureHandle stage_a_before = rdg.get_texture("stage_a");
    REQUIRE(rdg.compile(device, kWidth, kHeight).has_value());
    CHECK(rdg.last_stats().allocated_textures == 2);
    CHECK(rdg.last_stats().pooled_reuses == 2);
    CHECK(rdg.get_texture("stage_a") == stage_a_before);
    {
        auto again = device.create_command_list();
        REQUIRE(again.has_value());
        again.value()->begin();
        REQUIRE(rdg.execute(device, *again.value()).has_value());
        again.value()->end();
        REQUIRE(device.submit(*again.value()).has_value());
        auto rb = device.readback_texture(external_out);
        REQUIRE(rb.has_value());
        CHECK(near_byte((*rb)[0], 64)); // reused textures still produce the same result
    }

    // A base-extent change flushes the pool: nothing of the old size may be reused.
    REQUIRE(rdg.compile(device, kWidth / 2, kHeight / 2).has_value());
    CHECK(rdg.last_stats().pooled_reuses == 0);

    rdg.release_gpu_resources(device);
    device.destroy_texture(external_out);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
