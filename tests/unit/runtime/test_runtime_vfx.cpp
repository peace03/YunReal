// AI VFX P2: VfxEffect recipes reach the final image (composited onto hdr_lit before TAA, tested
// against the scene depth). Scenes without an enabled VfxEffect run no VFX pass and stay
// bit-identical, also next to legacy ParticleEmitters.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_vfx_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 96;
constexpr int kFrames = 6;

// Same layout as test_runtime_particles: camera down -Z, floor, wall on the right.
std::string scene_json(std::string_view extra) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 30, 0] },
        "DirectionalLight": { "intensity_lux": 30000.0, "cast_shadows": true } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [20, 0.2, 20] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [2.5, 1.5, 0], "scale": [3, 3, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    s += extra;
    s += "\n] }";
    return s;
}

// Static glowing ball (additive) inside lit smoke (alpha): both blend paths, sun + IBL lighting.
constexpr std::string_view kRecipe = R"({ "version": "0", "name": "test_ball", "seed": 7,
  "bounds": { "min": [-0.6, -0.6, -0.6], "max": [0.6, 0.6, 0.6] },
  "layers": [
    { "name": "smoke", "renderer": "sprite", "count": 96, "lifetime_sec": 1.0, "lit": 1.0,
      "emitter": { "shape": "sphere", "radius": 0.4, "speed": [0, 0] },
      "size": [0.35, 0.35], "color_start": [0.6, 0.6, 0.6, 0.6], "color_end": [0.6, 0.6, 0.6, 0.6] },
    { "name": "glow", "renderer": "sprite", "count": 64, "lifetime_sec": 1.0, "blend": "additive",
      "emitter": { "shape": "sphere", "radius": 0.25, "speed": [0, 0] },
      "size": [0.3, 0.3], "color_start": [8, 4, 1, 1], "color_end": [8, 4, 1, 1] }
  ] })";

std::string vfx(std::string_view id, std::string_view pos, bool enabled) {
    return std::string(R"(,
    { "id": ")") + std::string(id) + R"(", "components": { "Transform": { "position": )" + std::string(pos) +
           R"( }, "VfxEffect": { "recipe": "ball.yun.vfx.json", "tier": "high", "enabled": )" +
           (enabled ? "true" : "false") + " } } }";
}

std::string emitter(std::string_view pos) {
    return std::string(R"(,
    { "id": "Legacy", "components": { "Transform": { "position": )") + std::string(pos) +
           R"( }, "ParticleEmitter": { "rate_per_sec": 200.0, "lifetime_sec": 1.0, "start_speed": 0.0,
        "start_size": 0.3, "start_color": [8.0, 4.0, 1.0, 1.0], "gravity": [0, 0, 0], "enabled": true } } })";
}

const std::string kOpenPos = "[-1.5, 1.5, 0]";
const std::string kHiddenPos = "[2.5, 1.5, -1.5]";

void write_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view extra) {
    write_file(dir / "ball.yun.vfx.json", kRecipe);
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    write_file(path, scene_json(extra));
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
    std::vector<yr::u8> read() {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        return *rb;
    }
    bool ran_pass(std::string_view prefix) const {
        return std::ranges::any_of(rt.last_pass_reports(), [&](const auto& p) { return p.pass_name.starts_with(prefix); });
    }
};

std::vector<yr::u8> render_ldr(const std::filesystem::path& scene, int n) {
    Session s(scene);
    if (!s.ok) return {};
    s.frames(n);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    return s.read();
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

} // namespace

TEST_CASE("Runtime VFX: a visible VfxEffect changes the final image, none or disabled is bit-identical",
          "[runtime][vfx][gpu]") {
    TempDirGuard tmp;
    const auto base = render_ldr(write_scene(tmp.dir, "base", ""), kFrames);
    if (base.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }

    SECTION("disabled VfxEffect: no VFX pass, final image byte-identical to the scene without one") {
        Session s(write_scene(tmp.dir, "off", vfx("Fx", kOpenPos, false)));
        s.frames(kFrames);
        CHECK_FALSE(s.ran_pass("vfx_effects_"));
        CHECK(s.read() == base);
        const auto e = s.rt.world().raw().lookup("Fx");
        REQUIRE(e.is_valid());
        CHECK(e.get<yr::ecs::VfxEffect>().recipe == "ball.yun.vfx.json");
    }

    SECTION("enabled in free view: the image changes where the effect is") {
        Session s(write_scene(tmp.dir, "on", vfx("Fx", kOpenPos, true)));
        s.frames(kFrames);
        CHECK(s.ran_pass("vfx_effects_simulate"));
        CHECK(s.ran_pass("vfx_effects_draw"));
        const DiffStats d = diff(s.read(), base);
        INFO("max " << d.max << " left " << d.left << " right " << d.right);
        CHECK(d.max > 32);
        CHECK(d.left > 4 * d.right);
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
    }

    SECTION("effect fully behind the wall: the scene depth hides it, final image byte-identical") {
        Session s(write_scene(tmp.dir, "hidden", vfx("Fx", kHiddenPos, true)));
        s.frames(kFrames);
        CHECK(s.ran_pass("vfx_effects_draw"));
        CHECK(s.read() == base);
    }
}

TEST_CASE("Runtime VFX: a legacy ParticleEmitter scene is bit-identical with a disabled VfxEffect",
          "[runtime][vfx][particles][gpu]") {
    TempDirGuard tmp;
    const auto legacy = render_ldr(write_scene(tmp.dir, "legacy", emitter(kOpenPos)), kFrames);
    if (legacy.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    Session s(write_scene(tmp.dir, "legacy_fx", emitter(kOpenPos) + vfx("Fx", kHiddenPos, false)));
    s.frames(kFrames);
    CHECK(s.ran_pass("particle_"));
    CHECK_FALSE(s.ran_pass("vfx_effects_"));
    CHECK(s.read() == legacy);
}

namespace {

struct UnrelatedTag {};

std::string vfx2(std::string_view id, std::string_view pos) { return vfx(id, pos, true); }

// Dark tinted glass pane (transparent forward): what is behind it is mostly absorbed.
constexpr std::string_view kDarkGlass = R"({ "shader": "pbr_deferred",
    "scalars": { "roughness": 0.05, "metallic": 0.0, "transmission": 1.0, "ior": 1.0, "absorption_distance": 0.02 },
    "vectors": { "base_color": [0.05, 0.05, 0.05, 1.0] } })";

std::string pane(std::string_view pos) {
    return std::string(R"(,
    { "id": "Pane", "components": { "Transform": { "position": )") + std::string(pos) +
           R"(, "scale": [1.4, 1.0, 0.05] }, "MeshRenderer": { "mesh": "procedural://cube", "material": "glass.yun.mat.json", "visible": true } } })";
}

std::string water() {
    return R"(,
    { "id": "Sea", "components": { "WaterSurface": { "visible": true, "sea_level_y": 0.05, "wave_height_m": 0.2 } } })";
}

std::filesystem::path write_glass_scene(const std::filesystem::path& dir, std::string_view name, std::string_view extra) {
    write_file(dir / "glass.yun.mat.json", kDarkGlass);
    return write_scene(dir, name, extra);
}

} // namespace

TEST_CASE("Runtime VFX: ECS iteration order neither restarts effects nor changes the image",
          "[runtime][vfx][gpu]") {
    TempDirGuard tmp;
    const auto scene = write_scene(tmp.dir, "two", vfx2("FxA", kOpenPos) + vfx2("FxB", "[-0.5, 1.0, 1.0]"));
    const auto ref = render_ldr(scene, kFrames);
    if (ref.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    Session s(scene);
    REQUIRE(s.ok);
    s.frames(kFrames / 2);
    // Moves FxA to another archetype table: flecs now visits FxB first.
    auto a = s.rt.world().raw().lookup("FxA");
    REQUIRE(a.is_valid());
    a.add<UnrelatedTag>();
    s.frames(kFrames - kFrames / 2);
    CHECK(s.read() == ref);
}

TEST_CASE("Runtime VFX: all effects off then on restarts them; a non-finite position is skipped",
          "[runtime][vfx][gpu]") {
    TempDirGuard tmp;
    constexpr int kOn = 4;
    constexpr int kOff = 32; // TAA history of the old sprites decays
    const auto scene = write_scene(tmp.dir, "fx", vfx("Fx", kOpenPos, true));
    if (render_ldr(write_scene(tmp.dir, "base", ""), 1).empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto toggle = [](Session& s, bool on) {
        auto e = s.rt.world().raw().lookup("Fx");
        REQUIRE(e.is_valid());
        yr::ecs::VfxEffect fx = e.get<yr::ecs::VfxEffect>();
        fx.enabled = on;
        e.set<yr::ecs::VfxEffect>(fx);
    };
    // Reference: off from the start, then on. Under test: on, off, on again.
    Session ref(scene);
    REQUIRE(ref.ok);
    toggle(ref, false);
    ref.frames(kOn + kOff);
    toggle(ref, true);
    ref.frames(kFrames);
    Session s(scene);
    REQUIRE(s.ok);
    s.frames(kOn);
    toggle(s, false);
    s.frames(kOff);
    CHECK_FALSE(s.ran_pass("vfx_effects_"));
    toggle(s, true);
    s.frames(kFrames);
    const DiffStats d = diff(s.read(), ref.read());
    INFO("max channel diff vs a fresh start: " << d.max);
    CHECK(d.max <= 2);

    auto e = s.rt.world().raw().lookup("Fx");
    yr::ecs::Transform tr = e.get<yr::ecs::Transform>();
    tr.position = {std::numeric_limits<yr::f32>::quiet_NaN(), 1.5f, 0.0f};
    e.set<yr::ecs::Transform>(tr);
    s.frames(2); // the effect is skipped, the frame still renders
    CHECK_FALSE(s.ran_pass("vfx_effects_"));
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime VFX: glass and water render bit-identically without an enabled VfxEffect",
          "[runtime][vfx][transparent][water][gpu]") {
    TempDirGuard tmp;
    const std::string glass_water = pane("[-1.5, 1.5, 2.0]") + water();
    Session base(write_glass_scene(tmp.dir, "gw", glass_water));
    if (!base.ok) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    base.frames(kFrames);
    Session off(write_glass_scene(tmp.dir, "gw_off", glass_water + vfx("Fx", kOpenPos, false)));
    off.frames(kFrames);
    const auto names = [](const Session& s) {
        std::vector<std::string> n;
        for (const auto& p : s.rt.last_pass_reports()) n.push_back(p.pass_name);
        return n;
    };
    CHECK(names(off) == names(base));
    CHECK_FALSE(off.ran_pass("late_transparent"));
    CHECK(off.read() == base.read());
}

TEST_CASE("Runtime VFX: effects and glass composite in object order", "[runtime][vfx][transparent][gpu]") {
    TempDirGuard tmp;
    // Below the horizon (floor behind): the sky pass replaces far-depth pixels, glass included.
    const std::string fx_pos = "[-1.5, 0.6, 0]";
    // Glass between the camera and the effect: the dark pane must absorb the effect (drawn after it).
    const auto front_pane = render_ldr(write_glass_scene(tmp.dir, "p1", pane("[-1.5, 0.6, 2.0]")), kFrames);
    if (front_pane.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto behind = render_ldr(write_glass_scene(tmp.dir, "p1fx", pane("[-1.5, 0.6, 2.0]") + vfx("Fx", fx_pos, true)), kFrames);
    // Glass behind the effect: the effect draws over it.
    const auto back_pane = render_ldr(write_glass_scene(tmp.dir, "p2", pane("[-1.5, 0.6, -1.5]")), kFrames);
    const auto in_front = render_ldr(write_glass_scene(tmp.dir, "p2fx", pane("[-1.5, 0.6, -1.5]") + vfx("Fx", fx_pos, true)), kFrames);
    const DiffStats hidden = diff(behind, front_pane);
    const DiffStats shown = diff(in_front, back_pane);
    INFO("effect behind dark glass: max " << hidden.max << ", effect in front of it: max " << shown.max);
    CHECK(shown.max > 32);
    CHECK(hidden.max * 4 < shown.max);
}

TEST_CASE("Runtime VFX: with an effect on, glass takes the late path whatever its distance",
          "[runtime][vfx][transparent][gpu]") {
    TempDirGuard tmp;
    // Pane against the sky, farther than the effect (off to the right): the early path loses it to
    // the sky pass, the late path keeps it. A per-frame distance split used to pick the early one.
    const std::string fx = vfx("Fx", "[0.5, 0.6, 3.0]", true);
    const auto without = render_ldr(write_glass_scene(tmp.dir, "fx", fx), kFrames);
    if (without.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto with = render_ldr(write_glass_scene(tmp.dir, "fxp", fx + pane("[-1.5, 1.5, -1.5]")), kFrames);
    const DiffStats d = diff(with, without);
    INFO("far pane against the sky: max " << d.max << ", left sum " << d.left);
    CHECK(d.max > 16);
}

// AI VFX P3: the main runtime runs the same vfx_review.slang kernels, so `emission: "burst"` must
// spawn every slot at once (early frames: far more drawn than continuous emission) and hide dead
// particles until the next burst (late frames: far fewer drawn than continuous emission).
TEST_CASE("Runtime VFX: burst emission spawns together and waits for the next burst", "[runtime][vfx][p3][gpu]") {
    TempDirGuard tmp;
    const auto base_scene = write_scene(tmp.dir, "base", "");
    const auto base6 = render_ldr(base_scene, 6);
    if (base6.empty()) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    const auto base57 = render_ldr(base_scene, 57); // same frame count: TAA history matches
    const auto render = [&](std::string_view emission, int frames) {
        const std::string recipe = std::string(R"({ "version": "0", "name": "burst_test", "seed": 3,
          "bounds": { "min": [-0.6, -0.6, -0.6], "max": [0.6, 0.6, 0.6] },
          "layers": [ { "name": "glow", "renderer": "sprite", "count": 200, "lifetime_sec": 1.0, "lifetime_jitter": 1.0,
            "emission": ")") + std::string(emission) + R"(", "blend": "additive",
            "emitter": { "shape": "sphere", "radius": 0.4, "speed": [0, 0] },
            "size": [0.12, 0.12], "color_start": [8, 4, 1, 1], "color_end": [8, 4, 1, 1] } ] })";
        const std::string name = std::string(emission) + std::to_string(frames);
        const auto scene = write_scene(tmp.dir, name, vfx("Fx", kOpenPos, true));
        write_file(tmp.dir / "ball.yun.vfx.json", recipe); // write_scene wrote the default ball
        Session s(scene);
        s.frames(frames);
        CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
        return diff(s.read(), frames == 6 ? base6 : base57).left;
    };
    // 6 frames = 0.1 s: burst ~ all 200 alive, continuous ~ 10% born.
    const long long burst_early = render("burst", 6);
    const long long cont_early = render("continuous", 6);
    // 57 frames = 0.95 s: burst lives are U(0, 1] s -> ~5% still alive; continuous keeps emitting.
    const long long burst_late = render("burst", 57);
    const long long cont_late = render("continuous", 57);
    INFO("early burst " << burst_early << " continuous " << cont_early << ", late burst " << burst_late << " continuous " << cont_late);
    CHECK(burst_early > 3 * cont_early);
    CHECK(cont_late > 3 * burst_late);
    CHECK(burst_late > 0); // the long-lived few are still drawn
}
