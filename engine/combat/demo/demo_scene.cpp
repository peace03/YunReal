#include "demo_scene.hpp"

#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <glm/glm.hpp>
#include <string>

namespace yr::combat::demo {

namespace {

constexpr u32 kRing = 12;
constexpr u32 kFx = 24;
constexpr u32 kDecals = 16;
constexpr u32 kShots = 8;

struct Material {
    const char* name;
    f32 r, g, b, a, emissive;
};
constexpr Material kMaterials[] = {
    {"floor", 0.20f, 0.21f, 0.23f, 1.0f, 0.0f}, {"wall", 0.45f, 0.43f, 0.40f, 1.0f, 0.0f},
    {"hero", 0.08f, 0.30f, 0.75f, 1.0f, 0.0f},  {"grunt", 0.65f, 0.12f, 0.08f, 1.0f, 0.0f},
    {"skin", 0.75f, 0.55f, 0.40f, 1.0f, 0.0f},  {"steel", 0.85f, 0.88f, 0.92f, 1.0f, 0.6f},
    {"stun", 0.95f, 0.80f, 0.10f, 1.0f, 2.0f},  {"iframe", 0.20f, 0.90f, 0.95f, 0.35f, 1.0f},
    {"spark", 1.00f, 0.65f, 0.15f, 1.0f, 8.0f}, {"evade", 0.20f, 0.90f, 1.00f, 1.0f, 6.0f},
    {"fire", 1.00f, 0.30f, 0.02f, 1.0f, 10.0f}, {"blood", 0.22f, 0.01f, 0.01f, 1.0f, 0.0f},
    {"scorch", 0.02f, 0.02f, 0.02f, 1.0f, 0.0f}, {"hurt", 0.15f, 1.00f, 0.25f, 0.30f, 1.0f},
    {"move", 0.95f, 0.95f, 0.20f, 1.0f, 2.0f},
};

std::string entity(const std::string& id, const char* mesh, const char* material, bool shadows = true) {
    return std::string(",\n{\"id\":\"") + id + "\",\"components\":{\"Transform\":{\"position\":[0,-20,0]},"
           "\"MeshRenderer\":{\"mesh\":\"procedural://" + mesh + "\",\"material\":\"" + material +
           ".yun.mat.json\",\"visible\":false,\"lod_enabled\":false,\"cast_shadows\":" +
           (shadows ? "true" : "false") + "}}}";
}

void place(runtime::EngineRuntime& rt, const std::string& id, Vec3 position, Vec3 scale, f32 pitch_deg = 0.0f,
           f32 yaw_deg = 0.0f, bool visible = true) {
    flecs::entity e = rt.world().raw().lookup(id.c_str());
    if (!e.is_valid()) return;
    e.set<ecs::Transform>({.position = {position.x, position.y, position.z},
                           .rotation_euler_deg = {pitch_deg, yaw_deg, 0.0f},
                           .scale = {scale.x, scale.y, scale.z}});
    if (auto* mr = e.try_get_mut<ecs::MeshRenderer>(); mr != nullptr) mr->visible = visible;
}

void hide(runtime::EngineRuntime& rt, const std::string& id) {
    place(rt, id, {0.0f, -20.0f, 0.0f}, Vec3(1.0f), 0.0f, 0.0f, false);
}

/// Capsule as cylinder + two spheres (upright or along any horizontal axis).
void place_capsule(runtime::EngineRuntime& rt, const std::string& id, const Capsule& c, bool visible) {
    const Vec3 axis = c.b - c.a;
    const f32 len = glm::length(axis);
    const Vec3 mid = (c.a + c.b) * 0.5f;
    const bool upright = std::abs(axis.y) >= 0.5f * len;
    const f32 yaw = upright ? 0.0f : glm::degrees(std::atan2(axis.x, axis.z));
    const f32 d = c.radius * 2.0f;
    place(rt, id + "c", mid, {d, (std::max)(len, 0.001f), d}, upright ? 0.0f : 90.0f, yaw, visible && len > 0.001f);
    place(rt, id + "a", c.a, Vec3(c.radius / 0.55f), 0.0f, 0.0f, visible);
    place(rt, id + "b", c.b, Vec3(c.radius / 0.55f), 0.0f, 0.0f, visible);
}

std::string capsule_entities(const std::string& id, const char* material, bool shadows) {
    return entity(id + "c", "cylinder", material, shadows) + entity(id + "a", "uv_sphere", material, shadows) +
           entity(id + "b", "uv_sphere", material, shadows);
}

} // namespace

Result<std::filesystem::path> write_scene(const std::filesystem::path& dir, const CombatWorld& world,
                                          const std::vector<ActorHandle>& actors, f32 wall_z) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const Material& m : kMaterials) {
        std::ofstream out(dir / (std::string(m.name) + ".yun.mat.json"), std::ios::binary);
        out << "{\"version\":\"1.0\",\"shader\":\"pbr_forward\",\"alpha_mode\":\"" << (m.a < 1.0f ? "blend" : "opaque")
            << "\",\"double_sided\":false,\"scalars\":{\"metallic\":0.0,\"roughness\":0.6,\"emissive_strength\":"
            << m.emissive << (m.a < 1.0f ? ",\"transparent\":1" : "") << "},\"vectors\":{\"base_color\":[" << m.r << ','
            << m.g << ',' << m.b << ',' << m.a << "],\"emissive_color\":[" << m.r << ',' << m.g << ',' << m.b << "]}}";
        if (!out) return make_error(ErrorCode::IoError, "Cannot write demo material.", dir.string());
    }
    std::string s = R"({"version":"1.0","entities":[
{"id":"Cam","components":{"Transform":{"position":[5.4,3.6,-2.6],"rotation_euler_deg":[-27,118,0]},"Camera":{"fov_deg":55,"primary":true}}},
{"id":"Sun","components":{"Transform":{"rotation_euler_deg":[-48,35,0]},"DirectionalLight":{"intensity_lux":45000,"cast_shadows":true}}},
{"id":"Floor","components":{"Transform":{"position":[0,-0.1,1],"scale":[14,0.2,14]},"MeshRenderer":{"mesh":"procedural://cube","material":"floor.yun.mat.json"}}},
{"id":"Wall","components":{"Transform":{"position":[0,0.6,)";
    s += std::to_string(wall_z + 0.125f);
    s += R"(],"scale":[7,1.2,0.25]},"MeshRenderer":{"mesh":"procedural://cube","material":"wall.yun.mat.json"}}})";
    for (usize i = 0; i < actors.size(); ++i) {
        const Actor* a = world.actor(actors[i]);
        if (a == nullptr) continue;
        const std::string p = "A" + std::to_string(i);
        const char* body = a->team == 0 ? "hero" : "grunt";
        s += capsule_entities(p + "body", body, true) + entity(p + "head", "uv_sphere", "skin") +
             entity(p + "nose", "cube", "skin") + capsule_entities(p + "blade", "steel", false) +
             entity(p + "star", "cube", "stun", false) + entity(p + "shield", "uv_sphere", "iframe", false);
        for (u32 b = 0; b < kMaxHurtboxes; ++b) s += capsule_entities(p + "hurt" + std::to_string(b), "hurt", false);
        for (u32 r = 0; r < kRing; ++r) s += entity(p + "ring" + std::to_string(r), "cube", "move", false);
    }
    for (u32 i = 0; i < kFx; ++i) {
        const std::string n = std::to_string(i);
        s += entity("spark" + n, "cube", "spark", false) + entity("evade" + n, "cube", "evade", false);
    }
    for (u32 i = 0; i < kDecals; ++i) {
        const std::string n = std::to_string(i);
        s += entity("blood" + n, "cylinder", "blood", false) + entity("scorch" + n, "cylinder", "scorch", false);
    }
    for (u32 i = 0; i < kShots; ++i) s += entity("shot" + std::to_string(i), "uv_sphere", "fire", false);
    s += "\n]}";
    const std::filesystem::path path = dir / "combat_demo.yun.scene.json";
    std::ofstream out(path, std::ios::binary);
    out << s;
    if (!out) return make_error(ErrorCode::IoError, "Cannot write demo scene.", path.string());
    return path;
}

void sync_scene(runtime::EngineRuntime& rt, const CombatWorld& world, const std::vector<ActorHandle>& actors,
                bool layers) {
    const Tables& t = world.tables();
    for (usize i = 0; i < actors.size(); ++i) {
        const Actor* a = world.actor(actors[i]);
        if (a == nullptr) continue;
        const std::string p = "A" + std::to_string(i);
        const f32 yaw = glm::radians(a->yaw_deg);
        const Vec3 forward(std::sin(yaw), 0.0f, std::cos(yaw));
        const bool dead = world.has_tag(actors[i], t.tag_dead);
        const Capsule body = dead ? Capsule{a->position + Vec3(0.0f, 0.2f, 0.0f) - forward * 0.6f,
                                            a->position + Vec3(0.0f, 0.2f, 0.0f) + forward * 0.6f, 0.2f}
                                  : Capsule{a->position + Vec3(0.0f, 0.35f, 0.0f),
                                            a->position + Vec3(0.0f, 1.25f, 0.0f), 0.26f};
        place_capsule(rt, p + "body", body, !layers);
        const Vec3 head = a->position + (dead ? forward * 0.95f + Vec3(0.0f, 0.2f, 0.0f) : Vec3(0.0f, 1.65f, 0.0f));
        place(rt, p + "head", head, Vec3(0.17f / 0.55f), 0.0f, 0.0f, !layers);
        place(rt, p + "nose", head + forward * 0.17f, Vec3(0.07f), 0.0f, a->yaw_deg, !dead);
        const auto weapon = world.weapon(actors[i]);
        place_capsule(rt, p + "blade", weapon.value_or(Capsule{}), weapon.has_value());
        place(rt, p + "star", a->position + Vec3(0.0f, 2.05f, 0.0f), Vec3(0.14f), 45.0f, 45.0f,
              world.has_tag(actors[i], t.tag_stunned));
        place(rt, p + "shield", a->position + Vec3(0.0f, 1.0f, 0.0f), {0.95f, 1.9f, 0.95f}, 0.0f, 0.0f,
              !layers && world.has_tag(actors[i], t.tag_invulnerable));
        const u32 boxes = t.actors[a->def].hurtboxes.count;
        for (u32 b = 0; b < kMaxHurtboxes; ++b) {
            const std::string id = p + "hurt" + std::to_string(b);
            if (b < boxes) place_capsule(rt, id, world.hurtbox(*a, b), layers && !dead);
        }
        const Capsule move = world.movement_capsule(*a);
        for (u32 r = 0; r < kRing; ++r) {
            const f32 angle = 6.2831853f * static_cast<f32>(r) / static_cast<f32>(kRing);
            place(rt, p + "ring" + std::to_string(r),
                  a->position + Vec3(std::sin(angle), 0.0f, std::cos(angle)) * move.radius + Vec3(0.0f, 0.04f, 0.0f),
                  Vec3(0.07f), 0.0f, 0.0f, layers);
        }
    }
    u32 sparks = 0;
    u32 evades = 0;
    u32 blood = 0;
    u32 scorch = 0;
    world.vfx().for_each([&](u32, const Fx& fx) {
        const bool evade = fx.kind == FxKind::Evade;
        u32& n = evade ? evades : sparks;
        // A burst of three shards around the contact point, expanding with age.
        for (u32 k = 0; k < 3 && n < kFx; ++k, ++n) {
            const f32 angle = 2.0944f * static_cast<f32>(k) + static_cast<f32>(fx.age);
            const f32 spread = 0.08f + 0.02f * static_cast<f32>(fx.age);
            const Vec3 off(std::cos(angle) * spread, std::sin(angle) * spread, std::sin(angle) * spread * 0.5f);
            place(rt, (evade ? "evade" : "spark") + std::to_string(n), fx.position + off, Vec3(0.13f), 45.0f,
                  30.0f * static_cast<f32>(k));
        }
    });
    world.decals().for_each([&](u32, const Fx& fx) {
        const bool burn = fx.kind == FxKind::Scorch;
        u32& n = burn ? scorch : blood;
        if (n >= kDecals) return;
        const bool floor = std::abs(fx.normal.y) > 0.5f;
        place(rt, (burn ? "scorch" : "blood") + std::to_string(n),
              fx.position + (floor ? Vec3(0.0f, 0.01f + 0.001f * static_cast<f32>(n), 0.0f) : fx.normal * 0.01f),
              {0.55f, 0.01f, 0.55f}, floor ? 0.0f : 90.0f);
        ++n;
    });
    u32 shots = 0;
    world.projectiles().for_each([&](u32, const Projectile& pr) {
        if (shots < kShots) {
            place(rt, "shot" + std::to_string(shots++), pr.position, Vec3(t.projectiles[pr.def].radius / 0.55f));
        }
    });
    for (u32 i = sparks; i < kFx; ++i) hide(rt, "spark" + std::to_string(i));
    for (u32 i = evades; i < kFx; ++i) hide(rt, "evade" + std::to_string(i));
    for (u32 i = blood; i < kDecals; ++i) hide(rt, "blood" + std::to_string(i));
    for (u32 i = scorch; i < kDecals; ++i) hide(rt, "scorch" + std::to_string(i));
    for (u32 i = shots; i < kShots; ++i) hide(rt, "shot" + std::to_string(i));
}

} // namespace yr::combat::demo
