// Item 236 (Phase G1-c): scene transitions, loading half. Workers parse, decode and cook the next
// level; the render thread uploads the results under a per-frame budget.
#include "runtime_world_stream_state.hpp"

#include "yunreal/core/log.hpp"
#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/character_animator.hpp"
#endif
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace yr::runtime {

namespace {

using detail::is_ready;
using Clock = std::chrono::steady_clock;

/// Units decoded at once: bounds the decoded texture memory (a 4K texture with mips is ~85 MB).
constexpr usize kMaxInFlight = 3;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] std::string model_key(const std::string& mesh) {
    return mesh.empty() ? std::string("procedural://uv_sphere") : mesh;
}

void collect_units(const LevelPackageRequest& req, LevelPackage& out) {
    std::vector<std::string> materials;
    std::map<std::string, std::array<bool, 2>> collision_keys; // {mesh, convex} shapes wanted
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
                    collision_keys[c.mesh_renderer->mesh][c.collider->shape == "convex" ? 1 : 0] = true;
                }
            }
            if (c.diegetic_screen) {
                screens = true;
                if (screen_font.empty()) screen_font = c.diegetic_screen->font;
            }
            labels |= c.forensic_overlay || c.forensic_scan || c.forensic_scannable || c.forensic_hologram;
            if (c.skinned_character && c.skinned_character->enabled) characters.push_back(c.skinned_character->character);
            if (c.foliage_field && c.foliage_field->visible) {
                for (const ecs::FoliageSpecies& sp : c.foliage_field->species) {
                    add_model(sp.mesh);
                    add_model(sp.lod1_mesh);
                    out.foliage_meshes.insert({sp.mesh, sp.lod1_mesh});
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
        for (const auto& [key, kinds] : collision_keys) {
            auto src = detail::load_collision_model(req.scene_dir, key);
            if (src) physics::cook_mesh_colliders(*src, kinds[0], kinds[1]);
            out.collision.emplace(key, std::move(src));
        }
    }
#endif
}

} // namespace

std::shared_ptr<LevelPackage> build_level_package(const LevelPackageRequest& req) {
    const auto t0 = Clock::now();
    auto out = std::make_shared<LevelPackage>();
    try {
        std::string text = req.scene_json;
        if (text.empty()) {
            std::ifstream file(req.scene_path, std::ios::binary);
            if (!file) {
                out->error = "Cannot read " + detail::path_to_utf8(req.scene_path);
                return out;
            }
            text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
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

namespace {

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

/// First Terrain of the level (the one that is rendered) with its transform and foliage.
struct TerrainRefs {
    ecs::Transform transform;
    const ecs::Terrain* terrain = nullptr;
    const ecs::FoliageField* foliage = nullptr;
};
[[nodiscard]] TerrainRefs find_terrain(const ecs::SceneDocument& doc) {
    for (const ecs::SceneEntityDesc& e : doc.entities) {
        if (e.components && e.components->terrain) {
            return {.transform = e.components->transform.value_or(ecs::Transform{}), .terrain = &*e.components->terrain,
                    .foliage = e.components->foliage_field ? &*e.components->foliage_field : nullptr};
        }
    }
    return {};
}

/// A worker body: a throwing decode leaves its result empty and the new level builds it itself.
template <class Fn>
[[nodiscard]] std::future<void> run_job(const char* what, Fn fn) {
    return std::async(std::launch::async, [what, fn = std::move(fn)]() mutable {
        try {
            fn();
        } catch (const std::exception& e) {
            log_warn(std::string("World stream: ") + what + " not prepared: " + e.what());
        }
    });
}

} // namespace

/// Seconds of CPU work for a large outdoor level: terrain images, foliage scatter.
void EngineRuntime::Impl::launch_world_stream_level_jobs() {
    WorldStreamRuntime& ws = *world_stream;
    if (!pbr_initialized) return;
    const TerrainRefs refs = find_terrain(ws.package->doc);
    if (refs.terrain == nullptr) return;
    const std::shared_ptr<LevelPackage> pkg = ws.package; // keeps the components alive
    ws.terrain = std::make_shared<TerrainPrefetch>();
    ws.terrain->signature = detail::terrain_signature(ws.scene_dir, *refs.terrain);
    const bool bc = refs.terrain->compress_layers && device->capabilities().bc_compression_supported;
    ws.level_jobs.push_back(run_job("terrain", [pkg, refs, bc, out = ws.terrain, dir = ws.scene_dir] {
        out->cpu = detail::prepare_terrain_cpu(dir, *refs.terrain, bc);
    }));
#ifdef YR_RUNTIME_HAS_PHASE3
    if (config.enable_physics && refs.terrain->generate_collider) {
        ws.level_jobs.push_back(run_job("terrain collider", [pkg, refs, out = ws.terrain, dir = ws.scene_dir] {
            auto heights = detail::load_terrain_heights(dir, *refs.terrain);
            if (!heights) return; // reported by the physics provider
            auto src = detail::make_heightfield_source(*refs.terrain, std::move(*heights));
            if (physics::cook_heightfield(*src, *refs.terrain)) out->collider = std::move(src);
        }));
    }
#endif
    if (refs.foliage == nullptr) return;
    ws.foliage = std::make_shared<detail::FoliagePrefetch>();
    ws.foliage->signature = detail::foliage_signature(ws.scene_dir, refs.transform, *refs.terrain, *refs.foliage);
    ws.level_jobs.push_back(run_job("foliage scatter", [pkg, refs, out = ws.foliage, dir = ws.scene_dir] {
        if (auto r = detail::prepare_foliage_scatter(dir, refs.transform, *refs.terrain, *refs.foliage)) {
            out->scatter = std::move(*r);
        }
    }));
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
            if (ws.in_flight.empty() || !is_ready(ws.in_flight.front())) {
                // Nothing decoded yet: the terrain textures use the time, one mip per step.
                if (!ws.terrain || ws.terrain->uploaded || !std::ranges::all_of(ws.level_jobs, is_ready<void>) ||
                    !ws.terrain->cpu || !*ws.terrain->cpu) {
                    break;
                }
                ++steps;
                ws.tracker.set_current("terrain");
                if (auto r = upload_terrain_step(*ws.terrain); !r) {
                    log_warn("World stream: terrain upload failed: " + describe(r.error()));
                    ws.terrain->cpu = std::unexpected(r.error()); // reported again by update_terrain_render()
                    break;
                }
                continue;
            }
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
            if (!r) {
                log_warn("World stream upload failed for '" + u.unit.model + "': " + describe(r.error()));
            } else if (const auto it = ws.staged_models.find(u.unit.model);
                       ws.foliage && it != ws.staged_models.end() && ws.package->foliage_meshes.contains(it->first)) {
                ws.mesh_jobs.push_back(run_job("foliage mesh", [out = &ws.foliage->meshes[it->first], keep = ws.foliage,
                                                                model = &it->second] {
                    *out = detail::prepare_foliage_mesh_cpu(*model);
                }));
            }
        } else if (!u.texture.empty()) {
            const std::string key = detail::texture_cache_key(u.unit.texture.path, u.unit.texture.srgb, u.unit.texture.cutout);
            if (!texture_cache.contains(key)) (void)upload_texture_mips(key, u.unit.label(), u.texture);
        }
        ws.uploading.reset();
        ++ws.uploaded;
    }
    if (steps > 0) ws.stats.upload_ms_max = (std::max)(ws.stats.upload_ms_max, ms_since(t0));
}

} // namespace yr::runtime
