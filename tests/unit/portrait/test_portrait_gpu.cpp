// Headless render of a small frame: no validation errors, a lit face, deterministic output, all memory returned.
#include <catch2/catch_test_macros.hpp>

#include "portrait_shaders.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/render/portrait/portrait_renderer.hpp"

#include <algorithm>

using namespace yr;

namespace {

constexpr u32 kWidth = 320, kHeight = 180;

Result<std::vector<u8>> render_frames(rhi::IRhiDevice& device, render::PortraitRenderer& portrait, u32 frames) {
    render::PortraitView view;
    view.head_pose = portrait.rest_pose();
    portrait.reset_history();
    for (u32 i = 0; i < frames; ++i) {
        auto cmd = device.create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        if (auto r = portrait.record(**cmd, view); !r) return std::unexpected(r.error());
        (*cmd)->end();
        if (auto r = device.submit(**cmd); !r) return std::unexpected(r.error());
    }
    return device.readback_texture(portrait.output());
}

} // namespace

TEST_CASE("Portrait shader bindings list only what an entry point uses", "[portrait]") {
    auto compiler = asset::create_slang_compiler();
    REQUIRE(compiler.has_value());
    const std::string dir = YR_REPO_ROOT "/shaders/third_party/nobody";
    const auto shader = (*compiler)->compile({.source_path = dir + "/shadow_atlas.slang", .entry_point = "vs", .include_dirs = {dir}, .debug_info = false});
    REQUIRE(shader.has_value());
    const auto bindings = render::portrait::read_spirv_bindings(shader->bytecode);
    REQUIRE(bindings.has_value());
    REQUIRE(bindings->size() == 2);
    CHECK((*bindings)[0].kind == rhi::BindingKind::ConstantBuffer);
    CHECK((*bindings)[1].kind == rhi::BindingKind::StorageBufferSrv);
    CHECK_FALSE(render::portrait::read_spirv_bindings(std::vector<u8>(16)).has_value());
}

TEST_CASE("Portrait renders headless without validation errors", "[portrait][gpu]") {
    auto device = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
    if (!device) SKIP("Headless Vulkan unavailable: " << device.error().message);
    rhi::IRhiDevice& dev = **device;
    const auto before = dev.resource_stats();
    {
        const std::string people = YR_REPO_ROOT "/assets/third_party/nobody/";
        auto pool = render::PortraitPool::create(dev, {.package = people + "human_pool.yhpool", .shader_dir = YR_REPO_ROOT "/shaders/third_party/nobody",
                                                       .width = kWidth, .height = kHeight});
        if (!pool) FAIL(describe(pool.error()));
        auto portrait = render::PortraitRenderer::create(*pool, {.person = people + "adam58.yhuman"});
        if (!portrait) FAIL(describe(portrait.error()));
        const auto a = render_frames(dev, **portrait, 12);
        REQUIRE(a.has_value());
        REQUIRE(a->size() == usize{kWidth} * kHeight * 4);
        const auto pixel = [&](u32 x, u32 y) { return &(*a)[(usize{y} * kWidth + x) * 4]; };
        const u8* cheek = pixel(143, 85); // lit side of the face
        const u8* backdrop = pixel(20, 20);
        CHECK((cheek[0] > 110 && cheek[0] > cheek[1] + 20 && cheek[1] > cheek[2]));
        CHECK((backdrop[0] < 60 && std::abs(backdrop[0] - backdrop[2]) < 12));
        // Same frames after a history reset give the same picture.
        const auto b = render_frames(dev, **portrait, 12);
        REQUIRE(b.has_value());
        i32 worst = 0;
        for (usize i = 0; i < a->size(); ++i) worst = std::max(worst, std::abs(i32{(*a)[i]} - i32{(*b)[i]}));
        CHECK(worst <= 24); // the eye reflections and the grain keep small counters across the reset

        // With hair, grey strands cover the red skin of the temple; the backdrop stays.
        auto haired = render::PortraitRenderer::create(*pool, {.person = people + "adam58.yhuman", .hair = true});
        if (!haired) FAIL(describe(haired.error()));
        CHECK((*haired)->memory_bytes() > (*portrait)->memory_bytes());
        const auto c = render_frames(dev, **haired, 12);
        REQUIRE(c.has_value());
        const auto redness = [&](const std::vector<u8>& image, u32 x0, u32 y0, u32 x1, u32 y1) {
            f64 sum = 0.0;
            for (u32 y = y0; y < y1; ++y) {
                for (u32 x = x0; x < x1; ++x) {
                    const usize i = (usize{y} * kWidth + x) * 4;
                    sum += static_cast<f64>(image[i]) - static_cast<f64>(image[i + 2]);
                }
            }
            return sum / ((x1 - x0) * (y1 - y0));
        };
        const f64 bald = redness(*a, 127, 45, 131, 60), covered = redness(*c, 127, 45, 131, 60);
        INFO("temple " << bald << " -> " << covered);
        CHECK(covered < bald - 6.0);
        CHECK(std::abs(redness(*a, 4, 4, 40, 40) - redness(*c, 4, 4, 40, 40)) < 0.5);


        // Persons of the GNM topology share their own pool; the second one costs little beyond its own tables.
        auto gnm_pool = render::PortraitPool::create(dev, {.package = people + "gnm_pool.yhpool", .shader_dir = YR_REPO_ROOT "/shaders/third_party/nobody",
                                                           .width = kWidth, .height = kHeight});
        if (!gnm_pool) FAIL(describe(gnm_pool.error()));
        auto first = render::PortraitRenderer::create(*gnm_pool, {.person = people + "seorin.yhuman", .hair = true});
        if (!first) FAIL(describe(first.error()));
        const u64 pool_before = (*gnm_pool)->memory_bytes();
        auto second = render::PortraitRenderer::create(*gnm_pool, {.person = people + "kian.yhuman", .hair = true});
        if (!second) FAIL(describe(second.error()));
        CHECK((*second)->memory_bytes() + (*gnm_pool)->memory_bytes() - pool_before < u64{160} << 20);
        const auto d = render_frames(dev, **first, 12);
        REQUIRE(d.has_value());
        const auto e = render_frames(dev, **second, 12);
        REQUIRE(e.has_value());
        usize changed = 0;
        for (usize i = 0; i < d->size(); ++i) changed += std::abs(i32{(*d)[i]} - i32{(*e)[i]}) > 24;
        CHECK(changed > d->size() / 50); // mostly backdrop: two faces differ in a few percent of the channels

        // The first person's picture survives a visit of another to the shared work buffers.
        const auto again = render_frames(dev, **first, 12);
        REQUIRE(again.has_value());
        usize moved = 0;
        for (usize i = 0; i < d->size(); ++i) moved += std::abs(i32{(*d)[i]} - i32{(*again)[i]}) > 24;
        CHECK(moved < d->size() / 1000);
    }
    dev.wait_idle();
    const auto after = dev.resource_stats();
    CHECK(after.textures == before.textures);
    CHECK(after.buffers == before.buffers);
    CHECK(after.pipelines == before.pipelines);
    CHECK(dev.validation_error_count() == 0);
}

TEST_CASE("Portrait creation reports a missing package", "[portrait][gpu]") {
    auto device = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = false});
    if (!device) SKIP("Headless Vulkan unavailable: " << device.error().message);
    CHECK_FALSE(render::PortraitPool::create(**device, {.package = "missing.yhpool", .shader_dir = "missing"}).has_value());
    CHECK_FALSE(render::PortraitRenderer::create(nullptr, {.person = "missing.yhuman"}).has_value());
}
