#include <catch2/catch_test_macros.hpp>

#include "rdg_test_mock.hpp"
#include "yunreal/render/render_graph.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using yr::render::test::MockCommandList;
using yr::render::test::MockRhiDevice;

TEST_CASE("RenderGraph JSON and file parsing validates schema rules", "[rdg][parser]") {
    yr::render::RenderGraph rdg;

    SECTION("Valid JSON loads cleanly") {
        constexpr const char* kValidJson = R"({
            "$schema": "../../schemas/yun.rdg.schema.json",
            "version": "1.0",
            "name": "valid_graph",
            "resources": [
                { "name": "gbuffer_albedo", "kind": "texture_2d", "format": "RGBA8_UNORM", "scale": 1.0, "transient": true, "aov": "albedo" }
            ],
            "passes": [
                { "name": "gbuffer", "type": "graphics", "shader": "shaders/pbr/gbuffer.slang", "enabled": true, "reads": [], "writes": ["gbuffer_albedo"] }
            ]
        })";
        REQUIRE(rdg.load_from_json(kValidJson).has_value());
    }

    SECTION("Unsupported version is rejected") {
        auto res = rdg.load_from_json(R"({"version":"2.0","resources":[],"passes":[]})");
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
    }

    SECTION("Duplicate resource name is rejected") {
        constexpr const char* kDupRes = R"({
            "version": "1.0",
            "resources": [
                { "name": "dup_tex", "kind": "texture_2d", "format": "RGBA8_UNORM" },
                { "name": "dup_tex", "kind": "texture_2d", "format": "RGBA16_FLOAT" }
            ],
            "passes": []
        })";
        auto res = rdg.load_from_json(kDupRes);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
    }

    SECTION("Duplicate pass name is rejected") {
        constexpr const char* kDupPass = R"({
            "version": "1.0",
            "resources": [
                { "name": "a", "kind": "texture_2d", "format": "RGBA8_UNORM" }
            ],
            "passes": [
                { "name": "p1", "type": "graphics", "reads": [], "writes": ["a"] },
                { "name": "p1", "type": "graphics", "reads": ["a"], "writes": [] }
            ]
        })";
        auto res = rdg.load_from_json(kDupPass);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
    }

    SECTION("Undeclared resource reference in reads or writes is rejected") {
        constexpr const char* kMissingRead = R"({
            "version": "1.0",
            "resources": [
                { "name": "out", "kind": "texture_2d", "format": "RGBA8_UNORM" }
            ],
            "passes": [
                { "name": "p1", "type": "graphics", "reads": ["missing_res"], "writes": ["out"] }
            ]
        })";
        auto res = rdg.load_from_json(kMissingRead);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
    }

    SECTION("Empty names and invalid scale are rejected") {
        REQUIRE_FALSE(rdg.load_from_json(
                             R"({"version":"1.0","resources":[{"name":"","kind":"texture_2d","format":"RGBA8_UNORM"}],"passes":[]})")
                          .has_value());
        REQUIRE_FALSE(rdg.load_from_json(
                             R"({"version":"1.0","resources":[{"name":"t","kind":"texture_2d","format":"RGBA8_UNORM","scale":0.0}],"passes":[]})")
                          .has_value());
    }

    SECTION("load_from_file handles missing files and reads valid JSON files") {
        const auto missing =
            std::filesystem::temp_directory_path() / "yr_nonexistent_rdg_file.yun.rdg.json";
        auto miss_res = rdg.load_from_file(missing);
        REQUIRE_FALSE(miss_res.has_value());
        REQUIRE(miss_res.error().code == yr::ErrorCode::NotFound);

        const auto temp_file =
            std::filesystem::temp_directory_path() / "yr_unit_test_valid.yun.rdg.json";
        {
            std::ofstream ofs(temp_file, std::ios::binary);
            ofs << R"({"version":"1.0","resources":[{"name":"out","kind":"texture_2d","format":"RGBA8_UNORM","aov":"lit"}],"passes":[{"name":"draw","type":"graphics","reads":[],"writes":["out"]}]})";
        }
        REQUIRE(rdg.load_from_file(temp_file).has_value());

        std::error_code ec;
        std::filesystem::remove(temp_file, ec);
    }
}

TEST_CASE("RenderGraph topological sort handles out-of-order passes, RW/WAR/WAW, cycles, and errors",
          "[rdg][topology]") {
    MockRhiDevice device;
    MockCommandList cmd;

    SECTION("Out-of-order passes sort deterministically by RAW dependencies") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "gbuffer", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "hdr", .format = "RGBA16_FLOAT"}).has_value());
        REQUIRE(rdg.add_resource({.name = "ldr", .format = "RGBA8_UNORM"}).has_value());

        std::vector<std::string> executed;
        REQUIRE(rdg.add_pass({.name = "tonemap", .reads = {"hdr"}, .writes = {"ldr"}},
                             [&](yr::rhi::IRhiCommandList&, const yr::render::RdgExecutionContext&)
                                 -> yr::Result<void> {
                                 executed.push_back("tonemap");
                                 return {};
                             })
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "lighting", .reads = {"gbuffer"}, .writes = {"hdr"}},
                             [&](yr::rhi::IRhiCommandList&, const yr::render::RdgExecutionContext&)
                                 -> yr::Result<void> {
                                 executed.push_back("lighting");
                                 return {};
                             })
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "gbuffer_pass", .reads = {}, .writes = {"gbuffer"}},
                             [&](yr::rhi::IRhiCommandList&, const yr::render::RdgExecutionContext&)
                                 -> yr::Result<void> {
                                 executed.push_back("gbuffer_pass");
                                 return {};
                             })
                    .has_value());

        REQUIRE(rdg.mark_output("ldr").has_value());
        REQUIRE_FALSE(rdg.execute(device, cmd).has_value());

        REQUIRE(rdg.compile(device, 128, 128).has_value());
        REQUIRE(rdg.last_stats().execution_order ==
                std::vector<std::string>{"gbuffer_pass", "lighting", "tonemap"});

        REQUIRE(rdg.execute(device, cmd).has_value());
        REQUIRE(executed == std::vector<std::string>{"gbuffer_pass", "lighting", "tonemap"});

        // Callback error propagates cleanly
        REQUIRE(rdg.set_pass_callback(
                       "lighting",
                       [](yr::rhi::IRhiCommandList&, const yr::render::RdgExecutionContext&)
                           -> yr::Result<void> {
                           return yr::make_error(yr::ErrorCode::RhiError, "simulated pass failure");
                       })
                    .has_value());
        auto exec_err = rdg.execute(device, cmd);
        REQUIRE_FALSE(exec_err.has_value());
        REQUIRE(exec_err.error().code == yr::ErrorCode::RhiError);

        rdg.release_gpu_resources(device);
        REQUIRE(device.live_textures.empty());
    }

    SECTION("In-place read+write and WAR overwrite preserve exact order") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "hdr", .format = "RGBA16_FLOAT"}).has_value());
        REQUIRE(rdg.add_resource({.name = "copy_v1", .format = "RGBA16_FLOAT"}).has_value());
        REQUIRE(rdg.add_resource({.name = "final", .format = "RGBA8_UNORM"}).has_value());

        REQUIRE(rdg.add_pass({.name = "base_lit", .reads = {}, .writes = {"hdr"}}).has_value());
        REQUIRE(rdg.add_pass({.name = "snapshot_v1", .reads = {"hdr"}, .writes = {"copy_v1"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "sky_inplace", .reads = {"hdr"}, .writes = {"hdr"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "tonemap", .reads = {"hdr", "copy_v1"}, .writes = {"final"}})
                    .has_value());

        REQUIRE(rdg.mark_output("final").has_value());
        REQUIRE(rdg.compile(device, 64, 64).has_value());
        REQUIRE(rdg.last_stats().execution_order ==
                std::vector<std::string>{"base_lit", "snapshot_v1", "sky_inplace", "tonemap"});

        rdg.release_gpu_resources(device);
        REQUIRE(device.live_textures.empty());
    }

    SECTION("add_pass_before declares an hdr writer ahead of an already declared reader") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "hdr", .format = "RGBA16_FLOAT"}).has_value());
        REQUIRE(rdg.add_resource({.name = "taa_out", .format = "RGBA16_FLOAT"}).has_value());
        REQUIRE(rdg.add_pass({.name = "lit", .writes = {"hdr"}}).has_value());
        REQUIRE(rdg.add_pass({.name = "taa", .reads = {"hdr"}, .writes = {"taa_out"}}).has_value());
        REQUIRE(rdg.add_pass({.name = "tonemap", .reads = {"hdr", "taa_out"}, .writes = {"taa_out"}})
                    .has_value());
        // Appended, it would run after taa (taa reads the earlier writer "lit").
        REQUIRE(rdg.add_pass_before("taa", {.name = "fx", .reads = {"hdr"}, .writes = {"hdr"}}).has_value());
        // Unknown anchor: NotFound and nothing added; duplicate names are still rejected.
        const auto missing = rdg.add_pass_before("missing", {.name = "tail", .reads = {"taa_out"}, .writes = {"taa_out"}});
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().code == yr::ErrorCode::NotFound);
        REQUIRE(rdg.add_pass({.name = "tail", .reads = {"taa_out"}, .writes = {"taa_out"}}).has_value());
        REQUIRE_FALSE(rdg.add_pass_before("taa", {.name = "fx", .writes = {"hdr"}}).has_value());
        REQUIRE(rdg.set_pass_callback("taa", {}).has_value()); // indices stay valid after the shift

        REQUIRE(rdg.mark_output("taa_out").has_value());
        REQUIRE(rdg.compile(device, 64, 64).has_value());
        REQUIRE(rdg.last_stats().execution_order ==
                std::vector<std::string>{"lit", "fx", "taa", "tonemap", "tail"});
        rdg.release_gpu_resources(device);
    }

    SECTION("Dependency cycle returns InvalidArgument naming cyclic passes") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "tex_a", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "tex_b", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_pass({.name = "pass_alpha", .reads = {"tex_b"}, .writes = {"tex_a"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "pass_beta", .reads = {"tex_a"}, .writes = {"tex_b"}})
                    .has_value());
        REQUIRE(rdg.mark_output("tex_a").has_value());

        auto res = rdg.compile(device, 64, 64);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::InvalidArgument);
        REQUIRE(res.error().message.find("pass_alpha") != std::string::npos);
        REQUIRE(res.error().message.find("pass_beta") != std::string::npos);
    }
}

TEST_CASE("RenderGraph dead-pass culling and transient aliasing optimize execution and VRAM",
          "[rdg][culling][aliasing]") {
    MockRhiDevice device;

    SECTION("Dead and disabled passes are culled with accurate statistics") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "r1", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "r2", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "unused_a", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "unused_b", .format = "RGBA8_UNORM"}).has_value());
        REQUIRE(rdg.add_resource({.name = "disabled_out", .format = "RGBA8_UNORM"}).has_value());

        REQUIRE(rdg.add_pass({.name = "live_1", .reads = {}, .writes = {"r1"}}).has_value());
        REQUIRE(rdg.add_pass({.name = "dead_1", .reads = {}, .writes = {"unused_a"}}).has_value());
        REQUIRE(rdg.add_pass({.name = "dead_2", .reads = {"unused_a"}, .writes = {"unused_b"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "disabled_pass",
                              .enabled = false,
                              .reads = {"r1"},
                              .writes = {"disabled_out"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "live_2", .reads = {"r1"}, .writes = {"r2"}}).has_value());

        REQUIRE(rdg.mark_output("r2").has_value());
        REQUIRE(rdg.mark_output("disabled_out").has_value());
        REQUIRE(rdg.compile(device, 128, 128).has_value());

        const auto& stats = rdg.last_stats();
        REQUIRE(stats.total_passes == 5);
        REQUIRE(stats.active_passes == 2);
        REQUIRE(stats.culled_passes == 3);
        REQUIRE(stats.execution_order == std::vector<std::string>{"live_1", "live_2"});
        REQUIRE_FALSE(rdg.get_texture("unused_a").is_valid());
        REQUIRE_FALSE(rdg.get_texture("unused_b").is_valid());

        rdg.release_gpu_resources(device);
        REQUIRE(device.live_textures.empty());
    }

    SECTION("Non-overlapping transient resources alias; AOV and non-transient stay distinct") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "t0", .format = "RGBA16_FLOAT", .transient = true})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "t1", .format = "RGBA16_FLOAT", .transient = true})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "t2", .format = "RGBA16_FLOAT", .transient = true})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "t3", .format = "RGBA16_FLOAT", .transient = true})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "aov_early",
                                  .format = "RGBA16_FLOAT",
                                  .transient = true,
                                  .aov = "early"})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "persistent",
                                  .format = "RGBA16_FLOAT",
                                  .transient = false})
                    .has_value());

        REQUIRE(rdg.add_pass({.name = "p0", .reads = {}, .writes = {"t0", "aov_early"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "p1", .reads = {"t0"}, .writes = {"t1", "persistent"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "p2", .reads = {"t1", "persistent"}, .writes = {"t2"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "p3", .reads = {"t2"}, .writes = {"t3"}}).has_value());
        REQUIRE(rdg.mark_output("t3").has_value());

        REQUIRE(rdg.compile(device, 256, 128).has_value());
        const auto& stats = rdg.last_stats();
        REQUIRE(stats.allocated_textures == 4);
        REQUIRE(stats.aliased_reuses == 2);
        REQUIRE(rdg.get_texture("t0") == rdg.get_texture("t2"));
        REQUIRE(rdg.get_texture("t1") == rdg.get_texture("t3"));
        REQUIRE(rdg.get_texture("aov_early") != rdg.get_texture("t2"));
        REQUIRE(rdg.get_texture("aov_early") != rdg.get_texture("t3"));
        REQUIRE(rdg.get_texture("persistent") != rdg.get_texture("t0"));
        REQUIRE(rdg.get_texture("persistent") != rdg.get_texture("t3"));

        // Recompiling at new resolution destroys old textures cleanly without leaking
        REQUIRE(rdg.compile(device, 64, 64).has_value());
        REQUIRE(device.live_textures.size() == 4);
        REQUIRE(device.total_destroyed == 4);

        rdg.release_gpu_resources(device);
        REQUIRE(device.live_textures.empty());
    }

    SECTION("Scale, 1x1 clamp, fixed extents, and 2DArray/3D/Cube descriptors are honored") {
        yr::render::RenderGraph rdg;
        REQUIRE(rdg.add_resource({.name = "half_res",
                                  .format = "R11G11B10_FLOAT",
                                  .scale = 0.5f})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "tiny_clamped",
                                  .format = "R16_FLOAT",
                                  .scale = 0.01f})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "csm",
                                  .kind = yr::render::RdgResourceKind::Texture2DArray,
                                  .format = "D32_FLOAT",
                                  .fixed_width = 512,
                                  .fixed_height = 512,
                                  .array_size = 4})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "froxel",
                                  .kind = yr::render::RdgResourceKind::Texture3D,
                                  .format = "RGBA16_FLOAT",
                                  .fixed_width = 16,
                                  .fixed_height = 8,
                                  .depth = 32})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "env_cube",
                                  .kind = yr::render::RdgResourceKind::TextureCube,
                                  .format = "RGBA16_FLOAT",
                                  .fixed_width = 64,
                                  .fixed_height = 64,
                                  .mip_levels = 4})
                    .has_value());
        REQUIRE(rdg.add_resource({.name = "atomic_key", .format = "R32_UINT", .uav = true}).has_value());
        REQUIRE(rdg.add_resource({.name = "out", .format = "RGBA8_UNORM", .aov = "lit"})
                    .has_value());

        REQUIRE(rdg.add_pass({.name = "gen",
                              .type = yr::render::RdgPassType::Compute,
                              .reads = {},
                              .writes = {"half_res", "tiny_clamped", "froxel", "atomic_key"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "shadow_and_env",
                              .type = yr::render::RdgPassType::Graphics,
                              .reads = {},
                              .writes = {"csm", "env_cube"}})
                    .has_value());
        REQUIRE(rdg.add_pass({.name = "combine",
                              .type = yr::render::RdgPassType::Graphics,
                              .reads = {"half_res", "tiny_clamped", "csm", "froxel", "env_cube", "atomic_key"},
                              .writes = {"out"}})
                    .has_value());

        REQUIRE(rdg.compile(device, 20, 10).has_value());

        const auto half_h = rdg.get_texture("half_res");
        const auto tiny_h = rdg.get_texture("tiny_clamped");
        const auto csm_h = rdg.get_texture("csm");
        const auto froxel_h = rdg.get_texture("froxel");
        const auto cube_h = rdg.get_texture("env_cube");

        REQUIRE(device.live_textures.at(half_h.index).width == 10);
        REQUIRE(device.live_textures.at(half_h.index).height == 5);
        REQUIRE(device.live_textures.at(tiny_h.index).width == 1);
        REQUIRE(device.live_textures.at(tiny_h.index).height == 1);
        REQUIRE(device.live_textures.at(csm_h.index).array_size == 4);
        REQUIRE(device.live_textures.at(csm_h.index).uav == false);
        REQUIRE(device.live_textures.at(froxel_h.index).depth == 32);
        REQUIRE(device.live_textures.at(froxel_h.index).uav == true);
        REQUIRE(device.live_textures.at(cube_h.index).is_cubemap == true);
        REQUIRE(device.live_textures.at(cube_h.index).array_size == 6);
        REQUIRE(device.live_textures.at(cube_h.index).mip_levels == 4);
        REQUIRE(device.live_textures.at(rdg.get_texture("atomic_key").index).format == yr::rhi::Format::R32_UINT);

        rdg.release_gpu_resources(device);
        REQUIRE(device.live_textures.empty());
    }
}
