// ECR-G09 World Partition worker half: reads one `cell_<x>_<z>.yun.cell.json`, prefixes its ids,
// strips components a streamed cell may not carry, prepares its models (glTF + decoded mips) and
// cooks its mesh/convex collision shapes. Runs on JobSystem workers: no ECS or RHI access.
#include "runtime_streaming.hpp"

#include "yunreal/ecs/scene_codec.hpp"

#include <exception>
#include <fstream>
#include <iterator>

namespace yr::runtime::streaming {

namespace {

/// Static Collider: no RigidBody, or a "static" one.
[[nodiscard]] bool is_static_body(const ecs::SceneComponents& c) {
    return !c.rigid_body.has_value() || c.rigid_body->motion_type == "static";
}

/// Keeps Transform, MeshRenderer, static Collider (+ static RigidBody), PointLight, AudioSource
/// and Decal; everything else is removed and reported.
void filter_components(const std::string& id, ecs::SceneComponents& c, std::vector<std::string>& stripped) {
    auto drop = [&](auto& opt, const char* name) {
        if (opt.has_value()) {
            opt.reset();
            stripped.push_back(id + ": " + name);
        }
    };
    if (!is_static_body(c)) {
        drop(c.rigid_body, "dynamic RigidBody");
        drop(c.collider, "Collider of a dynamic body");
    }
    drop(c.script, "Script");
    drop(c.camera, "Camera");
    drop(c.directional_light, "DirectionalLight");
    drop(c.sky_atmosphere, "SkyAtmosphere");
    drop(c.post_process_volume, "PostProcessVolume");
    drop(c.audio_listener, "AudioListener");
    drop(c.animation_player, "AnimationPlayer");
    drop(c.particle_emitter, "ParticleEmitter");
    drop(c.vfx_effect, "VfxEffect");
    drop(c.character_controller, "CharacterController");
    drop(c.terrain, "Terrain");
    drop(c.foliage_field, "FoliageField");
    drop(c.grass_field, "GrassField");
    drop(c.wind_settings, "WindSettings");
    drop(c.surface_wetness, "SurfaceWetness");
    drop(c.water_surface, "WaterSurface");
    drop(c.world_partition, "WorldPartition");
}

[[nodiscard]] std::string mesh_key(const ecs::MeshRenderer& mr) {
    return mr.mesh.empty() ? std::string("procedural://uv_sphere") : mr.mesh;
}

/// Entity indices grouped by their in-document root (doc order), batched to >= kBatch entities:
/// a hierarchy never spans two batches, so every parent exists when its children are created.
[[nodiscard]] std::vector<std::vector<usize>> family_batches(const ecs::SceneDocument& doc) {
    constexpr usize kBatch = 16;
    std::unordered_map<std::string, usize> index_of;
    for (usize i = 0; i < doc.entities.size(); ++i) {
        index_of.emplace(doc.entities[i].id, i);
    }
    auto root_of = [&](usize i) {
        for (usize guard = 0; guard < doc.entities.size(); ++guard) {
            const auto& parent = doc.entities[i].parent;
            const auto it = parent ? index_of.find(*parent) : index_of.end();
            if (it == index_of.end()) {
                break;
            }
            i = it->second;
        }
        return i;
    };
    std::vector<usize> root_order;
    std::unordered_map<usize, std::vector<usize>> families;
    for (usize i = 0; i < doc.entities.size(); ++i) {
        const usize r = root_of(i);
        auto [it, inserted] = families.try_emplace(r);
        if (inserted) {
            root_order.push_back(r);
        }
        it->second.push_back(i);
    }
    std::vector<std::vector<usize>> batches;
    for (const usize r : root_order) {
        if (batches.empty() || batches.back().size() >= kBatch) {
            batches.emplace_back();
        }
        auto& fam = families[r];
        batches.back().insert(batches.back().end(), fam.begin(), fam.end());
    }
    return batches;
}

void prepare(const CellLoadRequest& req, CellPayload& out) {
    std::ifstream ifs(req.file, std::ios::in | std::ios::binary);
    if (!ifs) {
        out.error = "missing cell file " + detail::path_to_utf8(req.file);
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto doc = ecs::parse_scene_document(text);
    if (!doc) {
        out.error = "corrupt cell file " + detail::path_to_utf8(req.file) + ": " + doc.error().message;
        return;
    }
    const std::string prefix = cell_prefix(req.coord);
    std::unordered_set<std::string> keys;
    std::vector<std::pair<std::string, bool>> collision_keys; // (mesh key, convex)
    for (ecs::SceneEntityDesc& e : doc->entities) {
        e.id = prefix + e.id;
        if (e.parent) {
            e.parent = prefix + *e.parent;
        }
        for (auto* comps : {&e.components, &e.overrides}) {
            if (!comps->has_value()) {
                continue;
            }
            filter_components(e.id, **comps, out.stripped);
            const ecs::SceneComponents& c = **comps;
            if (c.mesh_renderer && c.mesh_renderer->visible && keys.insert(mesh_key(*c.mesh_renderer)).second) {
                out.model_keys.push_back(mesh_key(*c.mesh_renderer));
            }
            if (c.collider && c.mesh_renderer && (c.collider->shape == "mesh" || c.collider->shape == "convex")) {
                collision_keys.emplace_back(c.mesh_renderer->mesh, c.collider->shape == "convex");
            }
        }
    }
    doc->settings.reset(); // a cell never changes scene settings
    out.batches = family_batches(*doc);
    out.doc = std::move(*doc);
    if (req.prepare_gpu) {
        std::unordered_set<std::string> textures = req.resident_textures;
        for (const std::string& key : out.model_keys) {
            if (!req.resident_models.contains(key)) {
                out.models.push_back(prepare_model(req.scene_dir, key, textures));
            }
        }
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (req.physics != nullptr) {
        for (const auto& [key, convex] : collision_keys) {
            if (auto src = detail::load_collision_model(req.scene_dir, key)) {
                (void)req.physics->prepare_mesh_shape(key, *src, convex); // failure: built on sync
            }
        }
    }
#endif
    out.ok = true;
}

} // namespace

std::string cell_prefix(CellCoord coord) {
    return "c" + std::to_string(coord.first) + "_" + std::to_string(coord.second) + "__";
}

std::shared_ptr<CellPayload> load_cell(const CellLoadRequest& request) {
    auto out = std::make_shared<CellPayload>();
    out->coord = request.coord;
    out->generation = request.generation;
    try {
        prepare(request, *out);
    } catch (const std::exception& e) {
        out->ok = false;
        out->error = std::string("cell load threw: ") + e.what();
    } catch (...) {
        out->ok = false;
        out->error = "cell load threw an unknown exception";
    }
    return out;
}

} // namespace yr::runtime::streaming
