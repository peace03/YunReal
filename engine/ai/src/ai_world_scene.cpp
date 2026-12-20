// Item 196 (Phase C3): scene side of the AI world - box Colliders into the NavMesh (static geometry
// and door obstacles) and the acoustic BVH, and the player / door noises.

#include "yunreal/ai/ai_world.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>

namespace yr::ai {

namespace {

constexpr u32 kAcousticMinAge = 6; ///< steps between acoustic BVH rebuilds while doors move

[[nodiscard]] u64 hash_mix(u64 h, f32 v) {
    u32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (h ^ bits) * 0x100000001B3ull;
}

[[nodiscard]] bool finite3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

flecs::entity find_entity(const flecs::world& w, std::string_view id);
u64 stable_key(flecs::entity e);

u64 stable_key(flecs::entity e) {
    // Scene rebuilds (scene.patch, load_delta) recreate entities with new ids; the authored name does
    // not change, so obstacles, agents and door states survive them. Unnamed entities fall back to the id.
    const char* n = e.name().c_str();
    if (n == nullptr || n[0] == '\0') return e.id();
    u64 h = 0xCBF29CE484222325ull;
    for (const char* c = n; *c != '\0'; ++c) h = (h ^ static_cast<unsigned char>(*c)) * 0x100000001B3ull;
    return h | (1ull << 63);
}

flecs::entity find_entity(const flecs::world& w, std::string_view id) {
    if (id.empty()) return {};
    const std::string key(id);
    if (const flecs::entity e = w.lookup(key.c_str()); e.is_valid()) return e;
    flecs::entity found;
    w.each([&](flecs::entity e, const ecs::Name& n) {
        if (!found.is_valid() && (n.value == key || std::string_view(e.name().c_str()) == key)) found = e;
    });
    return found;
}

void AiWorld::gather_boxes(ecs::World& world) {
    const flecs::world& w = world.raw();
    const ecs::AiNavigation* cfg = nullptr;
    w.each([&](const ecs::AiNavigation& n) {
        if (cfg == nullptr && n.enabled) cfg = &n;
    });
    const bool all_dynamic = cfg != nullptr && cfg->dynamic_obstacles;
    // Door leaves: PressureDoor leaf entities and their door's state.
    std::vector<std::pair<u64, const std::string*>> leaves;
    w.each([&](const ecs::PressureDoor& pd) {
        if (!pd.enabled) return;
        for (const std::string* id : {&pd.leaf_a, &pd.leaf_b}) {
            if (const flecs::entity e = find_entity(w, *id); e.is_valid()) leaves.emplace_back(stable_key(e), &pd.state);
        }
    });
    boxes_.clear();
    w.each([&](flecs::entity e, const ecs::Collider& c) {
        const ecs::Transform* t = e.try_get<ecs::Transform>();
        if (t == nullptr || c.shape != "box" || c.is_trigger) return;
        const ecs::RigidBody* rb = e.try_get<ecs::RigidBody>();
        const bool moving = rb != nullptr && rb->motion_type != "static";
        const ecs::Interactable* it = e.try_get<ecs::Interactable>();
        const auto leaf = std::ranges::find(leaves, stable_key(e), &std::pair<u64, const std::string*>::first);
        const bool door = (it != nullptr && it->enabled && it->kind == "door") || leaf != leaves.end();
        if (moving && !door && !all_dynamic) return;
        const Mat4 m = ecs::world_matrix(e, *t);
        const Vec3 axes[3] = {Vec3(m[0]), Vec3(m[1]), Vec3(m[2])};
        const Vec3 scale(glm::length(axes[0]), glm::length(axes[1]), glm::length(axes[2]));
        if (!(scale.x > 1e-6f && scale.y > 1e-6f && scale.z > 1e-6f)) return;
        BoxSource b;
        b.entity = stable_key(e);
        b.box.rotation = glm::quat_cast(Mat3(axes[0] / scale.x, axes[1] / scale.y, axes[2] / scale.z));
        b.box.center = Vec3(m * glm::vec4(c.center[0], c.center[1], c.center[2], 1.0f));
        b.box.half_extents = Vec3(c.half_extents[0], c.half_extents[1], c.half_extents[2]) * scale;
        if (!finite3(b.box.center) || !finite3(b.box.half_extents)) return;
        b.obstacle = moving || door;
        b.nav_box = b.box;
        if (leaf != leaves.end()) {
            // A pressure door is only passable once fully open, and impassable the moment it starts
            // closing: the NavMesh sees one rebuild per state change instead of one per step of travel.
            const std::string& st = *leaf->second;
            if (st == "locked" || st == "equalizing" || st == "unlocking") {
                closed_leaves_[b.entity] = b.box;
            } else if (st != "open") {
                if (const auto cl = closed_leaves_.find(b.entity); cl != closed_leaves_.end()) b.nav_box = cl->second;
            }
        }
        b.absorption = std::isfinite(c.acoustic_absorption) ? std::clamp(c.acoustic_absorption, 0.0f, 1.0f) : 0.1f;
        b.transmission_db = std::isfinite(c.acoustic_transmission_db) ? (std::min)(c.acoustic_transmission_db, 0.0f) : -30.0f;
        if (it != nullptr && it->kind == "door" && std::isfinite(it->closed_transmission_db)) {
            b.transmission_db = (std::min)(it->closed_transmission_db, 0.0f);
        }
        boxes_.push_back(b);
    });
    // Deterministic order regardless of table layout.
    std::ranges::sort(boxes_, [](const BoxSource& a, const BoxSource& b) { return a.entity < b.entity; });
}

Result<void> AiWorld::sync_scene(ecs::World& world) {
    const flecs::world& w = world.raw();
    gather_boxes(world);
    const ecs::AiNavigation* cfgp = nullptr;
    w.each([&](const ecs::AiNavigation& n) {
        if (cfgp == nullptr && n.enabled) cfgp = &n;
    });
    const ecs::AiNavigation cfg = cfgp != nullptr ? *cfgp : ecs::AiNavigation{};

    u64 sh = 0xCBF29CE484222325ull;
    for (const BoxSource& b : boxes_) {
        if (b.obstacle) continue;
        for (const f32 v : {b.box.center.x, b.box.center.y, b.box.center.z, b.box.half_extents.x, b.box.half_extents.y,
                            b.box.half_extents.z, b.box.rotation.x, b.box.rotation.y, b.box.rotation.z, b.box.rotation.w}) {
            sh = hash_mix(sh, v);
        }
    }
    const std::string signature =
        std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}", cfg.cell_size_m, cfg.cell_height_m, cfg.agent_radius_m, cfg.agent_height_m,
                    cfg.agent_climb_m, cfg.tile_size_m, cfg.rebuild, cfg.avoidance, cfg.dynamic_obstacles);
    if (!built_ || sh != static_hash_ || signature != nav_signature_) {
        std::vector<nav::NavBox> statics;
        for (const BoxSource& b : boxes_) {
            if (!b.obstacle) statics.push_back(b.box);
        }
        nav::NavConfig nc;
        nc.cell_size = cfg.cell_size_m;
        nc.cell_height = cfg.cell_height_m;
        nc.agent_radius = cfg.agent_radius_m;
        nc.agent_height = cfg.agent_height_m;
        nc.agent_climb = cfg.agent_climb_m;
        nc.tile_size_m = cfg.tile_size_m;
        nav_.clear();
        nav_.set_rebuild_mode(cfg.rebuild == "full" ? nav::RebuildMode::full
                              : cfg.rebuild == "flags" ? nav::RebuildMode::flags
                                                       : nav::RebuildMode::tiles);
        for (const BoxSource& b : boxes_) {
            if (b.obstacle) nav_.set_obstacle(b.entity, b.nav_box);
        }
        if (statics.empty()) return make_error(ErrorCode::InvalidArgument, "ai: AiNavigation needs static box colliders");
        if (auto r = nav_.build(nc, statics); !r) return r;
        nav::CrowdConfig cc;
        cc.mode = cfg.avoidance == "detour_crowd" ? nav::AvoidanceMode::detour_crowd
                  : cfg.avoidance == "none"       ? nav::AvoidanceMode::none
                                                  : nav::AvoidanceMode::rvo2;
        crowd_.init(&nav_, cc);
        stalkers_.clear();
        static_hash_ = sh;
        nav_signature_ = signature;
        built_ = true;
        acoustic_hash_ = 0;
    } else {
        for (const BoxSource& b : boxes_) {
            if (b.obstacle) nav_.set_obstacle(b.entity, b.nav_box);
        }
    }
    // Obstacles whose entity is gone (deleted prop, disabled door) leave the NavMesh.
    std::vector<u64> keys;
    for (const BoxSource& b : boxes_) {
        if (b.obstacle) keys.push_back(b.entity);
    }
    for (const u64 k : obstacle_keys_) {
        if (!std::ranges::binary_search(keys, k)) nav_.remove_obstacle(k);
    }
    obstacle_keys_ = std::move(keys);
    const auto tn = std::chrono::steady_clock::now();
    (void)nav_.update((std::max)(cfg.max_tiles_per_step, 1u));
    stats_.nav_update_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - tn).count();

    // Acoustic BVH (static boxes + door leaves), rebuilt when the set changed, at most every few steps.
    u64 ah = 0x84222325CBF29CE4ull;
    for (const BoxSource& b : boxes_) {
        for (const f32 v : {b.box.center.x, b.box.center.y, b.box.center.z, b.box.rotation.y, b.box.rotation.w,
                            b.transmission_db}) {
            ah = hash_mix(ah, v);
        }
    }
    ++acoustic_age_;
    if (ah != acoustic_hash_ && (acoustic_hash_ == 0 || acoustic_age_ >= kAcousticMinAge)) {
        std::vector<audio::AcousticBox> ab;
        ab.reserve(boxes_.size());
        for (const BoxSource& b : boxes_) {
            ab.push_back({.center = b.box.center, .rotation = b.box.rotation, .half_extents = b.box.half_extents,
                          .absorption = b.absorption, .transmission_db = b.transmission_db});
        }
        acoustic_.build(ab);
        acoustic_hash_ = ah;
        acoustic_age_ = 0;
        stats_.acoustic_rebuilds += 1;
        stats_.acoustic_boxes = static_cast<u32>(ab.size());
    }
    return {};
}

void AiWorld::gather_noises(ecs::World& world, const Vec3& player_feet, bool player_valid, f32 dt) {
    const flecs::world& w = world.raw();
    noises_.clear();
    noises_.swap(pending_);
    const ecs::AiDirector* dir = nullptr;
    w.each([&](const ecs::AiDirector& d) {
        if (dir == nullptr && d.enabled) dir = &d;
    });
    const ecs::AiDirector d = dir != nullptr ? *dir : ecs::AiDirector{};
    // Footsteps: one per stride, loudness by speed; teleports (> 8 m/s) are silent.
    if (player_valid) {
        if (have_last_player_ && dt > 0.0f) {
            const f32 moved = glm::length(Vec2(player_feet.x - last_player_.x, player_feet.z - last_player_.z));
            const f32 speed = moved / dt;
            if (speed < 8.0f && speed > 0.05f) {
                stride_m_ += moved;
                const f32 stride = speed >= d.run_speed_mps ? 1.1f : 0.75f;
                if (stride_m_ >= stride) {
                    stride_m_ = 0.0f;
                    const f32 db = speed >= d.run_speed_mps ? d.footstep_run_db
                                   : speed < d.sneak_speed_mps ? d.footstep_sneak_db
                                                               : d.footstep_walk_db;
                    noises_.push_back({.position = player_feet + Vec3(0.0f, 0.05f, 0.0f), .level_db = db, .kind = "footstep"});
                }
            }
        }
        last_player_ = player_feet;
        have_last_player_ = true;
    }
    // Pressure door sequences: hiss, bolts and motors at the door.
    w.each([&](flecs::entity e, const ecs::PressureDoor& pd) {
        std::string& prev = door_states_[stable_key(e)];
        if (prev == pd.state) return;
        const bool loud = pd.state == "equalizing" || pd.state == "opening" || pd.state == "closing";
        if (!prev.empty() && loud) {
            const Mat4 m = ecs::world_matrix(e);
            noises_.push_back({.position = Vec3(m[3]), .level_db = d.door_db, .kind = "door"});
        }
        prev = pd.state;
    });
}

} // namespace yr::ai
