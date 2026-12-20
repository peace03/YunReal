// Item 175: audio.* MCP tools (procedural presets, add sound, listener options, offline preview).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

struct Rig {
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();
    fs::path dir;
    Rig() {
        dir = fs::temp_directory_path() /
              ("yr_audio175_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        REQUIRE(yr::ecs::load_scene_json(world, R"({ "version": "1.0", "entities": [
          { "id": "Cam", "components": { "Transform": { "position": [0, 1.6, 0] }, "AudioListener": {} } } ] })")
                    .has_value());
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.allowed_path_roots = {dir};
        hooks.active_scene_dir = [d = dir] { return d; };
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Rig() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    yr::Result<std::string> call(const char* tool, const std::string& args = "{}") {
        return registry->invoke(tool, args);
    }
};

} // namespace

TEST_CASE("175 audio MCP tools add WAV-free procedural sounds and listener options", "[ai_bridge][audio][175]") {
    Rig rig;
    const auto list = rig.call("audio.list_procedural_presets");
    REQUIRE(list.has_value());
    const auto presets = parse(*list)["presets"].get_array();
    CHECK(presets.size() == 8); // + impact (item 194), steam (item 195)

    const auto fall = rig.call("audio.add_procedural_sound",
                               R"({"preset":"waterfall","name":"Falls","position":[4,2,-10],"params":{"drop":25}})");
    REQUIRE(fall.has_value());
    const auto fd = parse(*fall);
    CHECK(fd["clip"].get_string() == "proc:waterfall?drop=25");
    CHECK(fd["component"].get_string() == "AudioSource");
    CHECK(fd["engine_driven"].get_array().size() == 2); // lip_speed, width follow the Waterfall component
    const flecs::entity falls = rig.world.raw().lookup("Falls");
    REQUIRE(falls.is_valid());
    CHECK(falls.get<yr::ecs::AudioSource>().clip == "proc:waterfall?drop=25");
    CHECK(falls.get<yr::ecs::Transform>().position[2] == -10.0f);

    const auto bed = rig.call("audio.add_procedural_sound", R"({"preset":"rain","bed":true,"volume":0.6})");
    REQUIRE(bed.has_value());
    CHECK(rig.world.raw().lookup("proc_rain").get<yr::ecs::AmbientLayer>().clip == "proc:rain");
    CHECK_FALSE(rig.call("audio.add_procedural_sound", R"({"preset":"thunder"})").has_value());
    CHECK_FALSE(rig.call("audio.add_procedural_sound", R"({"preset":"wind","params":{"bogus":1}})").has_value());

    const auto cfg = rig.call("audio.configure_listener", R"({"acoustics":true,"binaural":true,"acoustic_rays":99})");
    REQUIRE(cfg.has_value());
    const auto cam = rig.world.raw().lookup("Cam").get<yr::ecs::AudioListener>();
    CHECK(cam.acoustics);
    CHECK(cam.binaural);
    CHECK_FALSE(cam.async_pipeline);
    CHECK(cam.acoustic_rays == 64);

    // The scene keeps everything (codec round trip).
    const auto saved = yr::ecs::save_scene_json(rig.world);
    REQUIRE(saved.has_value());
    CHECK(saved->find("proc:waterfall?drop=25") != std::string::npos);
    const auto doc = yr::ecs::parse_scene_document(*saved);
    REQUIRE(doc.has_value());
    bool binaural_saved = false;
    for (const auto& e : doc->entities) {
        if (e.components && e.components->audio_listener) binaural_saved = e.components->audio_listener->binaural;
    }
    CHECK(binaural_saved);

    const auto prev = rig.call("audio.preview_procedural",
                               R"({"clip":"proc:wind?strength=2","seconds":1.0,"output_path":"previews/wind.wav"})");
    REQUIRE(prev.has_value());
    const auto pd = parse(*prev);
    CHECK(pd["rms"].get_number() > 0.01);
    CHECK(pd["spectral_centroid_hz"].get_number() > 50.0);
    CHECK(fs::file_size(rig.dir / "previews" / "wind.wav") == 44 + 48000 * 2 * 2);
    CHECK_FALSE(rig.call("audio.preview_procedural", R"({"clip":"wind","output_path":"../escape.wav"})").has_value());
}
