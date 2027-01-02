#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/core/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/patch.hpp>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace yr::ecs {

/// Position of an entity in the document it was loaded from. flecs recycles ids when a patch
/// rebuilds the world, so saving by id would reorder "entities" and break index JSON pointers.
struct SceneEntityOrder {
    u32 index = 0;
};

namespace {

void apply_components(flecs::entity e, const SceneComponents& sc) {
    if (sc.transform.has_value()) {
        e.set<Transform>(*sc.transform);
    }
    if (sc.camera.has_value()) {
        e.set<Camera>(*sc.camera);
    }
    if (sc.mesh_renderer.has_value()) {
        e.set<MeshRenderer>(*sc.mesh_renderer);
    }
    if (sc.portrait_person.has_value()) {
        e.set<PortraitPerson>(*sc.portrait_person);
    }
    if (sc.directional_light.has_value()) {
        e.set<DirectionalLight>(*sc.directional_light);
    }
    if (sc.point_light.has_value()) {
        e.set<PointLight>(*sc.point_light);
    }
    if (sc.script.has_value()) {
        e.set<ScriptComponent>(*sc.script);
    }
    if (sc.sky_atmosphere.has_value()) {
        e.set<SkyAtmosphere>(*sc.sky_atmosphere);
    }
    if (sc.post_process_volume.has_value()) {
        e.set<PostProcessVolume>(*sc.post_process_volume);
    }
    if (sc.rigid_body.has_value()) {
        e.set<RigidBody>(*sc.rigid_body);
    }
    if (sc.collider.has_value()) {
        e.set<Collider>(*sc.collider);
    }
    if (sc.audio_source.has_value()) {
        e.set<AudioSource>(*sc.audio_source);
    }
    if (sc.audio_listener.has_value()) {
        e.set<AudioListener>(*sc.audio_listener);
    }
    if (sc.reverb_zone.has_value()) {
        e.set<ReverbZone>(*sc.reverb_zone);
    }
    if (sc.ambient_layer.has_value()) {
        e.set<AmbientLayer>(*sc.ambient_layer);
    }
    if (sc.ambient_one_shot.has_value()) {
        e.set<AmbientOneShot>(*sc.ambient_one_shot);
    }
    if (sc.animation_player.has_value()) {
        e.set<AnimationPlayer>(*sc.animation_player);
    }
    if (sc.particle_emitter.has_value()) {
        e.set<ParticleEmitter>(*sc.particle_emitter);
    }
    if (sc.character_controller.has_value()) {
        e.set<CharacterController>(*sc.character_controller);
    }
    if (sc.terrain.has_value()) {
        e.set<Terrain>(*sc.terrain);
    }
    if (sc.foliage_field.has_value()) {
        e.set<FoliageField>(*sc.foliage_field);
    }
    if (sc.grass_field.has_value()) {
        e.set<GrassField>(*sc.grass_field);
    }
    if (sc.wind_settings.has_value()) {
        e.set<WindSettings>(*sc.wind_settings);
    }
    if (sc.surface_wetness.has_value()) {
        e.set<SurfaceWetness>(*sc.surface_wetness);
    }
    if (sc.water_surface.has_value()) {
        e.set<WaterSurface>(*sc.water_surface);
    }
    if (sc.waterfall.has_value()) {
        e.set<Waterfall>(*sc.waterfall);
    }
    if (sc.world_partition.has_value()) {
        e.set<WorldPartition>(*sc.world_partition);
    }
    if (sc.decal.has_value()) {
        e.set<Decal>(*sc.decal);
    }
    if (sc.local_fog_volume.has_value()) {
        e.set<LocalFogVolume>(*sc.local_fog_volume);
    }
    if (sc.vfx_effect.has_value()) {
        e.set<VfxEffect>(*sc.vfx_effect);
    }
    if (sc.light_shaft.has_value()) {
        e.set<LightShaft>(*sc.light_shaft);
    }
    if (sc.surface_fx.has_value()) {
        e.set<SurfaceFx>(*sc.surface_fx);
    }
    if (sc.render_style.has_value()) {
        e.set<RenderStyle>(*sc.render_style);
    }
    if (sc.screen_fx.has_value()) {
        e.set<ScreenFx>(*sc.screen_fx);
    }
    if (sc.weather.has_value()) {
        e.set<Weather>(*sc.weather);
    }
    if (sc.interactable.has_value()) {
        e.set<Interactable>(*sc.interactable);
    }
    if (sc.interactor.has_value()) {
        e.set<Interactor>(*sc.interactor);
    }
    if (sc.impact_audio.has_value()) {
        e.set<ImpactAudio>(*sc.impact_audio);
    }
    if (sc.hydraulic_piston.has_value()) {
        e.set<HydraulicPiston>(*sc.hydraulic_piston);
    }
    if (sc.pressure_door.has_value()) {
        e.set<PressureDoor>(*sc.pressure_door);
    }
    if (sc.cable.has_value()) {
        e.set<Cable>(*sc.cable);
    }
    if (sc.diegetic_screen.has_value()) {
        e.set<DiegeticScreen>(*sc.diegetic_screen);
    }
    if (sc.ai_navigation.has_value()) {
        e.set<AiNavigation>(*sc.ai_navigation);
    }
    if (sc.ai_director.has_value()) {
        e.set<AiDirector>(*sc.ai_director);
    }
    if (sc.ai_stalker.has_value()) {
        e.set<AiStalker>(*sc.ai_stalker);
    }
    if (sc.skinned_character.has_value()) {
        e.set<SkinnedCharacter>(*sc.skinned_character);
    }
    if (sc.vat_crowd.has_value()) {
        e.set<VatCrowd>(*sc.vat_crowd);
    }
    if (sc.forensic_scan.has_value()) {
        e.set<ForensicScan>(*sc.forensic_scan);
    }
    if (sc.forensic_scannable.has_value()) {
        e.set<ForensicScannable>(*sc.forensic_scannable);
    }
    if (sc.forensic_overlay.has_value()) {
        e.set<ForensicOverlay>(*sc.forensic_overlay);
    }
    if (sc.forensic_hologram.has_value()) {
        e.set<ForensicHologram>(*sc.forensic_hologram);
    }
    if (sc.forensic_timeline.has_value()) {
        e.set<ForensicTimeline>(*sc.forensic_timeline);
    }
    if (sc.destructible.has_value()) {
        e.set<Destructible>(*sc.destructible);
    }
    if (sc.voxel_volume.has_value()) {
        e.set<VoxelVolume>(*sc.voxel_volume);
    }
    if (sc.narrative_director.has_value()) {
        e.set<NarrativeDirector>(*sc.narrative_director);
    }
    if (sc.narrative_clue.has_value()) {
        e.set<NarrativeClue>(*sc.narrative_clue);
    }
    if (sc.camera_director.has_value()) {
        e.set<CameraDirector>(*sc.camera_director);
    }
    if (sc.camera_shot.has_value()) {
        e.set<CameraShot>(*sc.camera_shot);
    }
    if (sc.camera_rig.has_value()) {
        e.set<CameraRig>(*sc.camera_rig);
    }
    if (sc.greybox_telemetry.has_value()) {
        e.set<GreyboxTelemetry>(*sc.greybox_telemetry);
    }
    if (sc.trigger_volume.has_value()) {
        e.set<TriggerVolume>(*sc.trigger_volume);
    }
    if (sc.trigger_actor.has_value()) {
        e.set<TriggerActor>(*sc.trigger_actor);
    }
}

SceneComponents extract_entity_components(flecs::entity e,
                                          bool owned_only,
                                          bool& out_has_comps) {
    SceneComponents sc;
    out_has_comps = false;
    auto has_comp = [&]<typename T>() -> bool {
        return owned_only ? e.owns<T>() : e.has<T>();
    };
    if (has_comp.template operator()<Transform>()) {
        sc.transform = e.get<Transform>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Camera>()) {
        sc.camera = e.get<Camera>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<MeshRenderer>()) {
        sc.mesh_renderer = e.get<MeshRenderer>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<PortraitPerson>()) {
        sc.portrait_person = e.get<PortraitPerson>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<DirectionalLight>()) {
        sc.directional_light = e.get<DirectionalLight>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<PointLight>()) {
        sc.point_light = e.get<PointLight>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ScriptComponent>()) {
        sc.script = e.get<ScriptComponent>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<SkyAtmosphere>()) {
        sc.sky_atmosphere = e.get<SkyAtmosphere>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<PostProcessVolume>()) {
        sc.post_process_volume = e.get<PostProcessVolume>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<RigidBody>()) {
        sc.rigid_body = e.get<RigidBody>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Collider>()) {
        sc.collider = e.get<Collider>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AudioSource>()) {
        sc.audio_source = e.get<AudioSource>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AudioListener>()) {
        sc.audio_listener = e.get<AudioListener>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ReverbZone>()) {
        sc.reverb_zone = e.get<ReverbZone>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AmbientLayer>()) {
        sc.ambient_layer = e.get<AmbientLayer>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AmbientOneShot>()) {
        sc.ambient_one_shot = e.get<AmbientOneShot>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AnimationPlayer>()) {
        sc.animation_player = e.get<AnimationPlayer>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ParticleEmitter>()) {
        sc.particle_emitter = e.get<ParticleEmitter>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<CharacterController>()) {
        sc.character_controller = e.get<CharacterController>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Terrain>()) {
        sc.terrain = e.get<Terrain>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<FoliageField>()) {
        sc.foliage_field = e.get<FoliageField>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<GrassField>()) {
        sc.grass_field = e.get<GrassField>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<WindSettings>()) {
        sc.wind_settings = e.get<WindSettings>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<SurfaceWetness>()) {
        sc.surface_wetness = e.get<SurfaceWetness>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<WaterSurface>()) {
        sc.water_surface = e.get<WaterSurface>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Waterfall>()) {
        sc.waterfall = e.get<Waterfall>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<WorldPartition>()) {
        sc.world_partition = e.get<WorldPartition>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Decal>()) {
        sc.decal = e.get<Decal>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<LocalFogVolume>()) {
        sc.local_fog_volume = e.get<LocalFogVolume>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<LightShaft>()) {
        sc.light_shaft = e.get<LightShaft>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<SurfaceFx>()) {
        sc.surface_fx = e.get<SurfaceFx>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<RenderStyle>()) {
        sc.render_style = e.get<RenderStyle>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ScreenFx>()) {
        sc.screen_fx = e.get<ScreenFx>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Weather>()) {
        sc.weather = e.get<Weather>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Interactable>()) {
        sc.interactable = e.get<Interactable>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Interactor>()) {
        sc.interactor = e.get<Interactor>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ImpactAudio>()) {
        sc.impact_audio = e.get<ImpactAudio>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<HydraulicPiston>()) {
        sc.hydraulic_piston = e.get<HydraulicPiston>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<PressureDoor>()) {
        sc.pressure_door = e.get<PressureDoor>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Cable>()) {
        sc.cable = e.get<Cable>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<DiegeticScreen>()) {
        sc.diegetic_screen = e.get<DiegeticScreen>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AiNavigation>()) {
        sc.ai_navigation = e.get<AiNavigation>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AiDirector>()) {
        sc.ai_director = e.get<AiDirector>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<AiStalker>()) {
        sc.ai_stalker = e.get<AiStalker>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<SkinnedCharacter>()) {
        sc.skinned_character = e.get<SkinnedCharacter>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<VatCrowd>()) {
        sc.vat_crowd = e.get<VatCrowd>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ForensicScan>()) {
        sc.forensic_scan = e.get<ForensicScan>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ForensicScannable>()) {
        sc.forensic_scannable = e.get<ForensicScannable>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ForensicOverlay>()) {
        sc.forensic_overlay = e.get<ForensicOverlay>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ForensicHologram>()) {
        sc.forensic_hologram = e.get<ForensicHologram>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<ForensicTimeline>()) {
        sc.forensic_timeline = e.get<ForensicTimeline>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<Destructible>()) {
        sc.destructible = e.get<Destructible>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<VoxelVolume>()) {
        sc.voxel_volume = e.get<VoxelVolume>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<NarrativeDirector>()) {
        sc.narrative_director = e.get<NarrativeDirector>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<NarrativeClue>()) {
        sc.narrative_clue = e.get<NarrativeClue>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<CameraDirector>()) {
        sc.camera_director = e.get<CameraDirector>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<CameraShot>()) {
        sc.camera_shot = e.get<CameraShot>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<CameraRig>()) {
        sc.camera_rig = e.get<CameraRig>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<GreyboxTelemetry>()) {
        sc.greybox_telemetry = e.get<GreyboxTelemetry>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<TriggerVolume>()) {
        sc.trigger_volume = e.get<TriggerVolume>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<TriggerActor>()) {
        sc.trigger_actor = e.get<TriggerActor>();
        out_has_comps = true;
    }
    if (has_comp.template operator()<VfxEffect>()) {
        sc.vfx_effect = e.get<VfxEffect>();
        out_has_comps = true;
    }
    return sc;
}

flecs::entity ensure_tag_scope(World& world) {
    flecs::entity yr_mod = world.raw().entity("yr");
    yr_mod.add(flecs::Module);
    flecs::entity scope = yr_mod.lookup("yr_tags");
    if (!scope.is_valid()) {
        scope = world.raw().entity();
        scope.child_of(yr_mod);
        scope.add(flecs::Module);
        scope.set_name("yr_tags");
    }
    return scope;
}

std::vector<std::string> collect_entity_tags(const World& world, flecs::entity e) {
    std::vector<std::string> tags;
    flecs::entity tag_scope = world.raw().lookup("::yr::yr_tags");
    if (!tag_scope.is_valid()) {
        return tags;
    }
    e.each([&](flecs::id id) {
        if (id.is_entity()) {
            flecs::entity tag_ent = id.entity();
            if (tag_ent.is_valid() && tag_ent.parent() == tag_scope) {
                const char* tname = tag_ent.name();
                if (tname && tname[0] != '\0') {
                    tags.emplace_back(tname);
                }
            }
        }
    });
    std::sort(tags.begin(), tags.end());
    return tags;
}

std::string to_lower_copy(std::string_view sv) {
    std::string result;
    result.reserve(sv.size());
    for (char c : sv) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return result;
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool is_valid_entity_id(std::string_view id) {
    if (id.empty()) {
        return false;
    }
    if (id == "yr" || id == "flecs" || id == "core" || id == "*" || id == "_") {
        return false;
    }
    if (id.starts_with("flecs.") || id.starts_with("yr.") || id.starts_with('$')) {
        return false;
    }
    if (id.find("::") != std::string_view::npos) {
        return false;
    }
    for (char c : id) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || c == '.' || c == '/' || c == '\\') {
            return false;
        }
    }
    return true;
}

Result<void> validate_scene_document_structure(
    const SceneDocument& doc,
    std::unordered_set<std::string_view>* out_ids = nullptr) {
    if (doc.version != "1.0") {
        return make_error(ErrorCode::SchemaValidationError,
                          "Unsupported scene version: " + doc.version);
    }

    std::unordered_set<std::string_view> seen_ids;
    seen_ids.reserve(doc.entities.size());
    std::unordered_map<std::string_view, std::string_view> parent_of;
    parent_of.reserve(doc.entities.size());

    for (const auto& entity_desc : doc.entities) {
        if (entity_desc.id.empty()) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Scene entity id cannot be empty");
        }
        if (!is_valid_entity_id(entity_desc.id)) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Scene entity id uses reserved name or invalid character: " +
                                  entity_desc.id);
        }
        if (!seen_ids.insert(entity_desc.id).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Duplicate entity id found in scene: " + entity_desc.id);
        }
        if (entity_desc.parent.has_value()) {
            if (entity_desc.parent->empty()) {
                return make_error(ErrorCode::SchemaValidationError,
                                  "Entity parent id cannot be empty: " + entity_desc.id);
            }
            parent_of.emplace(entity_desc.id, *entity_desc.parent);
        }
        if (entity_desc.prefab.has_value() && entity_desc.prefab->empty()) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Entity prefab id cannot be empty: " + entity_desc.id);
        }
    }

    // Detect parent cycles inside the document (including self-parenting).
    // 0 = unvisited, 1 = visiting, 2 = done
    std::unordered_map<std::string_view, int> visit_state;
    visit_state.reserve(doc.entities.size());
    for (const auto& entity_desc : doc.entities) {
        std::string_view cur = entity_desc.id;
        std::vector<std::string_view> path;
        while (true) {
            const int state = visit_state[cur];
            if (state == 2) {
                break;
            }
            if (state == 1) {
                return make_error(ErrorCode::SchemaValidationError,
                                  "Cycle detected in entity parent hierarchy involving: " +
                                      std::string(cur));
            }
            visit_state[cur] = 1;
            path.push_back(cur);
            auto it = parent_of.find(cur);
            if (it == parent_of.end()) {
                break;
            }
            cur = it->second;
        }
        for (std::string_view node : path) {
            visit_state[node] = 2;
        }
    }

    if (out_ids) {
        *out_ids = std::move(seen_ids);
    }
    return {};
}

} // namespace

Result<SceneDocument> parse_scene_document(std::string_view json_text) {
    // Windows editors and PowerShell's `-Encoding utf8` prepend a UTF-8 BOM; JSON parsers reject it.
    if (json_text.starts_with("\xEF\xBB\xBF")) {
        json_text.remove_prefix(3);
    }
    try {
        SceneDocument doc;
        auto ec = glz::read_json(doc, json_text);
        if (ec) {
            return make_error(ErrorCode::ParseError,
                              "Failed to parse scene JSON",
                              glz::format_error(ec, json_text));
        }
        if (auto val = validate_scene_document_structure(doc); !val) {
            return std::unexpected(val.error());
        }
        return doc;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Unexpected exception while parsing scene JSON", e.what());
    }
}

Result<SceneDocument> load_scene_json(World& world, std::string_view json_text) {
    auto doc = parse_scene_document(json_text);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    if (auto created = instantiate_scene_document(world, *doc); !created) {
        return std::unexpected(created.error());
    }
    return doc;
}

Result<std::vector<flecs::entity>> instantiate_scene_document(World& world, const SceneDocument& doc) {
    try {
        std::unordered_set<std::string_view> seen_ids;
        if (auto val = validate_scene_document_structure(doc, &seen_ids); !val) {
            return std::unexpected(val.error());
        }

        std::unordered_map<std::string_view, std::string_view> doc_parents;
        doc_parents.reserve(doc.entities.size());
        for (const auto& entity_desc : doc.entities) {
            if (entity_desc.parent.has_value()) {
                doc_parents.emplace(entity_desc.id, *entity_desc.parent);
            }
        }

        // Verify referenced parents and prefabs exist and do not form cycles across existing world entities.
        for (const auto& entity_desc : doc.entities) {
            if (entity_desc.parent.has_value()) {
                const auto& parent_id = *entity_desc.parent;
                if (!seen_ids.contains(parent_id) &&
                    !world.raw().lookup(parent_id.c_str()).is_valid()) {
                    return make_error(ErrorCode::NotFound,
                                      "Referenced parent entity not found: " + parent_id);
                }

                std::unordered_set<std::string> visited;
                visited.insert(entity_desc.id);
                std::string cur_id = parent_id;
                while (!cur_id.empty()) {
                    if (!visited.insert(cur_id).second) {
                        return make_error(
                            ErrorCode::SchemaValidationError,
                            "Cycle detected across existing world hierarchy involving: " + cur_id);
                    }
                    if (auto doc_it = doc_parents.find(cur_id); doc_it != doc_parents.end()) {
                        cur_id = std::string(doc_it->second);
                        continue;
                    }
                    auto existing = world.raw().lookup(cur_id.c_str());
                    if (!existing.is_valid()) {
                        break;
                    }
                    auto existing_parent = existing.parent();
                    if (!existing_parent.is_valid() || existing_parent.has(EcsModule)) {
                        break;
                    }
                    const char* pname = existing_parent.name();
                    if (!pname || pname[0] == '\0') {
                        break;
                    }
                    cur_id = pname;
                }
            }

            if (entity_desc.prefab.has_value()) {
                auto prefab = world.raw().lookup(entity_desc.prefab->c_str());
                if (!prefab.is_valid()) {
                    return make_error(ErrorCode::NotFound,
                                      "Referenced prefab entity not found: " +
                                          *entity_desc.prefab);
                }
            }
        }

        // Pass 1: Instantiate entities (parented children are created unnamed first to avoid root collisions)
        std::unordered_map<std::string, flecs::entity> created_entities;
        created_entities.reserve(doc.entities.size());
        std::vector<flecs::entity> created_in_order;
        created_in_order.reserve(doc.entities.size());
        for (const auto& entity_desc : doc.entities) {
            flecs::entity e = entity_desc.parent.has_value()
                                  ? world.raw().entity()
                                  : world.raw().entity(entity_desc.id.c_str());
            e.set<SceneEntityOrder>({static_cast<u32>(created_in_order.size())});
            created_entities[entity_desc.id] = e;
            created_in_order.push_back(e);
        }

        // Pass 2a: Wire ChildOf edges first so scoped lookup names resolve cleanly
        for (const auto& entity_desc : doc.entities) {
            if (!entity_desc.parent.has_value()) {
                continue;
            }
            auto e = created_entities[entity_desc.id];
            auto it = created_entities.find(*entity_desc.parent);
            if (it != created_entities.end()) {
                e.child_of(it->second);
            } else {
                auto p = world.raw().lookup(entity_desc.parent->c_str());
                if (p.is_valid()) {
                    e.child_of(p);
                }
            }
        }

        // Pass 2b: Apply leaf names, Name, prefab inheritance, tags, components, and overrides
        flecs::entity tag_scope;
        for (const auto& entity_desc : doc.entities) {
            auto e = created_entities[entity_desc.id];

            if (entity_desc.parent.has_value()) {
                std::string leaf_name = entity_desc.id;
                const std::string prefix = *entity_desc.parent + "__";
                if (entity_desc.id.starts_with(prefix) && entity_desc.id.size() > prefix.size()) {
                    leaf_name = entity_desc.id.substr(prefix.size());
                }
                e.set_name(leaf_name.c_str());
            }

            if (entity_desc.name.has_value()) {
                e.set<Name>({*entity_desc.name});
            } else {
                const char* cname = e.name();
                e.set<Name>({(cname && cname[0] != '\0') ? std::string(cname) : entity_desc.id});
            }

            if (entity_desc.prefab.has_value()) {
                auto prefab = world.raw().lookup(entity_desc.prefab->c_str());
                if (prefab.is_valid()) {
                    e.is_a(prefab);
                }
            }

            if (entity_desc.tags.has_value()) {
                for (const auto& tag : *entity_desc.tags) {
                    if (!tag.empty()) {
                        if (!tag_scope.is_valid()) {
                            tag_scope = ensure_tag_scope(world);
                        }
                        flecs::entity tag_ent = tag_scope.lookup(tag.c_str());
                        if (!tag_ent.is_valid()) {
                            tag_ent = world.raw().entity();
                            tag_ent.child_of(tag_scope);
                            tag_ent.set_name(tag.c_str());
                        }
                        e.add(tag_ent);
                    }
                }
            }

            if (entity_desc.components.has_value()) {
                apply_components(e, *entity_desc.components);
            }

            if (entity_desc.overrides.has_value()) {
                apply_components(e, *entity_desc.overrides);
            }
        }

        return created_in_order;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while loading scene JSON",
                          e.what());
    }
}

Result<SceneDocument> load_scene_file(World& world,
                                      const std::filesystem::path& scene_path) {
    try {
        std::error_code fs_ec;
        if (std::filesystem::is_directory(scene_path, fs_ec) ||
            (!std::filesystem::is_regular_file(scene_path, fs_ec) && !fs_ec)) {
            return make_error(ErrorCode::IoError,
                              "Scene path is not a regular file: " + path_to_utf8(scene_path));
        }

        std::ifstream file(scene_path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return make_error(ErrorCode::IoError,
                              "Failed to open scene file: " + path_to_utf8(scene_path));
        }
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (file.bad()) {
            return make_error(ErrorCode::IoError,
                              "Failed while reading scene file: " + path_to_utf8(scene_path));
        }
        return load_scene_json(world, text);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::IoError,
                          "Unexpected exception while loading scene file: " +
                              path_to_utf8(scene_path),
                          e.what());
    }
}

bool is_user_scene_entity(flecs::entity e) {
    if (!e.is_alive() || !e.is_valid()) return false;
    if (e.id() == flecs::Wildcard || e.id() == flecs::Any || e.id() == flecs::This) {
        return false;
    }
    if (e.has<EcsComponent>() || e.has(EcsModule) || e.has(EcsPrefab) ||
        e.has<EcsMember>() || e.has(flecs::Observer) ||
        e.has(flecs::System) || e.has(flecs::Pipeline)) {
        return false;
    }
    const char* name_cstr = e.name();
    if (!name_cstr || name_cstr[0] == '\0') return false;
    const std::string_view name_sv{name_cstr};
    if (name_sv == "yr" || name_sv == "flecs" || name_sv == "core" ||
        name_sv == "*" || name_sv == "_" ||
        name_sv.starts_with("flecs.") || name_sv.starts_with("yr.") ||
        name_sv.starts_with("$")) {
        return false;
    }
    for (flecs::entity p = e.parent(); p.is_valid(); p = p.parent()) {
        if (p.has(EcsModule)) {
            return false;
        }
        const char* pn = p.name();
        if (pn) {
            const std::string_view psv{pn};
            if (psv == "flecs" || psv == "yr" || psv == "core") {
                return false;
            }
        }
    }
    return true;
}

Result<std::string> save_scene_json(const World& world, const SceneSettings& settings) {
    try {
        SceneDocument doc{
            .schema = "../../schemas/yun.scene.schema.json",
            .version = "1.0",
            .settings = settings,
            .entities = {},
        };

        std::vector<flecs::entity> entities;
        world.raw().each([&](flecs::entity e) {
            if (is_user_scene_entity(e) && !e.has<StreamedCell>()) {
                entities.push_back(e);
            }
        });
        // Document order first; entities created at runtime follow, by id.
        const auto order_key = [](flecs::entity e) {
            const SceneEntityOrder* order = e.try_get<SceneEntityOrder>();
            return std::pair<u32, flecs::entity_t>{order != nullptr ? order->index : ~0u, e.id()};
        };
        std::sort(entities.begin(), entities.end(), [&](flecs::entity a, flecs::entity b) {
            return order_key(a) < order_key(b);
        });

        std::unordered_map<std::string, size_t> leaf_counts;
        leaf_counts.reserve(entities.size());
        for (flecs::entity e : entities) {
            const char* cname = e.name();
            if (cname && cname[0] != '\0') {
                ++leaf_counts[std::string(cname)];
            }
        }

        std::unordered_map<flecs::entity_t, std::string> id_map;
        std::unordered_set<std::string> used_ids;
        id_map.reserve(entities.size());
        used_ids.reserve(entities.size());

        auto resolve_unique_id = [&](auto& self, flecs::entity e) -> std::string {
            if (auto it = id_map.find(e.id()); it != id_map.end()) {
                return it->second;
            }
            const char* cname = e.name();
            std::string leaf = (cname && cname[0] != '\0') ? std::string(cname) : ("ent_" + std::to_string(e.id()));
            std::string candidate = leaf;

            auto parent = e.target(flecs::ChildOf);
            if (parent.is_valid() && parent != flecs::entity::null() && is_user_scene_entity(parent)) {
                const bool leaf_collides = leaf_counts[leaf] > 1;
                if (leaf_collides || used_ids.contains(leaf)) {
                    candidate = self(self, parent) + "__" + leaf;
                }
            }
            if (used_ids.contains(candidate) || !is_valid_entity_id(candidate)) {
                std::string base = is_valid_entity_id(candidate) ? candidate : ("ent_" + std::to_string(e.id()));
                candidate = base + "_" + std::to_string(e.id());
                while (used_ids.contains(candidate)) {
                    candidate += "_x";
                }
            }
            used_ids.insert(candidate);
            id_map.emplace(e.id(), candidate);
            return candidate;
        };

        for (flecs::entity e : entities) {
            (void)resolve_unique_id(resolve_unique_id, e);
        }

        for (flecs::entity e : entities) {
            SceneEntityDesc desc;
            desc.id = id_map[e.id()];

            if (e.has<Name>()) {
                const auto& n = e.get<Name>();
                if (!n.value.empty()) {
                    desc.name = n.value;
                }
            }

            auto parent = e.target(flecs::ChildOf);
            if (parent.is_valid() && parent != flecs::entity::null()) {
                if (auto pit = id_map.find(parent.id()); pit != id_map.end()) {
                    desc.parent = pit->second;
                } else {
                    const char* pname = parent.name();
                    if (pname && pname[0] != '\0' && !std::string_view(pname).starts_with("flecs")) {
                        desc.parent = pname;
                    }
                }
            }

            bool has_prefab = false;
            auto prefab = e.target(flecs::IsA);
            if (prefab.is_valid() && prefab != flecs::entity::null()) {
                const char* prname = prefab.name();
                if (prname && prname[0] != '\0') {
                    desc.prefab = prname;
                    has_prefab = true;
                }
            }

            auto entity_tags = collect_entity_tags(world, e);
            if (!entity_tags.empty()) {
                desc.tags = std::move(entity_tags);
            }

            bool has_comps = false;
            SceneComponents sc = extract_entity_components(e, has_prefab, has_comps);
            if (has_comps) {
                if (has_prefab) {
                    desc.overrides = std::move(sc);
                } else {
                    desc.components = std::move(sc);
                }
            }

            doc.entities.push_back(std::move(desc));
        }

        std::string json_str;
        auto ec = glz::write<glz::opts{.prettify = true}>(doc, json_str);
        if (ec) {
            return make_error(ErrorCode::ParseError,
                              "Failed to serialize scene to JSON",
                              glz::format_error(ec, json_str));
        }

        return json_str;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while serializing scene JSON",
                          e.what());
    }
}

Result<void> save_scene_file(const World& world,
                             const std::filesystem::path& scene_path,
                             const SceneSettings& settings) {
    try {
        auto json_res = save_scene_json(world, settings);
        if (!json_res) {
            return std::unexpected(json_res.error());
        }

        if (scene_path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(scene_path.parent_path(), ec);
            if (ec) {
                return make_error(ErrorCode::IoError,
                                  "Failed to create directories for: " + path_to_utf8(scene_path),
                                  ec.message());
            }
        }

        // A failed write keeps the previous scene and leaves no temp file.
        if (auto written = write_file_atomic(scene_path,
                                             [&](std::ostream& out) {
                                                 out.write(json_res->data(),
                                                           static_cast<std::streamsize>(json_res->size()));
                                             });
            !written) {
            return written;
        }

        return {};
    } catch (const std::exception& e) {
        return make_error(ErrorCode::IoError,
                          "Unexpected exception while saving scene file: " +
                              path_to_utf8(scene_path),
                          e.what());
    }
}

Result<std::string> apply_scene_patch_json(std::string_view scene_json,
                                           std::string_view rfc6902_patch_json) {
    try {
        auto patched_res = glz::patch_json(scene_json, rfc6902_patch_json);
        if (!patched_res) {
            return make_error(ErrorCode::ParseError,
                              "Failed to apply RFC 6902 JSON patch",
                              glz::format_error(patched_res.error(), scene_json));
        }

        SceneDocument doc;
        auto ec = glz::read_json(doc, *patched_res);
        if (ec) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Patched JSON does not conform to SceneDocument schema",
                              glz::format_error(ec, *patched_res));
        }

        if (auto val = validate_scene_document_structure(doc); !val) {
            return std::unexpected(val.error());
        }

        return *patched_res;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while patching scene JSON",
                          e.what());
    }
}

struct InspectionDocument {
    std::vector<SceneEntityDesc> entities;
};

Result<std::string> inspect_world_json(const World& world, std::string_view query_filter) {
    try {
        std::string lower_filter = to_lower_copy(query_filter);
    std::vector<SceneEntityDesc> matched;

    world.raw().each([&](flecs::entity e) {
        if (!is_user_scene_entity(e)) return;
        const std::string_view name_sv{e.name()};

        bool has_tr = e.has<Transform>();
        bool has_cam = e.has<Camera>();
        bool has_mesh = e.has<MeshRenderer>();
        bool has_dir_light = e.has<DirectionalLight>();
        bool has_point_light = e.has<PointLight>();
        bool has_script = e.has<ScriptComponent>();
        bool has_sky = e.has<SkyAtmosphere>();
        bool has_postfx = e.has<PostProcessVolume>();
        bool has_rigid_body = e.has<RigidBody>();
        bool has_collider = e.has<Collider>();
        bool has_audio_source = e.has<AudioSource>();
        bool has_audio_listener = e.has<AudioListener>();
        bool has_reverb_zone = e.has<ReverbZone>();
        bool has_ambient_layer = e.has<AmbientLayer>();
        bool has_ambient_one_shot = e.has<AmbientOneShot>();
        bool has_animation_player = e.has<AnimationPlayer>();
        bool has_particle_emitter = e.has<ParticleEmitter>();
        bool has_character_controller = e.has<CharacterController>();
        bool has_terrain = e.has<Terrain>();
        bool has_foliage = e.has<FoliageField>();
        bool has_grass = e.has<GrassField>();
        bool has_wind = e.has<WindSettings>();
        bool has_wetness = e.has<SurfaceWetness>();
        bool has_water = e.has<WaterSurface>();
        bool has_waterfall = e.has<Waterfall>();
        bool has_partition = e.has<WorldPartition>();
        bool has_decal = e.has<Decal>();
        bool has_local_fog = e.has<LocalFogVolume>();
        bool has_vfx_effect = e.has<VfxEffect>();
        bool has_light_shaft = e.has<LightShaft>();
        bool has_surface_fx = e.has<SurfaceFx>();
        bool has_screen_fx = e.has<ScreenFx>();
        bool has_render_style = e.has<RenderStyle>();
        bool has_weather = e.has<Weather>();
        bool has_interactable = e.has<Interactable>();
        bool has_interactor = e.has<Interactor>();
        bool has_name = e.has<Name>();

        if (!lower_filter.empty()) {
            std::string lower_id = to_lower_copy(name_sv);
            std::string lower_name;
            if (has_name) {
                const auto& n = e.get<Name>();
                if (!n.value.empty()) {
                    lower_name = to_lower_copy(n.value);
                }
            }

            bool matches = (lower_id.find(lower_filter) != std::string::npos) ||
                           (!lower_name.empty() && lower_name.find(lower_filter) != std::string::npos);

            if (!matches && has_tr && std::string_view("transform").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_cam && std::string_view("camera").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_mesh && std::string_view("meshrenderer").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_dir_light && (std::string_view("directionallight").find(lower_filter) != std::string_view::npos || std::string_view("light").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }
            if (!matches && has_point_light && (std::string_view("pointlight").find(lower_filter) != std::string_view::npos || std::string_view("light").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }
            if (!matches && has_script && (std::string_view("scriptcomponent").find(lower_filter) != std::string_view::npos || std::string_view("script").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }
            if (!matches && has_sky && (std::string_view("skyatmosphere").find(lower_filter) != std::string_view::npos || std::string_view("sky").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }
            if (!matches && has_postfx && (std::string_view("postprocessvolume").find(lower_filter) != std::string_view::npos || std::string_view("postprocess").find(lower_filter) != std::string_view::npos || std::string_view("postfx").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }

            if (!matches && has_rigid_body && std::string_view("rigidbody").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_collider && std::string_view("collider").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_audio_source && std::string_view("audiosource").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_audio_listener && std::string_view("audiolistener").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_reverb_zone && std::string_view("reverbzone").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_ambient_layer && std::string_view("ambientlayer").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_ambient_one_shot && std::string_view("ambientoneshot").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_animation_player && std::string_view("animationplayer").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_particle_emitter && std::string_view("particleemitter").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_character_controller && std::string_view("charactercontroller").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_terrain && std::string_view("terrain").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_foliage && std::string_view("foliagefield").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_grass && std::string_view("grassfield").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_wind && std::string_view("windsettings").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_wetness && std::string_view("surfacewetness").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_water && std::string_view("watersurface").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_waterfall && std::string_view("waterfall").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_partition && std::string_view("worldpartition").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_decal && std::string_view("decal").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_local_fog &&
                std::string_view("localfogvolume").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_vfx_effect && std::string_view("vfxeffect").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_light_shaft &&
                std::string_view("lightshaft").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_surface_fx && std::string_view("surfacefx").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_render_style && std::string_view("renderstyle").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_screen_fx && std::string_view("screenfx").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_weather && std::string_view("weather").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_interactable &&
                std::string_view("interactable").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_interactor && std::string_view("interactor").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }

            if (!matches) {
                return;
            }
        }

        SceneEntityDesc desc;
        desc.id = std::string(name_sv);

        if (has_name) {
            const auto& n = e.get<Name>();
            if (!n.value.empty()) {
                desc.name = n.value;
            }
        }

        auto parent = e.target(flecs::ChildOf);
        if (parent.is_valid() && parent != flecs::entity::null()) {
            const char* pname = parent.name();
            if (pname && pname[0] != '\0' && !std::string_view(pname).starts_with("flecs")) {
                desc.parent = pname;
            }
        }

        auto prefab = e.target(flecs::IsA);
        if (prefab.is_valid() && prefab != flecs::entity::null()) {
            const char* prname = prefab.name();
            if (prname && prname[0] != '\0') {
                desc.prefab = prname;
            }
        }

        bool has_comps = false;
        SceneComponents sc = extract_entity_components(e, false, has_comps);

        if (has_comps) {
            desc.components = std::move(sc);
        }

        auto entity_tags = collect_entity_tags(world, e);
        if (!entity_tags.empty()) {
            desc.tags = std::move(entity_tags);
        }

        matched.push_back(std::move(desc));
    });

    InspectionDocument report{
        .entities = std::move(matched),
    };

        std::string json_str;
        auto ec = glz::write<glz::opts{.prettify = true}>(report, json_str);
        if (ec) {
            return make_error(ErrorCode::ParseError,
                              "Failed to serialize inspection JSON",
                              glz::format_error(ec, json_str));
        }

        return json_str;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while inspecting world JSON",
                          e.what());
    }
}

std::vector<std::string> entity_tags(const World& world, flecs::entity e) { return collect_entity_tags(world, e); }

} // namespace yr::ecs
