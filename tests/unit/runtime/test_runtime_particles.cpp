// ParticleEmitter reaches the final image: composited onto hdr_lit after sky/fog and before TAA,
// depth-tested against the opaque scene. Frames without an enabled emitter stay bit-identical.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_particles_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 96;

// Camera looks down -Z at a floor and a wall on the right. "Open" floats in free view on the
// left; "Hidden" sits right behind the wall. Speed/gravity 0 keep the sprites where they spawn.
std::string scene_json(std::string_view emitters) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 30000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [20, 0.2, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [2.5, 1.5, 0], "scale": [3, 3, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    s += emitters;
    s += "\n] }";
    return s;
}

std::string emitter(std::string_view id, std::string_view pos, bool enabled) {
    return std::string(R"(,
    { "id": ")") + std::string(id) + R"(", "components": { "Transform": { "position": )" + std::string(pos) +
           R"( }, "ParticleEmitter": { "rate_per_sec": 200.0, "lifetime_sec": 1.0, "start_speed": 0.0,
        "start_size": 0.3, "start_color": [8.0, 4.0, 1.0, 1.0], "gravity": [0, 0, 0],
        "enabled": )" + (enabled ? "true" : "false") + " } } }";
}

const std::string kOpenPos = "[-1.5, 1.5, 0]";
const std::string kHiddenPos = "[2.5, 1.5, -1.5]";

std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view emitters) {
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    const std::string text = scene_json(emitters);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return path;
}

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene) {
        ok = rt.initialize({.headless = true,
                            .enable_validation = true,
                            .enable_rhi = true,
                            .enable_physics = false,
                            .enable_audio = false,
                            .enable_animation = false,
                            .enable_scripts = false,
                            .enable_rt_gi = false,
                            .enable_particles = true,
                            .width = kW,
                            .height = kH})
                 .has_value();
        if (ok) {
            REQUIRE(rt.load_scene_file(scene).has_value());
        }
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            REQUIRE(rt.render_frame().has_value());
        }
    }
    std::vector<yr::u8> read(std::string_view aov) {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture(aov));
        REQUIRE(rb.has_value());
        return *rb;
    }
    bool ran_particle_pass() const {
        return std::ranges::any_of(rt.last_pass_reports(),
                                   [](const auto& p) { return p.pass_name.starts_with("particle_"); });
    }
};

/// Renders `n` frames and returns final_ldr (RGBA8), or empty when Vulkan is unavailable.
std::vector<yr::u8> render_ldr(const std::filesystem::path& scene, int n) {
    Session s(scene);
    if (!s.ok) return {};
    s.frames(n);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    return s.read("lit");
}

struct DiffStats {
    int max = 0;
    long long left = 0;
    long long right = 0;
};

DiffStats diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    DiffStats d;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i % 4u == 3u) continue;
        const int v = std::abs(int(a[i]) - int(b[i]));
        d.max = std::max(d.max, v);
        ((i / 4u) % kW < kW / 2u ? d.left : d.right) += v;
    }
    return d;
}

constexpr int kFrames = 6;

} // namespace

TEST_CASE("Runtime particles: a visible emitter changes the final image, no enabled emitter is bit-identical",
          "[runtime][particles][gpu]") {
    TempDirGuard tmp;
    const auto base_scene = write_scene(tmp.dir, "base", "");
    const auto base = render_ldr(base_scene, kFrames);
    if (base.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }

    SECTION("disabled emitter: no particle pass, final image byte-identical to the scene without one") {
        Session s(write_scene(tmp.dir, "off", emitter("Open", kOpenPos, false)));
        s.frames(kFrames);
        CHECK_FALSE(s.ran_particle_pass());
        CHECK(s.read("lit") == base);
    }

    SECTION("enabled emitter in free view: the image changes where the emitter is") {
        Session s(write_scene(tmp.dir, "on", emitter("Open", kOpenPos, true)));
        s.frames(kFrames);
        CHECK(s.ran_particle_pass());
        CHECK(s.rt.last_frame_stats().alive_particles > 0u);
        const DiffStats d = diff(s.read("lit"), base);
        CHECK(d.max > 32);
        CHECK(d.left > 4 * d.right); // the emitter is on the left half
    }

    SECTION("emitter fully behind the wall: depth test hides it, final image byte-identical") {
        Session s(write_scene(tmp.dir, "hidden", emitter("Hidden", kHiddenPos, true)));
        s.frames(kFrames);
        CHECK(s.ran_particle_pass());
        CHECK(s.read("lit") == base);
    }
}

TEST_CASE("Runtime particles: turning an emitter off leaves no TAA trail", "[runtime][particles][taa][gpu]") {
    TempDirGuard tmp;
    constexpr int kOn = 8;
    constexpr int kAfter = 32;
    const auto base = render_ldr(write_scene(tmp.dir, "base", ""), kOn + kAfter);
    if (base.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    Session s(write_scene(tmp.dir, "toggle", emitter("Open", kOpenPos, true)));
    REQUIRE(s.ok);
    s.frames(kOn);
    CHECK(diff(s.read("lit"), base).max > 32);

    auto e = s.rt.world().raw().lookup("Open");
    REQUIRE(e.is_valid());
    yr::ecs::ParticleEmitter pe = e.get<yr::ecs::ParticleEmitter>();
    pe.enabled = false;
    e.set<yr::ecs::ParticleEmitter>(pe);
    // TAA neighborhood clamping drops the sprite at once; what history keeps decays (~12 -> 1).
    s.frames(1);
    CHECK(diff(s.read("lit"), render_ldr(write_scene(tmp.dir, "base1", ""), kOn + 1)).max <= 16);
    s.frames(kAfter - 1);
    CHECK_FALSE(s.ran_particle_pass()); // pass reports lag one frame
    const DiffStats d = diff(s.read("lit"), base);
    INFO("max channel diff " << kAfter << " frames after turning the emitter off: " << d.max);
    CHECK(d.max <= 2);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime particles: re-lit emitters and scene changes start from an empty pool",
          "[runtime][particles][gpu]") {
    TempDirGuard tmp;
    constexpr int kOn = 4;
    constexpr int kOff = 32;
    const auto base_scene = write_scene(tmp.dir, "base", "");
    if (render_ldr(base_scene, 1).empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }

    SECTION("off, moved behind the wall, on again: the frozen sprites on the left do not come back") {
        Session s(write_scene(tmp.dir, "relit", emitter("Open", kOpenPos, true)));
        REQUIRE(s.ok);
        s.frames(kOn);
        auto e = s.rt.world().raw().lookup("Open");
        REQUIRE(e.is_valid());
        yr::ecs::ParticleEmitter pe = e.get<yr::ecs::ParticleEmitter>();
        pe.enabled = false;
        e.set<yr::ecs::ParticleEmitter>(pe);
        s.frames(kOff); // TAA history of the sprites decays
        yr::ecs::Transform tr = e.get<yr::ecs::Transform>();
        tr.position = {2.5f, 1.5f, -1.5f}; // behind the wall: new sprites are depth-hidden
        e.set<yr::ecs::Transform>(tr);
        pe.enabled = true;
        e.set<yr::ecs::ParticleEmitter>(pe);
        s.frames(1);
        const DiffStats d = diff(s.read("lit"), render_ldr(base_scene, kOn + kOff + 1));
        INFO("max channel diff after re-lighting behind the wall: " << d.max);
        CHECK(d.max <= 2);
    }

    SECTION("scene change: particles of the previous scene do not carry over") {
        Session s(write_scene(tmp.dir, "a", emitter("Open", kOpenPos, true)));
        REQUIRE(s.ok);
        s.frames(kOn);
        // The next scene keeps an emitter running (hidden), so only a reset clears the pool.
        REQUIRE(s.rt.load_scene_file(write_scene(tmp.dir, "b", emitter("Hidden", kHiddenPos, true))).has_value());
        s.frames(kOff); // < lifetime 1 s: unreset sprites would still be alive on the left
        const DiffStats d = diff(s.read("lit"), render_ldr(base_scene, kOn + kOff));
        INFO("max channel diff after the scene change: " << d.max);
        CHECK(d.max <= 2);
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    }
}

TEST_CASE("Runtime particles: a parented emitter spawns at its world position", "[runtime][particles][gpu]") {
    TempDirGuard tmp;
    const auto base = render_ldr(write_scene(tmp.dir, "base", ""), kFrames);
    if (base.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    // Local position 0 under a parent on the left: the local origin would sit mid-screen.
    const std::string parented = std::string(R"(,
    { "id": "Holder", "components": { "Transform": { "position": )") + kOpenPos + R"( } } })" +
                                 R"(,
    { "id": "Child", "parent": "Holder", "components": { "Transform": { "position": [0, 0, 0] },
        "ParticleEmitter": { "rate_per_sec": 200.0, "lifetime_sec": 1.0, "start_speed": 0.0,
        "start_size": 0.3, "start_color": [8.0, 4.0, 1.0, 1.0], "gravity": [0, 0, 0], "enabled": true } } })";
    Session s(write_scene(tmp.dir, "parented", parented));
    REQUIRE(s.ok);
    s.frames(kFrames);
    const DiffStats d = diff(s.read("lit"), base);
    INFO("left " << d.left << " right " << d.right);
    CHECK(d.max > 32);
    CHECK(d.left > 4 * d.right);
}
