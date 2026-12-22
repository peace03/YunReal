// Item 236 (Phase G1-c): scene transitions, loading half and public API. The render thread never
// waits here: workers parse and decode, update_world_stream() uploads under a budget, polls futures and
// lets world_stream::TransitionTracker decide the phase. The swap is in runtime_world_stream_swap.cpp.
#include "runtime_world_stream_state.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/core/profile.hpp"
#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/character_animator.hpp"
#endif
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace yr::runtime {

namespace {

using Clock = std::chrono::steady_clock;
using world_stream::CoverMode;
using world_stream::TransitionPhase;

/// Units decoded at once: bounds the decoded texture memory (a 4K texture with mips is ~85 MB).
constexpr usize kMaxInFlight = 3;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

template <class T>
[[nodiscard]] bool is_ready(const std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

struct PackageRequest {
    std::filesystem::path scene_path;
    std::filesystem::path scene_dir;
    std::unordered_map<std::string, std::string> resident_models; ///< key -> source stamp
    std::unordered_set<std::string> resident_textures;
    bool gpu = false;
    bool physics = false;
};

[[nodiscard]] std::string model_key(const std::string& mesh) {
    return mesh.empty() ? std::string("procedural://uv_sphere") : mesh;
}

void collect_units(const PackageRequest& req, LevelPackage& out) {
    std::vector<std::string> materials;
    std::vector<std::string> collision_keys;
    const auto add_model = [&](const std::string& key) {
        if (!key.empty() && out.model_keys.insert(key).second) {
            const auto it = req.resident_models.find(key);
            if (it == req.resident_models.end() || it->second != detail::model_source_stamp(req.scene_dir, key)) {
                out.units.push_back({.model = key, .texture = {}});
            }
        }
    };
    bool screens = false;
    bool labels = false;
    std::string screen_font; // the first one named wins, as in update_diegetic_screens()
    std::vector<std::string> characters;
    for (const ecs::SceneEntityDesc& e : out.doc.entities) {
        for (const auto* comps : {&e.components, &e.overrides}) {
            if (!comps->has_value()) continue;
            const ecs::SceneComponents& c = **comps;
            if (c.mesh_renderer) {
                if (c.mesh_renderer->visible) add_model(model_key(c.mesh_renderer->mesh));
                materials.push_back(c.mesh_renderer->material);
                if (c.collider && (c.collider->shape == "mesh" || c.collider->shape == "convex")) {
                    collision_keys.push_back(c.mesh_renderer->mesh);
                }
            }
            if (c.diegetic_screen) {
                screens = true;
                if (screen_font.empty()) screen_font = c.diegetic_screen->font;
            }
            labels |= c.forensic_overlay.has_value();
            if (c.skinned_character && c.skinned_character->enabled) characters.push_back(c.skinned_character->character);
            if (c.foliage_field && c.foliage_field->visible) {
                for (const ecs::FoliageSpecies& sp : c.foliage_field->species) {
                    add_model(sp.mesh);
                    add_model(sp.lod1_mesh);
                }
            }
        }
    }
    std::ranges::sort(materials);
    materials.erase(std::ranges::unique(materials).begin(), materials.end());
    std::unordered_set<std::string> textures = req.resident_textures;
    for (const std::string& m : materials) {
        for (detail::MaterialTextureUse& t : detail::material_texture_uses(req.scene_dir, m)) {
            if (textures.insert(detail::texture_cache_key(t.path, t.srgb, t.cutout)).second) {
                out.units.push_back({.model = {}, .texture = std::move(t)});
            }
        }
    }
    if (!req.gpu) out.units.clear();
    // Results stay in the process-wide atlas cache; a missing font is reported by the consumer.
    if (req.gpu && screens) (void)detail::terminal_font_atlas(detail::screen_font_file(req.scene_dir, screen_font));
    if (req.gpu && labels) (void)detail::terminal_font_atlas({});
#ifdef YR_RUNTIME_HAS_PHASE3
    for (const std::string& rel : characters) {
        const auto file = req.scene_dir / detail::path_from_utf8(rel);
        const std::string key = detail::path_to_utf8(file.lexically_normal());
        if (req.gpu && !rel.empty() && !out.characters.contains(key)) {
            out.characters.emplace(key, animation::load_character_asset(file.lexically_normal()));
        }
    }
    if (req.physics) {
        for (const std::string& key : collision_keys) {
            if (!out.collision.contains(key)) out.collision.emplace(key, detail::load_collision_model(req.scene_dir, key));
        }
    }
#endif
}

[[nodiscard]] std::shared_ptr<LevelPackage> build_package(const PackageRequest& req) {
    const auto t0 = Clock::now();
    auto out = std::make_shared<LevelPackage>();
    try {
        std::ifstream file(req.scene_path, std::ios::binary);
        if (!file) {
            out->error = "Cannot read " + detail::path_to_utf8(req.scene_path);
            return out;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        auto doc = ecs::parse_scene_document(text);
        if (!doc) {
            out->error = describe(doc.error());
            return out;
        }
        out->doc = std::move(*doc);
        collect_units(req, *out);
        out->ok = true;
    } catch (const std::exception& e) {
        out->error = std::string("Level preparation threw: ") + e.what();
    }
    out->ms = ms_since(t0);
    return out;
}

[[nodiscard]] std::shared_ptr<PreparedUnit> decode_unit(const LevelUnit& unit, const std::filesystem::path& scene_dir,
                                                        std::unordered_set<std::string> cached) {
    auto out = std::make_shared<PreparedUnit>();
    out->unit = unit;
    try {
        if (!unit.model.empty()) {
            out->model = prepare_model(scene_dir, unit.model, std::move(cached));
        } else {
            out->texture = decode_material_texture(unit.texture.path, unit.texture.srgb, unit.texture.cutout);
        }
    } catch (const std::exception& e) { // loaded on first use instead
        log_warn("World stream: '" + unit.label() + "' not prepared: " + e.what());
    }
    return out;
}

} // namespace

void EngineRuntime::Impl::WorldStreamRuntimeDeleter::operator()(WorldStreamRuntime* p) const noexcept { delete p; }

EngineRuntime::Impl::WorldStreamRuntime& EngineRuntime::Impl::ensure_world_stream() {
    if (!world_stream) world_stream.reset(new WorldStreamRuntime());
    return *world_stream;
}

std::string EngineRuntime::level_id_of(const std::filesystem::path& scene_path) {
    std::string name = detail::path_to_utf8(scene_path.filename());
    if (const auto dot = name.find('.'); dot != std::string::npos) name.resize(dot);
    const std::string folder = detail::path_to_utf8(scene_path.parent_path().filename());
    return folder.empty() ? name : folder + "/" + name;
}

Result<u64> EngineRuntime::begin_scene_transition(const world_stream::TransitionDesc& desc) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "EngineRuntime must be initialized before begin_scene_transition().");
    }
    Impl& im = *impl_;
    if (!im.device) {
        // The transition advances with rendered frames; without a device there is nothing to hide.
        return make_error(ErrorCode::UnsupportedFeature, "Scene transitions need a GPU device; use load_scene_file().");
    }
    const std::filesystem::path path = detail::path_from_utf8(desc.scene_path);
    std::error_code ec;
    if (!desc.scene_path.empty() && !std::filesystem::is_regular_file(path, ec)) {
        return make_error(ErrorCode::NotFound, "Scene file not found.", desc.scene_path);
    }
    if (desc.cover == CoverMode::Door && !desc.door.empty() &&
        detail::find_scene_entity<ecs::PressureDoor>(im.world, desc.door) == 0) {
        return make_error(ErrorCode::NotFound, "TransitionDesc.door is not a PressureDoor of this scene.", desc.door);
    }
    if (!desc.anchor.empty() && detail::find_scene_entity<ecs::Transform>(im.world, desc.anchor) == 0) {
        return make_error(ErrorCode::NotFound, "TransitionDesc.anchor is not in this scene.", desc.anchor);
    }
    Impl::WorldStreamRuntime& ws = im.ensure_world_stream();
    auto id = ws.tracker.begin(desc, detail::path_to_utf8(im.active_scene_path));
    if (!id) return id;

    im.drop_world_stream_load();
    ws.stats = {.swaps = ws.stats.swaps, .compute_prewarm = ws.stats.compute_prewarm};
    ws.scene_path = path;
    ws.scene_dir = path.has_parent_path() ? path.parent_path() : std::filesystem::current_path(ec);
    ws.last_update = Clock::now();
    PackageRequest req{.scene_path = ws.scene_path, .scene_dir = ws.scene_dir, .gpu = im.pbr_initialized,
                       .physics = im.config.enable_physics};
    for (const auto& [key, model] : im.mesh_cache) req.resident_models.emplace(key, model.source_stamp);
    for (const auto& [key, tex] : im.texture_cache) req.resident_textures.insert(key);
    ws.package_job = std::async(std::launch::async, [req = std::move(req)] { return build_package(req); });
    if (!ws.prewarm_done && !ws.prewarm_job.valid() && im.config.compute_pipeline_journal) {
        ws.prewarm_job = std::async(std::launch::async, [dev = im.device.get(), cancel = &ws.cancel_prewarm] {
            return dev->prewarm_compute_pipelines(cancel);
        });
    }
    return id;
}

bool EngineRuntime::cancel_scene_transition() {
    if (!impl_ || !impl_->world_stream || !impl_->world_stream->tracker.cancel()) return false;
    impl_->drop_world_stream_load();
    return true;
}

world_stream::TransitionStatus EngineRuntime::scene_transition() const {
    return impl_ && impl_->world_stream ? impl_->world_stream->tracker.status() : world_stream::TransitionStatus{};
}

std::vector<world_stream::TransitionEvent> EngineRuntime::scene_transition_events(u64 after_sequence) const {
    if (!impl_ || !impl_->world_stream) return {};
    return impl_->world_stream->tracker.events_after(after_sequence);
}

world_stream::PersistentWorld& EngineRuntime::persistent_world() { return impl_->ensure_world_stream().persistent; }

WorldStreamStats EngineRuntime::world_stream_stats() const {
    if (!impl_ || !impl_->world_stream) return {};
    WorldStreamStats s = impl_->world_stream->stats;
    s.deferred = impl_->world_stream->graveyard.stats();
    return s;
}

/// Abandons whatever is loading. Models already uploaded go to the deferred queue; textures stay
/// in the shared cache (the live level may have picked them up) until the next swap sweeps them.
void EngineRuntime::Impl::drop_world_stream_load() {
    WorldStreamRuntime& ws = *world_stream;
    if (ws.package_job.valid()) ws.dead_packages.push_back(std::move(ws.package_job));
    for (auto& f : ws.in_flight) ws.dead_units.push_back(std::move(f));
    ws.in_flight.clear();
    ws.package.reset();
    ws.uploading.reset();
    ws.launched = ws.decoded = ws.uploaded = 0;
    const u64 now = device ? device->last_submission_id() : 0u;
    for (auto& [key, model] : ws.staged_models) {
        for (const CachedGpuMesh& mesh : model.meshes) {
            ws.graveyard.retire(mesh.vb, now);
            ws.graveyard.retire(mesh.ib, now);
        }
    }
    ws.staged_models.clear();
    ws.swap_step = WorldStreamRuntime::SwapStep::Validate;
    ws.swapped = false;
    ws.rollback_json.clear();
    texture_touch = nullptr;
#ifdef YR_RUNTIME_HAS_PHASE3
    character_prefetch.clear(); // consumed by the first frames of the new level
#endif
}

void EngineRuntime::Impl::supersede_world_stream() {
    if (!world_stream || !world_stream->tracker.status().active) return;
    if (!world_stream->tracker.cancel()) world_stream->tracker.fail("Another scene was loaded.");
    drop_world_stream_load();
}

void EngineRuntime::Impl::release_world_stream() {
    if (!world_stream) return;
    WorldStreamRuntime& ws = *world_stream;
    if (ws.tracker.status().active && !ws.tracker.cancel()) ws.tracker.fail("The runtime shut down.");
    drop_world_stream_load();
    ws.cancel_prewarm = true;
    if (ws.prewarm_job.valid()) ws.prewarm_job.wait();
    ws.prewarm_job = {};
    ws.cancel_prewarm = false;
    ws.prewarm_done = false; // a new device starts with an empty in-memory cache
    ws.dead_packages.clear();
    ws.dead_units.clear();
    ws.cpu_frees.clear();
    if (device) ws.graveyard.flush(*device);
    ws.registry.clear();
}

void EngineRuntime::Impl::launch_world_stream_jobs() {
    WorldStreamRuntime& ws = *world_stream;
    if (!ws.package) return;
    while (ws.in_flight.size() < kMaxInFlight && ws.launched < ws.package->units.size()) {
        std::unordered_set<std::string> cached;
        for (const auto& [key, tex] : texture_cache) cached.insert(key);
        ws.in_flight.push_back(std::async(std::launch::async, decode_unit, ws.package->units[ws.launched++],
                                          ws.scene_dir, std::move(cached)));
    }
}

void EngineRuntime::Impl::upload_world_stream_units() {
    WorldStreamRuntime& ws = *world_stream;
    const auto t0 = Clock::now();
    const f64 budget = static_cast<f64>(ws.tracker.desc().upload_budget_ms);
    u32 steps = 0;
    // At least one step per frame, so a zero budget still finishes.
    while (steps == 0 || ms_since(t0) < budget) {
        if (!ws.uploading) {
            if (ws.in_flight.empty() || !is_ready(ws.in_flight.front())) break;
            ws.uploading = ws.in_flight.front().get();
            ws.in_flight.pop_front();
            ++ws.decoded;
            ws.tracker.set_current(ws.uploading->unit.label());
        }
        PreparedUnit& u = *ws.uploading;
        ++steps;
        if (u.model) {
            if (upload_next_texture(*u.model)) continue; // one texture per step, then the buffers
            // The staged map stands in for mesh_cache, so the live level never sees the new models.
            std::swap(mesh_cache, ws.staged_models);
            auto r = upload_prepared_model(*u.model);
            std::swap(mesh_cache, ws.staged_models);
            if (!r) log_warn("World stream upload failed for '" + u.unit.model + "': " + describe(r.error()));
        } else if (!u.texture.empty()) {
            const std::string key = detail::texture_cache_key(u.unit.texture.path, u.unit.texture.srgb, u.unit.texture.cutout);
            if (!texture_cache.contains(key)) (void)upload_texture_mips(key, u.unit.label(), u.texture);
        }
        ws.uploading.reset();
        ++ws.uploaded;
    }
    if (steps > 0) ws.stats.upload_ms_max = (std::max)(ws.stats.upload_ms_max, ms_since(t0));
}

void EngineRuntime::Impl::update_world_stream() {
    if (!world_stream || !device) return;
    WorldStreamRuntime& ws = *world_stream;
    (void)ws.graveyard.collect(*device);
    std::erase_if(ws.dead_packages, [](const auto& f) { return is_ready(f); });
    std::erase_if(ws.dead_units, [](const auto& f) { return is_ready(f); });
    std::erase_if(ws.cpu_frees, [](const auto& f) { return is_ready(f); });
    if (is_ready(ws.prewarm_job)) {
        if (auto r = ws.prewarm_job.get()) {
            ws.stats.compute_prewarm = *r;
        } else {
            log_warn("Compute pipeline prewarm failed: " + describe(r.error()));
        }
        ws.prewarm_done = true;
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (ws.mixer_revision != ws.persistent.revision()) {
        ws.mixer_revision = ws.persistent.revision();
        const auto& mixer = ws.persistent.state().mixer;
        if (const auto it = mixer.find("master"); it != mixer.end() && audio_initialized) {
            audio_engine.set_master_volume(it->second);
        }
    }
#endif
    if (!ws.tracker.status().active) return;
    YR_PROFILE_SCOPE("update_world_stream");

    const auto now = Clock::now();
    const f32 dt = std::chrono::duration<f32>(now - ws.last_update).count();
    ws.last_update = now;
    const TransitionPhase before = ws.tracker.status().phase;
    const world_stream::TransitionDesc& desc = ws.tracker.desc();

    world_stream::TransitionSignals sig;
    if (before == TransitionPhase::Loading) {
        if (is_ready(ws.package_job)) {
            ws.package = ws.package_job.get();
            ws.stats.prepare_ms = ws.package->ms;
            if (!ws.package->ok) {
                ws.tracker.fail(ws.package->error);
                drop_world_stream_load();
                return;
            }
        }
        launch_world_stream_jobs();
        upload_world_stream_units();
        launch_world_stream_jobs();
        const bool prewarming = ws.prewarm_job.valid();
        if (ws.package) {
            // One extra unit each for the parsed scene and the compute prewarm.
            sig.units_total = static_cast<u32>(2 * ws.package->units.size() + 2);
            sig.units_done = static_cast<u32>(ws.decoded + ws.uploaded + 1 + (prewarming ? 0 : 1));
            sig.loaded = sig.units_done == sig.units_total;
        }
    }
    if (desc.cover == CoverMode::Door && (before == TransitionPhase::Covering ||
                                          (before == TransitionPhase::Loading && !desc.cover_after_load))) {
        // Repeated until shut: a scene.patch may re-create the door, a script may command it open.
        const u64 id = detail::find_scene_entity<ecs::PressureDoor>(world, desc.door);
        if (id != 0) {
            auto& door = flecs::entity(world.raw(), id).get_mut<ecs::PressureDoor>();
            sig.door_shut = door.state == "locked" && door.open_fraction <= 0.03f;
            door.command = sig.door_shut ? "" : "close";
        }
    }
    sig.swapped = ws.swapped;
    sig.frame_settled = last_stats.pipelines_created == 0 && last_stats.terrain_builds == 0 &&
                        last_stats.foliage_builds == 0 && last_stats.model_uploads == 0;

    const TransitionPhase phase = ws.tracker.update(dt, sig);
    if (phase == TransitionPhase::Swapping) {
        auto swapped = step_world_stream_swap();
        if (!swapped) {
            log_error("Scene transition failed: " + describe(swapped.error()));
            ws.tracker.fail(describe(swapped.error()));
        } else {
            ws.swapped = *swapped;
        }
    }
    if (phase == TransitionPhase::Warming) ++ws.stats.warm_frames;
    if (phase == TransitionPhase::Revealing && before == TransitionPhase::Warming) {
        sweep_level_textures();
        ++ws.stats.swaps;
        if (desc.cover == CoverMode::Door) {
            const std::string& door = desc.arrival_door.empty() ? desc.door : desc.arrival_door;
            if (const u64 id = detail::find_scene_entity<ecs::PressureDoor>(world, door); id != 0) {
                flecs::entity(world.raw(), id).get_mut<ecs::PressureDoor>().command = "open";
            }
        }
    }
    if (!ws.tracker.status().active) drop_world_stream_load();
}

} // namespace yr::runtime
