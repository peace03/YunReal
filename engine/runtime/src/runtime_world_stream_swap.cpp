// Item 236 (Phase G1-c): the level swap. Runs behind the cover, one step per frame: validate the
// parsed scene in a scratch world, snapshot the old level (rollback), then replace every
// level-scoped object. GPU objects of the old level go to the timeline-semaphore queue.
#include "runtime_world_stream_state.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <glm/gtc/matrix_inverse.hpp>

namespace yr::runtime {

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

/// Canonical scene id, as saved: "parent__leaf".
[[nodiscard]] std::string scene_id_of(flecs::entity e) {
    std::string id = e.name().c_str();
    for (flecs::entity p = e.parent(); p.is_valid() && p.name().size() > 0; p = p.parent()) {
        id = std::string(p.name().c_str()) + "__" + id;
    }
    return id;
}

[[nodiscard]] u64 primary_camera(ecs::World& world) {
    u64 id = 0;
    bool primary = false;
    world.raw().each([&](flecs::entity e, const ecs::Transform&, const ecs::Camera& cam) {
        if (id == 0 || (cam.primary && !primary)) {
            id = e.id();
            primary = cam.primary;
        }
    });
    return id;
}

/// Poses of the carried entities relative to the anchor, taken in the old level.
struct Carry {
    struct Item {
        std::string id;
        Mat4 to_anchor{1.0f};
        std::array<f32, 3> scale{1.0f, 1.0f, 1.0f};
    };
    std::vector<Item> items;
};

[[nodiscard]] Result<Carry> capture_carry(ecs::World& world, const world_stream::TransitionDesc& desc) {
    Carry out;
    if (desc.anchor.empty()) return out;
    const u64 anchor = detail::find_scene_entity<ecs::Transform>(world, desc.anchor);
    if (anchor == 0) return make_error(ErrorCode::NotFound, "Transition anchor left the old level.", desc.anchor);
    const Mat4 inv = glm::affineInverse(ecs::world_matrix(flecs::entity(world.raw(), anchor)));
    std::vector<std::string> ids = desc.carry;
    if (ids.empty()) {
        if (const u64 cam = primary_camera(world); cam != 0) ids.push_back(scene_id_of(flecs::entity(world.raw(), cam)));
    }
    for (const std::string& id : ids) {
        const u64 e = detail::find_scene_entity<ecs::Transform>(world, id);
        if (e == 0) return make_error(ErrorCode::NotFound, "Carried entity is not in the old level.", id);
        const flecs::entity ent(world.raw(), e);
        out.items.push_back({.id = id, .to_anchor = inv * ecs::world_matrix(ent), .scale = ent.get<ecs::Transform>().scale});
    }
    return out;
}

/// Places the carried entities at the same pose relative to the new level's anchor.
[[nodiscard]] Result<void> apply_carry(ecs::World& world, const world_stream::TransitionDesc& desc, const Carry& carry) {
    if (carry.items.empty()) return {};
    const u64 anchor = detail::find_scene_entity<ecs::Transform>(world, desc.anchor);
    if (anchor == 0) return make_error(ErrorCode::NotFound, "Transition anchor is not in the new level.", desc.anchor);
    const Mat4 base = ecs::world_matrix(flecs::entity(world.raw(), anchor));
    for (const Carry::Item& item : carry.items) {
        const u64 id = detail::find_scene_entity<ecs::Transform>(world, item.id);
        if (id == 0) return make_error(ErrorCode::NotFound, "Carried entity is not in the new level.", item.id);
        const flecs::entity e(world.raw(), id);
        Mat4 m = base * item.to_anchor;
        if (const flecs::entity p = e.parent(); p.is_valid() && p.has<ecs::Transform>()) {
            m = glm::affineInverse(ecs::world_matrix(p)) * m;
        }
        ecs::Transform tr = ecs::decompose_matrix(m);
        tr.scale = item.scale;
        e.set<ecs::Transform>(tr);
    }
    return {};
}

} // namespace

Result<bool> EngineRuntime::Impl::step_world_stream_swap() {
    WorldStreamRuntime& ws = *world_stream;
    const auto t0 = Clock::now();
    switch (ws.swap_step) {
    case WorldStreamRuntime::SwapStep::Validate: {
        ecs::World scratch;
        if (auto r = ecs::instantiate_scene_document(scratch, ws.package->doc); !r) return std::unexpected(r.error());
        // A missing anchor / carried entity must fail while the old level is still intact.
        const auto& desc = ws.tracker.desc();
        auto carry = capture_carry(world, desc);
        if (!carry) return std::unexpected(carry.error());
        if (auto r = apply_carry(scratch, desc, *carry); !r) return std::unexpected(r.error());
        ws.stats.validate_ms = ms_since(t0);
        ws.swap_step = WorldStreamRuntime::SwapStep::Snapshot;
        return false;
    }
    case WorldStreamRuntime::SwapStep::Snapshot: {
        ws.rollback_path = active_scene_path;
        const SequencerSuspend suspend(*this); // item 239
        auto snap = ecs::save_scene_json(world, active_settings);
        if (!snap) return std::unexpected(snap.error());
        ws.rollback_json = std::move(*snap);
        ws.stats.snapshot_ms = ms_since(t0);
        ws.swap_step = WorldStreamRuntime::SwapStep::Swap;
        return false;
    }
    case WorldStreamRuntime::SwapStep::Swap:
        break;
    }
    if (ws.swapped) return true;
    if (auto r = swap_level(); !r) {
        // Nothing of the new level survives; the old one comes back with its live state.
        const std::string json = std::move(ws.rollback_json);
        if (auto back = activate_scene(ws.rollback_path, [&](ecs::World& w) { return ecs::load_scene_json(w, json); }); !back) {
            log_error("Rollback of the old level failed: " + describe(back.error()));
        }
        return std::unexpected(r.error());
    }
    ws.rollback_json.clear();
    if (pbr_initialized && forensic_draws_possible()) (void)ensure_forensic_renderer(); // still behind the cover
    return true;
}

Result<void> EngineRuntime::Impl::swap_level() {
    WorldStreamRuntime& ws = *world_stream;
    auto carry = capture_carry(world, ws.tracker.desc());
    if (!carry) return std::unexpected(carry.error());

    auto t0 = Clock::now();
    retire_level_gpu(ws.scene_dir);
    for (auto& [key, model] : ws.staged_models) mesh_cache.insert_or_assign(key, std::move(model));
    ws.staged_models.clear();
    ws.touched_textures.clear();
    texture_touch = &ws.touched_textures;
    terrain_prefetch = std::move(ws.terrain);
    foliage_prefetch = std::move(ws.foliage);
    ws.stats.retire_ms = ms_since(t0);

    t0 = Clock::now();
#ifdef YR_RUNTIME_HAS_PHASE3
    collision_prefetch = std::move(ws.package->collision);
    character_prefetch = std::move(ws.package->characters);
#endif
    auto activated = activate_scene(ws.scene_path, [&](ecs::World& w) -> Result<ecs::SceneDocument> {
        if (auto r = ecs::instantiate_scene_document(w, ws.package->doc); !r) return std::unexpected(r.error());
        if (auto r = apply_carry(w, ws.tracker.desc(), *carry); !r) return std::unexpected(r.error());
        return std::move(ws.package->doc);
    });
#ifdef YR_RUNTIME_HAS_PHASE3
    collision_prefetch.clear();
#endif
    ws.stats.activate_ms = ms_since(t0);
    if (!activated) {
        texture_touch = nullptr;
        return std::unexpected(activated.error());
    }
    postfx_pipeline.reset_history(); // no TAA / exposure ghost of the old level
    ws.registry.clear();             // rebuilt by the next GUID lookup; old handles are stale now
    return {};
}

void EngineRuntime::Impl::retire_level_gpu(const std::filesystem::path& next_dir) {
    WorldStreamRuntime& ws = *world_stream;
    const u64 now = device->last_submission_id();
    // Owners that copied handles of cached models / textures: rebuilt by the new level.
    release_characters();
    release_voxels();
    release_level_forensics();
    release_narrative(); // progress is replayed from NarrativeDirector.fired of the loaded scene
    color_lut_cache = {};
    pbr_pipeline.set_foliage(std::nullopt);
    for (const auto b : foliage_gpu.buffers) ws.graveyard.retire(b, now);
    for (const auto t : foliage_gpu.textures) ws.graveyard.retire(t, now);
    ws.stats.retired_textures += static_cast<u32>(foliage_gpu.textures.size());
    foliage_gpu = {};
    if (terrain_gpu.vt) {
        destroy_terrain_gpu(); // the page streamer owns in-flight feedback: it waits for the device
    } else {
        rendered_terrain.reset();
        pbr_pipeline.set_terrain(std::nullopt);
        for (const auto t : terrain_gpu.owned) ws.graveyard.retire(t, now);
        ws.stats.retired_textures += static_cast<u32>(terrain_gpu.owned.size());
        terrain_gpu = {};
    }

    std::vector<CachedGpuModel> dead;
    for (auto it = mesh_cache.begin(); it != mesh_cache.end();) {
        const bool keep = ws.package->model_keys.contains(it->first) && !ws.staged_models.contains(it->first) &&
                          it->second.source_stamp == detail::model_source_stamp(next_dir, it->first);
        if (keep) {
            ++it;
            continue;
        }
        for (const CachedGpuMesh& mesh : it->second.meshes) {
            ws.graveyard.retire(mesh.vb, now);
            ws.graveyard.retire(mesh.ib, now);
        }
        dead.push_back(std::move(it->second));
        it = mesh_cache.erase(it);
    }
    ws.stats.retired_models = static_cast<u32>(dead.size());
    if (!dead.empty()) {
        // Hundreds of MB of CPU vertices: returning them to the OS is not a render-thread job.
        ws.cpu_frees.push_back(std::async(std::launch::async, [dead = std::move(dead)]() mutable { dead.clear(); }));
    }
}

void EngineRuntime::Impl::sweep_level_textures() {
    WorldStreamRuntime& ws = *world_stream;
    texture_touch = nullptr;
    std::unordered_set<u32> used; // pool indices of textures referenced by resident models
    for (const auto& [key, model] : mesh_cache) {
        for (const CachedGpuMesh& mesh : model.meshes) {
            for (const CachedMeshPart& part : mesh.parts) {
                const auto& m = part.material;
                for (const auto t : {m.albedo_tex, m.normal_tex, m.metallic_roughness_tex, m.emissive_tex}) {
                    if (t.is_valid()) used.insert(t.index);
                }
            }
        }
    }
    const u64 now = device->last_submission_id();
    for (auto it = texture_cache.begin(); it != texture_cache.end();) {
        if (ws.touched_textures.contains(it->first) || (it->second.is_valid() && used.contains(it->second.index)) ||
            texture_staged(it->first)) {
            ++it;
            continue;
        }
        if (it->second.is_valid()) ++ws.stats.retired_textures;
        ws.graveyard.retire(it->second, now);
        it = texture_cache.erase(it);
    }
    ws.touched_textures.clear();
}

std::optional<u64> EngineRuntime::resolve_persistent_entity(const world_stream::EntityGuid& guid) {
    if (!impl_ || !impl_->initialized || impl_->active_scene_path.empty()) return std::nullopt;
    Impl& im = *impl_;
    world_stream::LevelRegistry& reg = im.ensure_world_stream().registry;
    const std::string level = level_id_of(im.active_scene_path);
    const auto lookup = [&]() -> std::optional<u64> {
        const auto id = reg.resolve(reg.find(guid));
        return id && im.world.raw().is_alive(*id) ? id : std::nullopt;
    };
    if (reg.level_id() == level) {
        if (const auto id = lookup()) return id;
    }
    // First lookup in this level, or the entity was re-created (scene.patch, hot reload): index again.
    std::vector<std::pair<std::string, u64>> entities;
    im.world.raw().each([&](flecs::entity e, const ecs::Transform&) {
        if (e.name().size() > 0 && !e.has<ecs::StreamedCell>()) entities.emplace_back(scene_id_of(e), e.id());
    });
    if (auto r = reg.reset(level, entities); !r) {
        log_warn("Level GUID table not built: " + describe(r.error()));
        return std::nullopt;
    }
    return lookup();
}

} // namespace yr::runtime
