// Phase I-2 (4): automated combat scenario. Verifies hit, invulnerability, hitstop, knockback and
// abilities on the simulation and renders each moment to PNG.
//
//   yr_combat_demo [--out <dir>] [--tables <json>] [--no-render]
//
// Exit code 0 = every check passed (and no Vulkan validation error when rendering).

#include "demo_scene.hpp"

#include "yunreal/combat/camera_feedback.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

using namespace yr;
using namespace yr::combat;

namespace {

constexpr f32 kWallZ = 4.6f;

struct Scenario {
    std::unique_ptr<CombatWorld> world;
    std::vector<ActorHandle> actors;
    runtime::EngineRuntime* rt = nullptr;
    std::filesystem::path out;
    u32 failures = 0;
    u32 captures = 0;

    void check(bool ok, const std::string& what) {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        failures += ok ? 0u : 1u;
    }
    void steps(u32 n) {
        for (u32 i = 0; i < n; ++i) world->step();
    }
    u32 count(EventType type) const {
        u32 n = 0;
        for (u64 i = 0; i < world->event_count(); ++i) n += world->event(i).type == type ? 1u : 0u;
        return n;
    }
    bool step_until(EventType type, u32 before, u32 limit) {
        for (u32 i = 0; i < limit && count(type) == before; ++i) world->step();
        return count(type) > before;
    }
    f32 health(u32 i) const { return world->attribute(actors[i], kHealth); }
    ActivateResult use(u32 i, const char* ability) {
        return world->activate(actors[i], world->tables().ability(ability));
    }
    void shot(const char* name, bool layers = false) {
        if (rt == nullptr) return;
        combat::demo::sync_scene(*rt, *world, actors, layers);
        const std::filesystem::path path = out / (std::string("i2_") + name + ".png");
        const auto r = rt->capture_screenshot(1280, 720, path);
        check(r.has_value(), "capture " + path.filename().string() + (r ? "" : ": " + describe(r.error())));
        ++captures;
    }
};

void run(Scenario& s) {
    CombatWorld& w = *s.world;
    const Tables& t = w.tables();

    // Layers: hurtboxes (green) and movement capsule rings (yellow) are separate shapes.
    s.shot("01_layers", true);

    // Abilities + hit: rally buff, then a light slash.
    s.check(s.use(0, "Rally") == ActivateResult::Activated && w.attribute(s.actors[0], kAttackPower) == 1.5f &&
                w.base_attribute(s.actors[0], kAttackPower) == 1.0f,
            "ability Rally: AttackPower 1.0 -> 1.5 by modifier, base value unchanged");
    s.steps(20);
    s.check(s.use(0, "LightSlash") == ActivateResult::Activated && w.attribute(s.actors[0], kStamina) == 90.0f,
            "ability LightSlash: activated, 10 stamina paid");
    s.check(s.step_until(EventType::Hit, 0, 60), "hit: swept blade reaches the grunt's hurtbox");
    s.check(s.health(1) < 80.0f, "hit: grunt health " + std::to_string(s.health(1)));
    s.check(w.has_tag(s.actors[1], t.tag("State.Stunned")) && w.has_tag(s.actors[1], t.tag_invulnerable),
            "hit: State.Stunned and State.Invulnerable granted (hierarchical tags)");

    // Hitstop: both sides freeze, nothing moves.
    const Vec3 at_hit = w.actor(s.actors[1])->position;
    const u32 stop = w.actor(s.actors[1])->hitstop;
    s.check(stop == 6u && w.actor(s.actors[0])->hitstop == stop, "hitstop: 6 ticks on attacker and victim");
    s.shot("02_hit_hitstop");
    s.steps(stop);
    s.check(glm::length(w.actor(s.actors[1])->position - at_hit) == 0.0f, "hitstop: victim does not move while frozen");

    // Knockback.
    s.steps(14);
    const f32 pushed = w.actor(s.actors[1])->position.z - at_hit.z;
    s.check(pushed > 0.4f, "knockback: grunt pushed " + std::to_string(pushed) + " m away from the attacker");
    s.shot("03_knockback");

    // Invulnerability: the hit-reaction i-frames ignore a second slash; a dodge avoids the grunt's.
    s.steps(90);
    w.apply_effect(s.actors[1], t.effect("HitIFrames"));
    const f32 before = s.health(1);
    const u32 evaded = s.count(EventType::Evaded);
    const u32 hits = s.count(EventType::Hit);
    // Walk back into range.
    w.set_move(s.actors[1], {0.0f, 0.0f, -1.0f});
    for (u32 i = 0; i < 120 && w.actor(s.actors[1])->position.z > 1.35f; ++i) {
        w.apply_effect(s.actors[1], t.effect("HitIFrames"));
        w.step();
    }
    w.set_move(s.actors[1], Vec3(0.0f));
    w.apply_effect(s.actors[1], t.effect("HitIFrames"));
    s.use(0, "LightSlash");
    s.check(s.step_until(EventType::Evaded, evaded, 30), "invulnerability: the swing reaches the hurtbox but is evaded");
    s.shot("04_iframes");
    s.check(s.health(1) == before && s.count(EventType::Hit) == hits, "invulnerability: no damage during i-frames");

    s.steps(90);
    const f32 hero_hp = s.health(0);
    w.set_yaw(s.actors[0], 180.0f); // dodge backwards, away from the grunt
    s.check(s.use(1, "LightSlash") == ActivateResult::Activated, "grunt attacks");
    s.steps(4);
    s.check(s.use(0, "Dodge") == ActivateResult::Activated, "ability Dodge: dash with i-frames");
    s.steps(30);
    w.set_yaw(s.actors[0], 0.0f);
    s.check(s.health(0) == hero_hp, "dodge: hero takes no damage");

    // Heavy slash: cancel window, big knockback into the wall (no tunneling).
    s.steps(60);
    w.set_move(s.actors[0], {0.0f, 0.0f, 1.0f});
    for (u32 i = 0; i < 240 && w.actor(s.actors[1])->position.z - w.actor(s.actors[0])->position.z > 1.5f; ++i) w.step();
    w.set_move(s.actors[0], Vec3(0.0f));
    s.use(0, "LightSlash");
    s.check(s.use(0, "HeavySlash") == ActivateResult::Busy, "ability: heavy slash refused before the cancel window");
    s.steps(24);
    const u32 heavy_hits = s.count(EventType::Hit);
    s.check(s.use(0, "HeavySlash") == ActivateResult::Activated, "ability: heavy slash after the light one");
    s.check(s.step_until(EventType::Hit, heavy_hits, 60), "hit: heavy slash");
    s.shot("05_heavy_hit");
    f32 max_z = 0.0f;
    for (u32 i = 0; i < 90; ++i) {
        w.step();
        max_z = (std::max)(max_z, w.actor(s.actors[1])->position.z);
    }
    s.check(max_z <= kWallZ - 0.4f + 0.01f, "knockback: movement capsule stops at the wall (max z " + std::to_string(max_z) + ")");

    // Fireball: swept projectile, burn (periodic), wall decal for the miss.
    s.steps(60);
    w.apply_effect(s.actors[0], t.effect("StaminaRegen"));
    s.steps(600);
    const u32 fire_hits = s.count(EventType::Hit);
    const Vec3 to_far = w.actor(s.actors[2])->position - w.actor(s.actors[0])->position;
    w.set_yaw(s.actors[0], glm::degrees(std::atan2(to_far.x, to_far.z)));
    s.check(s.use(0, "Fireball") == ActivateResult::Activated, "ability Fireball");
    s.steps(t.abilities[t.ability("Fireball")].startup_ticks + 3);
    s.shot("06_fireball");
    const f32 hp_before_fire = s.health(2);
    s.check(s.step_until(EventType::Hit, fire_hits, 90), "projectile: fireball hits the far grunt");
    s.check(w.event(w.event_count() - 1).target == s.actors[2].index || s.health(2) < hp_before_fire,
            "projectile: the hit target is the aimed grunt");
    const f32 after_impact = s.health(2);
    s.steps(150);
    s.check(after_impact < hp_before_fire && s.health(2) < after_impact, "effect Burn: periodic damage after the impact");
    w.set_yaw(s.actors[0], 20.0f);
    s.steps(100);
    const u32 walls = s.count(EventType::WallImpact);
    s.use(0, "Fireball");
    s.check(s.step_until(EventType::WallImpact, walls, 90), "projectile: a miss stops at the wall and leaves a decal");
    s.steps(2);
    s.shot("07_wall_impact");
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path out;
    std::filesystem::path tables_path = std::filesystem::path(YR_SAMPLES_DIR) / "combat" / "combat_tables.json";
    bool render = true;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc) out = argv[++i];
        else if (arg == "--tables" && i + 1 < argc) tables_path = argv[++i];
        else if (arg == "--no-render") render = false;
    }
    if (out.empty()) {
        char* local = nullptr;
        size_t len = 0;
        _dupenv_s(&local, &len, "LOCALAPPDATA");
        out = std::filesystem::path(local != nullptr ? local : ".") / "YunReal" / "phase_i_shots";
        std::free(local);
    }
    std::error_code ec;
    std::filesystem::create_directories(out, ec);

    const auto tables = load_tables(tables_path);
    if (!tables) {
        std::fprintf(stderr, "%s\n", describe(tables.error()).c_str());
        return 2;
    }
    Scenario s;
    s.out = out;
    s.world = std::make_unique<CombatWorld>(*tables);
    s.world->add_wall({{-3.5f, 0.0f, kWallZ}, {3.5f, 1.2f, kWallZ + 0.25f}});
    s.actors = {s.world->add_actor(tables->actor("Hero"), Vec3(0.0f), 0.0f),
                s.world->add_actor(tables->actor("Grunt"), Vec3(0.0f, 0.0f, 1.3f), 180.0f),
                s.world->add_actor(tables->actor("Grunt"), Vec3(-2.4f, 0.0f, 3.6f), 135.0f)};
    for (const ActorHandle a : s.actors) {
        if (!a) {
            std::fprintf(stderr, "the tables must define actors Hero and Grunt\n");
            return 2;
        }
    }

    runtime::EngineRuntime rt;
    const std::filesystem::path work = std::filesystem::temp_directory_path() / "yr_combat_demo";
    if (render) {
        runtime::RuntimeConfig cfg;
        cfg.width = 1280;
        cfg.height = 720;
        cfg.enable_hot_reload = false;
        cfg.enable_scripts = false;
        cfg.enable_audio = false;
        if (auto r = rt.initialize(cfg); !r) {
            std::fprintf(stderr, "%s\n", describe(r.error()).c_str());
            return 2;
        }
        const auto scene = combat::demo::write_scene(work, *s.world, s.actors, kWallZ);
        if (!scene) {
            std::fprintf(stderr, "%s\n", describe(scene.error()).c_str());
            return 2;
        }
        if (auto r = rt.load_scene_file(*scene); !r) {
            std::fprintf(stderr, "%s\n", describe(r.error()).c_str());
            return 2;
        }
        s.rt = &rt;
    }
    run(s);
    if (s.rt != nullptr) {
        const auto frame = rt.render_frame();
        // Phase K: the fight's events shake the picture, the camera entity stays where it is.
        const Vec3 eye(rt.camera_view().position[0], rt.camera_view().position[1], rt.camera_view().position[2]);
        u32 impulses = 0;
        for (u64 i = 0; i < s.world->event_count(); ++i) {
            if (const auto impulse = camera_impulse(s.world->event(i), 0, eye, 0.0f)) {
                rt.add_camera_impulse(*impulse);
                ++impulses;
            }
        }
        rt.set_camera_frame_time(1.0f / 60.0f, 1.0f / 60.0f);
        const bool shaken = rt.render_frame().has_value() && rt.render_frame().has_value() &&
                            std::abs(rt.camera_view().roll_deg) > 1.0e-4f;
        s.check(impulses > 0u && shaken, "camera feedback: " + std::to_string(impulses) + " events shake the camera");
        s.check(frame.has_value() && frame->validation_errors == 0, "Vulkan validation errors: 0");
        rt.shutdown();
        std::filesystem::remove_all(work, ec);
    }
    std::printf("%u failure(s), %u capture(s) in %s\n", s.failures, s.captures, out.string().c_str());
    return s.failures == 0 ? 0 : 1;
}
