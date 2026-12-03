#include <catch2/catch_test_macros.hpp>

#include "player_hud.hpp"

#include <imgui.h>

#include <filesystem>
#include <vector>

namespace {

using yr::script::ScriptHudCommand;

[[nodiscard]] ScriptHudCommand text_cmd(const char* id, const char* text, yr::f32 x = 0.0f) {
    return {.id = id, .text = text, .x = x, .y = 5.0f, .size = 20.0f, .color = {1, 0, 0, 1}};
}

} // namespace

TEST_CASE("PlayerHud: upsert, remove and clear_all manage commands by id", "[player][hud]") {
    yr::player::PlayerHudOverlay hud;
    CHECK(hud.item_count() == 0u);

    const std::vector<ScriptHudCommand> first = {text_cmd("score", "0"), text_cmd("hp", "100")};
    hud.apply_commands(first);
    REQUIRE(hud.item_count() == 2u);

    // Same id updates in place (no duplicate), keeping draw order.
    const std::vector<ScriptHudCommand> update = {text_cmd("score", "\xED\x95\x9C 42", 12.0f)};
    hud.apply_commands(update);
    REQUIRE(hud.item_count() == 2u);
    const auto* score = hud.find("score");
    REQUIRE(score != nullptr);
    CHECK(score->text == "\xED\x95\x9C 42");
    CHECK(score->x == 12.0f);
    CHECK(score->y == 5.0f);
    CHECK(score->size == 20.0f);
    CHECK(score->color[0] == 1.0f);

    ScriptHudCommand remove{.id = "hp", .remove = true};
    hud.apply_commands(std::vector{remove});
    CHECK(hud.item_count() == 1u);
    CHECK(hud.find("hp") == nullptr);
    // Removing an unknown id is a no-op.
    hud.apply_commands(std::vector{ScriptHudCommand{.id = "nope", .remove = true}});
    CHECK(hud.item_count() == 1u);

    // clear_all then upsert in the same batch keeps only what follows the clear.
    const std::vector<ScriptHudCommand> batch = {ScriptHudCommand{.clear_all = true},
                                                 text_cmd("a", "A")};
    hud.apply_commands(batch);
    CHECK(hud.item_count() == 1u);
    CHECK(hud.find("a") != nullptr);
    hud.apply_commands(std::vector{ScriptHudCommand{.clear_all = true}});
    CHECK(hud.item_count() == 0u);
}

TEST_CASE("PlayerHud: render is a safe no-op without items or initialization", "[player][hud]") {
    yr::player::PlayerHudOverlay hud;
    hud.apply_commands(std::vector{text_cmd("a", "A")});
    // No device is needed because the overlay is not initialized; must not crash or error.
    auto device_res = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    CHECK(hud.render(**device_res, {}, yr::rhi::Format::RGBA8_UNORM, 64, 64).has_value());
}

TEST_CASE("PlayerHud: overlay draws over existing pixels without clearing them",
          "[player][hud][gpu]") {
    auto device_res = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    yr::rhi::IRhiDevice& device = **device_res;

    constexpr yr::u32 kW = 128;
    constexpr yr::u32 kH = 64;
    auto tex = device.create_texture({.width = kW,
                                      .height = kH,
                                      .format = yr::rhi::Format::RGBA8_UNORM,
                                      .render_target = true,
                                      .debug_name = "hud_test_target"});
    REQUIRE(tex.has_value());
    std::vector<yr::u8> blue(static_cast<std::size_t>(kW) * kH * 4u);
    for (std::size_t i = 0; i < blue.size(); i += 4) {
        blue[i + 0] = 0;
        blue[i + 1] = 0;
        blue[i + 2] = 255;
        blue[i + 3] = 255;
    }
    REQUIRE(device.upload_texture(*tex, blue).has_value());

    yr::player::PlayerHudOverlay hud;
    auto init = hud.initialize(device);
    if (!init) {
        SKIP("HUD overlay unavailable (shaders?): " << init.error().message);
    }
    hud.apply_commands(std::vector{ScriptHudCommand{.id = "t",
                                                    .text = "HUD",
                                                    .x = 4.0f,
                                                    .y = 4.0f,
                                                    .size = 40.0f,
                                                    .color = {1, 1, 1, 1}}});
    REQUIRE(hud.render(device, *tex, yr::rhi::Format::RGBA8_UNORM, kW, kH).has_value());
    device.wait_idle();

    auto px = device.readback_texture(*tex);
    REQUIRE(px.has_value());
    auto at = [&](yr::u32 x, yr::u32 y) { return &(*px)[(static_cast<std::size_t>(y) * kW + x) * 4u]; };
    // Far corner is untouched blue (proves LoadOp::Load, not clear).
    CHECK(at(kW - 2, kH - 2)[2] == 255);
    CHECK(at(kW - 2, kH - 2)[0] == 0);
    // Some text pixel became non-blue (white text raises R).
    bool drew = false;
    for (yr::u32 y = 0; y < kH && !drew; ++y)
        for (yr::u32 x = 0; x < kW && !drew; ++x) drew = at(x, y)[0] > 100;
    CHECK(drew);
    CHECK(device.validation_error_count() == 0u);

    hud.destroy(device);
    device.destroy_texture(*tex);
}

TEST_CASE("PlayerHud: initialize/render/destroy preserve the host ImGui context",
          "[player][hud][gpu]") {
    auto device_res = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    yr::rhi::IRhiDevice& device = **device_res;

    ImGuiContext* host = ImGui::CreateContext();
    REQUIRE(host != nullptr);
    CHECK(ImGui::GetCurrentContext() == host);

    auto tex = device.create_texture({.width = 64,
                                      .height = 32,
                                      .format = yr::rhi::Format::RGBA8_UNORM,
                                      .render_target = true,
                                      .debug_name = "hud_ctx_target"});
    REQUIRE(tex.has_value());

    {
        yr::player::PlayerHudOverlay hud;
        auto init = hud.initialize(device);
        if (!init) {
            ImGui::DestroyContext(host);
            SKIP("HUD overlay unavailable (shaders?): " << init.error().message);
        }
        CHECK(ImGui::GetCurrentContext() == host);

        hud.apply_commands(std::vector{text_cmd("a", "A")});
        REQUIRE(hud.render(device, *tex, yr::rhi::Format::RGBA8_UNORM, 64, 32).has_value());
        CHECK(ImGui::GetCurrentContext() == host);

        hud.destroy(device);
        CHECK(ImGui::GetCurrentContext() == host);
    }
    device.wait_idle();
    device.destroy_texture(*tex);

    // Host context is still usable and untouched by the HUD's fonts/frames.
    ImGui::GetIO().DisplaySize = ImVec2(64, 32);
    CHECK(ImGui::GetCurrentContext() == host);
    ImGui::DestroyContext(host);

    // With no host context the HUD must not leave a dangling current context behind.
    {
        yr::player::PlayerHudOverlay hud;
        REQUIRE(hud.initialize(device).has_value());
        CHECK(ImGui::GetCurrentContext() == nullptr);
        hud.destroy(device);
        CHECK(ImGui::GetCurrentContext() == nullptr);
    }
}

// ECR-12: symbols must resolve to real glyphs, not the '?' fallback.
TEST_CASE("PlayerHud: star and rock symbols are not drawn as the fallback glyph",
          "[player][hud][gpu][font]") {
    if (!std::filesystem::exists("C:/Windows/Fonts/seguisym.ttf")) {
        SKIP("seguisym.ttf is not installed.");
    }
    auto device_res = yr::rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!device_res) {
        SKIP("Headless Vulkan unavailable: " << device_res.error().message);
    }
    yr::rhi::IRhiDevice& device = **device_res;
    auto tex = device.create_texture({.width = 64,
                                      .height = 64,
                                      .format = yr::rhi::Format::RGBA8_UNORM,
                                      .render_target = true,
                                      .debug_name = "hud_glyph_target"});
    REQUIRE(tex.has_value());
    yr::player::PlayerHudOverlay hud;
    auto init = hud.initialize(device);
    if (!init) {
        SKIP("HUD overlay unavailable (shaders?): " << init.error().message);
    }

    const std::vector<yr::u8> black(64u * 64u * 4u, 0);
    auto draw = [&](const char* text) {
        REQUIRE(device.upload_texture(*tex, black).has_value());
        hud.apply_commands(std::vector{ScriptHudCommand{
            .id = "g", .text = text, .x = 4.0f, .y = 4.0f, .size = 40.0f, .color = {1, 1, 1, 1}}});
        REQUIRE(hud.render(device, *tex, yr::rhi::Format::RGBA8_UNORM, 64, 64).has_value());
        device.wait_idle();
        auto px = device.readback_texture(*tex);
        REQUIRE(px.has_value());
        return *px;
    };

    const auto fallback = draw("\xEE\x80\x80"); // U+E000 (private use): no font provides it.
    REQUIRE((fallback == draw("\xEE\x80\x81"))); // another private-use code point, same fallback
    REQUIRE((fallback != black));
    // Double parentheses: Catch2 must not try to stringify the pixel buffers.
    const auto star = draw("\xE2\x98\x85"); // U+2605 black star
    CHECK((star != fallback));
    CHECK((star != black));
    // U+1FAA8 rock: from a system font where one has it, else the HUD's own painted glyph.
    const auto rock = draw("\xF0\x9F\xAA\xA8");
    CHECK((rock != fallback));
    CHECK((rock != black));
    std::size_t opaque_texels = 0;
    for (std::size_t i = 0; i < rock.size(); i += 4) {
        opaque_texels += rock[i + 1] > 60 ? 1u : 0u;
    }
    CHECK(opaque_texels > 200u); // a solid picture at size 40, not a stray outline
    CHECK(device.validation_error_count() == 0u);

    hud.destroy(device);
    device.destroy_texture(*tex);
}
