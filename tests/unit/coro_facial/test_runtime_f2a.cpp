// Item 221 (Phase F2-a): runtime MCP facial.* / coro.* without a GPU: path guard, offline lipsync
// bake from a WAV, the dialogue cutscene coroutine driven by sim steps, cancel and the tick bench.

#include <catch2/catch_test_macros.hpp>

#ifdef YR_F2A_HAS_RUNTIME
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

std::string call(yr::ai_bridge::IMcpToolRegistry& reg, std::string_view tool, std::string_view args) {
    auto r = reg.invoke(tool, args);
    return r ? *r : std::string("ERROR: ") + r.error().message;
}

void write_wav(const fs::path& p, const std::vector<float>& pcm, uint32_t sr) {
    std::ofstream o(p, std::ios::binary);
    const auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = static_cast<uint32_t>(pcm.size() * 2);
    o.write("RIFF", 4);
    u32(36 + bytes);
    o.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(sr);
    u32(sr * 2);
    u16(2);
    u16(16);
    o.write("data", 4);
    u32(bytes);
    for (const float v : pcm) u16(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f))));
}

} // namespace

TEST_CASE("runtime facial / coro MCP tools without a GPU", "[facial][coro][runtime]") {
    const fs::path dir = fs::temp_directory_path() / ("yr_f2a_rt_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    std::ofstream(dir / "s.yun.scene.json") << R"({"version":"1.0","entities":[{"id":"actor","components":{"Transform":{}}}]})";
    // "mˈɑ sˈɑ": silence, nasal murmur, vowel, pause, noise, vowel, silence (24 kHz PCM16).
    std::vector<float> pcm;
    uint32_t rng = 1;
    const auto seg = [&](float secs, float amp, float f0, float noise_amp) {
        for (int i = 0; i < static_cast<int>(secs * 24000.0f); ++i) {
            const float t = static_cast<float>(pcm.size()) / 24000.0f;
            float v = 0.0f;
            for (int h = 1; h <= 6; ++h) v += std::sin(2.0f * std::numbers::pi_v<float> * f0 * static_cast<float>(h) * t) / static_cast<float>(h);
            rng = rng * 1664525u + 1013904223u;
            pcm.push_back(amp * v + noise_amp * (static_cast<float>(rng >> 8) / static_cast<float>(1u << 23) - 1.0f));
        }
    };
    seg(0.15f, 0.0f, 0.0f, 0.0f);
    seg(0.10f, 0.025f, 120.0f, 0.0f);
    seg(0.25f, 0.4f, 120.0f, 0.0f);
    seg(0.15f, 0.0f, 0.0f, 0.0f);
    seg(0.14f, 0.0f, 0.0f, 0.12f);
    seg(0.25f, 0.4f, 130.0f, 0.0f);
    seg(0.20f, 0.0f, 0.0f, 0.0f);
    write_wav(dir / "line.wav", pcm, 24000);

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_audio = false, .enable_hot_reload = false}).has_value());
    REQUIRE(rt.load_scene_file(dir / "s.yun.scene.json").has_value());
    auto& reg = rt.mcp_registry();

    CHECK(call(reg, "facial.status", "{}").find(R"("active":false)") != std::string::npos);
    CHECK(call(reg, "coro.status", "{}").find(R"("active":false)") != std::string::npos);
    // No characters in the scene: play fails, nothing gets created.
    CHECK(call(reg, "facial.set", R"({"emotion":"joy"})").starts_with("ERROR"));
    // Paths stay inside the scene folder / working directory.
    CHECK(call(reg, "facial.bake_lipsync", R"({"wav":"line.wav","phonemes":"mˈɑ","output_path":"C:/Windows/x.yfacial.json"})")
              .starts_with("ERROR"));

    const std::string bake = call(reg, "facial.bake_lipsync",
                                  R"({"wav":"line.wav","phonemes":"mˈɑ, sˈɑ.","output_path":"line.yfacial.json","emotion":"joy","emotion_strength":0.5})");
    INFO(bake);
    REQUIRE(bake.find(R"("phonemes":4)") != std::string::npos);
    auto clip = yr::facial::load_clip(dir / "line.yfacial.json");
    REQUIRE(clip);
    CHECK(clip->audio == "line.wav");
    CHECK(clip->duration_s > 1.1f);

    // Dialogue cutscene: delay 0.2 s, two lines (no character: each line ends at once), hold 0.1 s.
    const std::string demo = call(reg, "coro.demo",
                                  R"({"name":"intro","entity":"actor","delay_s":0.2,"lines":[{"clip":"line.yfacial.json","hold_s":0.1},{"clip":"missing.yfacial.json"}]})");
    INFO(demo);
    REQUIRE(demo.find(R"("name":"intro")") != std::string::npos);
    REQUIRE(rt.step_simulation(60, 1.0f / 60.0f, 1).has_value());
    const std::string st = call(reg, "coro.status", "{}");
    INFO(st);
    CHECK(st.find("line 0 play") != std::string::npos);
    CHECK(st.find("line 1 load failed") != std::string::npos);
    CHECK(st.find(R"("text":"end")") != std::string::npos);
    CHECK(st.find(R"("processes":[])") != std::string::npos);

    // A cutscene cancelled mid-wait unwinds (RAII guard logs it) and leaves no process.
    REQUIRE(call(reg, "coro.demo", R"({"name":"long","delay_s":30,"lines":[{"clip":"line.yfacial.json"}]})").find("long") != std::string::npos);
    REQUIRE(rt.step_simulation(5, 1.0f / 60.0f, 1).has_value());
    const std::string c = call(reg, "coro.cancel", R"({"name":"long"})");
    INFO(c);
    CHECK(c.find("unwound (cancelled)") != std::string::npos);
    CHECK(c.find(R"("processes":[])") != std::string::npos);

    const std::string bench = call(reg, "coro.bench", R"({"count":1000,"frames":60})");
    INFO(bench);
    CHECK(bench.find(R"("count":1000)") != std::string::npos);
    std::printf("F2AMETRIC coro_bench_mcp %s\n", bench.c_str());

    std::error_code ec;
    fs::remove_all(dir, ec);
}
#endif
