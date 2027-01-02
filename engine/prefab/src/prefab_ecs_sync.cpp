#include "yunreal/prefab/prefab_registry.hpp"

#include "yunreal/ecs/scene_codec.hpp"

#include <exception>
#include <glaze/glaze.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace yr::prefab::detail {

namespace {

void apply_scene_components(flecs::entity e, const ecs::SceneComponents& sc) {
    if (sc.transform) e.set<ecs::Transform>(*sc.transform);
    if (sc.camera) e.set<ecs::Camera>(*sc.camera);
    if (sc.mesh_renderer) e.set<ecs::MeshRenderer>(*sc.mesh_renderer);
    if (sc.directional_light) e.set<ecs::DirectionalLight>(*sc.directional_light);
    if (sc.point_light) e.set<ecs::PointLight>(*sc.point_light);
    if (sc.script) e.set<ecs::ScriptComponent>(*sc.script);
    if (sc.sky_atmosphere) e.set<ecs::SkyAtmosphere>(*sc.sky_atmosphere);
    if (sc.post_process_volume) e.set<ecs::PostProcessVolume>(*sc.post_process_volume);
    if (sc.rigid_body) e.set<ecs::RigidBody>(*sc.rigid_body);
    if (sc.collider) e.set<ecs::Collider>(*sc.collider);
    if (sc.audio_source) e.set<ecs::AudioSource>(*sc.audio_source);
    if (sc.audio_listener) e.set<ecs::AudioListener>(*sc.audio_listener);
    if (sc.reverb_zone) e.set<ecs::ReverbZone>(*sc.reverb_zone);
    if (sc.ambient_layer) e.set<ecs::AmbientLayer>(*sc.ambient_layer);
    if (sc.ambient_one_shot) e.set<ecs::AmbientOneShot>(*sc.ambient_one_shot);
    if (sc.animation_player) e.set<ecs::AnimationPlayer>(*sc.animation_player);
    if (sc.particle_emitter) e.set<ecs::ParticleEmitter>(*sc.particle_emitter);
    if (sc.character_controller) e.set<ecs::CharacterController>(*sc.character_controller);
    if (sc.terrain) e.set<ecs::Terrain>(*sc.terrain);
    if (sc.foliage_field) e.set<ecs::FoliageField>(*sc.foliage_field);
    if (sc.grass_field) e.set<ecs::GrassField>(*sc.grass_field);
    if (sc.wind_settings) e.set<ecs::WindSettings>(*sc.wind_settings);
    if (sc.surface_wetness) e.set<ecs::SurfaceWetness>(*sc.surface_wetness);
    if (sc.water_surface) e.set<ecs::WaterSurface>(*sc.water_surface);
    if (sc.waterfall) e.set<ecs::Waterfall>(*sc.waterfall);
    if (sc.world_partition) e.set<ecs::WorldPartition>(*sc.world_partition);
    if (sc.decal) e.set<ecs::Decal>(*sc.decal);
    if (sc.local_fog_volume) e.set<ecs::LocalFogVolume>(*sc.local_fog_volume);
    if (sc.vfx_effect) e.set<ecs::VfxEffect>(*sc.vfx_effect);
    if (sc.light_shaft) e.set<ecs::LightShaft>(*sc.light_shaft);
    if (sc.surface_fx) e.set<ecs::SurfaceFx>(*sc.surface_fx);
    if (sc.screen_fx) e.set<ecs::ScreenFx>(*sc.screen_fx);
    if (sc.render_style) e.set<ecs::RenderStyle>(*sc.render_style);
    if (sc.weather) e.set<ecs::Weather>(*sc.weather);
    if (sc.interactable) e.set<ecs::Interactable>(*sc.interactable);
    if (sc.interactor) e.set<ecs::Interactor>(*sc.interactor);
    if (sc.impact_audio) e.set<ecs::ImpactAudio>(*sc.impact_audio);
    if (sc.hydraulic_piston) e.set<ecs::HydraulicPiston>(*sc.hydraulic_piston);
    if (sc.pressure_door) e.set<ecs::PressureDoor>(*sc.pressure_door);
    if (sc.cable) e.set<ecs::Cable>(*sc.cable);
    if (sc.diegetic_screen) e.set<ecs::DiegeticScreen>(*sc.diegetic_screen);
    if (sc.ai_navigation) e.set<ecs::AiNavigation>(*sc.ai_navigation);
    if (sc.ai_director) e.set<ecs::AiDirector>(*sc.ai_director);
    if (sc.ai_stalker) e.set<ecs::AiStalker>(*sc.ai_stalker);
    if (sc.skinned_character) e.set<ecs::SkinnedCharacter>(*sc.skinned_character);
    if (sc.vat_crowd) e.set<ecs::VatCrowd>(*sc.vat_crowd);
    if (sc.forensic_scan) e.set<ecs::ForensicScan>(*sc.forensic_scan);
    if (sc.forensic_scannable) e.set<ecs::ForensicScannable>(*sc.forensic_scannable);
    if (sc.forensic_overlay) e.set<ecs::ForensicOverlay>(*sc.forensic_overlay);
    if (sc.portrait_person) e.set<ecs::PortraitPerson>(*sc.portrait_person);
    if (sc.forensic_hologram) e.set<ecs::ForensicHologram>(*sc.forensic_hologram);
    if (sc.forensic_timeline) e.set<ecs::ForensicTimeline>(*sc.forensic_timeline);
    if (sc.destructible) e.set<ecs::Destructible>(*sc.destructible);
    if (sc.voxel_volume) e.set<ecs::VoxelVolume>(*sc.voxel_volume);
    if (sc.narrative_director) e.set<ecs::NarrativeDirector>(*sc.narrative_director);
    if (sc.narrative_clue) e.set<ecs::NarrativeClue>(*sc.narrative_clue);
    if (sc.camera_director) e.set<ecs::CameraDirector>(*sc.camera_director);
    if (sc.camera_shot) e.set<ecs::CameraShot>(*sc.camera_shot);
    if (sc.camera_rig) e.set<ecs::CameraRig>(*sc.camera_rig);
    if (sc.greybox_telemetry) e.set<ecs::GreyboxTelemetry>(*sc.greybox_telemetry);
    if (sc.trigger_volume) e.set<ecs::TriggerVolume>(*sc.trigger_volume);
    if (sc.trigger_actor) e.set<ecs::TriggerActor>(*sc.trigger_actor);
}

[[nodiscard]] ecs::SceneComponents snapshot_entity_components(flecs::entity e) {
    ecs::SceneComponents sc{};
    if (const auto* c = e.try_get<ecs::Transform>()) sc.transform = *c;
    if (const auto* c = e.try_get<ecs::Camera>()) sc.camera = *c;
    if (const auto* c = e.try_get<ecs::MeshRenderer>()) sc.mesh_renderer = *c;
    if (const auto* c = e.try_get<ecs::DirectionalLight>()) sc.directional_light = *c;
    if (const auto* c = e.try_get<ecs::PointLight>()) sc.point_light = *c;
    if (const auto* c = e.try_get<ecs::ScriptComponent>()) sc.script = *c;
    if (const auto* c = e.try_get<ecs::SkyAtmosphere>()) sc.sky_atmosphere = *c;
    if (const auto* c = e.try_get<ecs::PostProcessVolume>()) sc.post_process_volume = *c;
    if (const auto* c = e.try_get<ecs::RigidBody>()) sc.rigid_body = *c;
    if (const auto* c = e.try_get<ecs::Collider>()) sc.collider = *c;
    if (const auto* c = e.try_get<ecs::AudioSource>()) sc.audio_source = *c;
    if (const auto* c = e.try_get<ecs::AudioListener>()) sc.audio_listener = *c;
    if (const auto* c = e.try_get<ecs::ReverbZone>()) sc.reverb_zone = *c;
    if (const auto* c = e.try_get<ecs::AmbientLayer>()) sc.ambient_layer = *c;
    if (const auto* c = e.try_get<ecs::AmbientOneShot>()) sc.ambient_one_shot = *c;
    if (const auto* c = e.try_get<ecs::AnimationPlayer>()) sc.animation_player = *c;
    if (const auto* c = e.try_get<ecs::ParticleEmitter>()) sc.particle_emitter = *c;
    if (const auto* c = e.try_get<ecs::CharacterController>()) sc.character_controller = *c;
    if (const auto* c = e.try_get<ecs::Terrain>()) sc.terrain = *c;
    if (const auto* c = e.try_get<ecs::FoliageField>()) sc.foliage_field = *c;
    if (const auto* c = e.try_get<ecs::GrassField>()) sc.grass_field = *c;
    if (const auto* c = e.try_get<ecs::WindSettings>()) sc.wind_settings = *c;
    if (const auto* c = e.try_get<ecs::SurfaceWetness>()) sc.surface_wetness = *c;
    if (const auto* c = e.try_get<ecs::WaterSurface>()) sc.water_surface = *c;
    if (const auto* c = e.try_get<ecs::Waterfall>()) sc.waterfall = *c;
    if (const auto* c = e.try_get<ecs::WorldPartition>()) sc.world_partition = *c;
    if (const auto* c = e.try_get<ecs::Decal>()) sc.decal = *c;
    if (const auto* c = e.try_get<ecs::LocalFogVolume>()) sc.local_fog_volume = *c;
    if (const auto* c = e.try_get<ecs::VfxEffect>()) sc.vfx_effect = *c;
    if (const auto* c = e.try_get<ecs::LightShaft>()) sc.light_shaft = *c;
    if (const auto* c = e.try_get<ecs::SurfaceFx>()) sc.surface_fx = *c;
    if (const auto* c = e.try_get<ecs::ScreenFx>()) sc.screen_fx = *c;
    if (const auto* c = e.try_get<ecs::RenderStyle>()) sc.render_style = *c;
    if (const auto* c = e.try_get<ecs::Weather>()) sc.weather = *c;
    if (const auto* c = e.try_get<ecs::Interactable>()) sc.interactable = *c;
    if (const auto* c = e.try_get<ecs::Interactor>()) sc.interactor = *c;
    if (const auto* c = e.try_get<ecs::ImpactAudio>()) sc.impact_audio = *c;
    if (const auto* c = e.try_get<ecs::HydraulicPiston>()) sc.hydraulic_piston = *c;
    if (const auto* c = e.try_get<ecs::PressureDoor>()) sc.pressure_door = *c;
    if (const auto* c = e.try_get<ecs::Cable>()) sc.cable = *c;
    if (const auto* c = e.try_get<ecs::DiegeticScreen>()) sc.diegetic_screen = *c;
    if (const auto* c = e.try_get<ecs::AiNavigation>()) sc.ai_navigation = *c;
    if (const auto* c = e.try_get<ecs::AiDirector>()) sc.ai_director = *c;
    if (const auto* c = e.try_get<ecs::AiStalker>()) sc.ai_stalker = *c;
    if (const auto* c = e.try_get<ecs::SkinnedCharacter>()) sc.skinned_character = *c;
    if (const auto* c = e.try_get<ecs::VatCrowd>()) sc.vat_crowd = *c;
    if (const auto* c = e.try_get<ecs::ForensicScan>()) sc.forensic_scan = *c;
    if (const auto* c = e.try_get<ecs::ForensicScannable>()) sc.forensic_scannable = *c;
    if (const auto* c = e.try_get<ecs::ForensicOverlay>()) sc.forensic_overlay = *c;
    if (const auto* c = e.try_get<ecs::PortraitPerson>()) sc.portrait_person = *c;
    if (const auto* c = e.try_get<ecs::ForensicHologram>()) sc.forensic_hologram = *c;
    if (const auto* c = e.try_get<ecs::ForensicTimeline>()) sc.forensic_timeline = *c;
    if (const auto* c = e.try_get<ecs::Destructible>()) sc.destructible = *c;
    if (const auto* c = e.try_get<ecs::VoxelVolume>()) sc.voxel_volume = *c;
    if (const auto* c = e.try_get<ecs::NarrativeDirector>()) sc.narrative_director = *c;
    if (const auto* c = e.try_get<ecs::NarrativeClue>()) sc.narrative_clue = *c;
    if (const auto* c = e.try_get<ecs::CameraDirector>()) sc.camera_director = *c;
    if (const auto* c = e.try_get<ecs::CameraShot>()) sc.camera_shot = *c;
    if (const auto* c = e.try_get<ecs::CameraRig>()) sc.camera_rig = *c;
    if (const auto* c = e.try_get<ecs::GreyboxTelemetry>()) sc.greybox_telemetry = *c;
    if (const auto* c = e.try_get<ecs::TriggerVolume>()) sc.trigger_volume = *c;
    if (const auto* c = e.try_get<ecs::TriggerActor>()) sc.trigger_actor = *c;
    return sc;
}

void apply_tags(ecs::World& world, flecs::entity entity, const std::vector<std::string>& tags) {
    if (tags.empty()) {
        return;
    }
    flecs::entity yr_mod = world.raw().entity("yr");
    yr_mod.add(flecs::Module);
    flecs::entity tag_scope = yr_mod.lookup("yr_tags");
    if (!tag_scope.is_valid()) {
        tag_scope = world.raw().entity();
        tag_scope.child_of(yr_mod);
        tag_scope.add(flecs::Module);
        tag_scope.set_name("yr_tags");
    }
    for (const auto& tag : tags) {
        if (tag.empty()) continue;
        flecs::entity tag_ent = tag_scope.lookup(tag.c_str());
        if (!tag_ent.is_valid()) {
            tag_ent = world.raw().entity();
            tag_ent.child_of(tag_scope);
            tag_ent.set_name(tag.c_str());
        }
        entity.add(tag_ent);
    }
}

[[nodiscard]] flecs::entity find_entity_by_id(const ecs::World& world, std::string_view entity_id) {
    if (entity_id.empty()) {
        return flecs::entity{};
    }
    std::string id_str(entity_id);
    if (flecs::entity direct = world.raw().lookup(id_str.c_str()); direct.is_valid() && direct.is_alive()) {
        return direct;
    }
    // Search scoped children whose full path or name matches entity_id.
    flecs::entity found{};
    world.raw().each([&](flecs::entity e) {
        if (found.is_valid()) return;
        const char* nm = e.name().c_str();
        if (nm && std::string_view(nm) == entity_id) {
            found = e;
            return;
        }
        if (const auto* name_comp = e.try_get<ecs::Name>(); name_comp && name_comp->value == entity_id) {
            found = e;
        }
    });
    return found;
}

} // namespace

Result<void> apply_components_json_to_entity(flecs::entity entity, std::string_view components_json) {
    if (!entity.is_valid() || !entity.is_alive()) {
        return make_error(ErrorCode::InvalidArgument, "Target entity is invalid or dead.");
    }
    if (components_json.empty() || components_json == "{}") {
        return {};
    }
    try {
        ecs::SceneComponents sc{};
        constexpr glz::opts kOpts{.error_on_unknown_keys = false};
        if (auto ec = glz::read<kOpts>(sc, components_json); ec) {
            return make_error(ErrorCode::ParseError, "Failed to parse SceneComponents JSON.",
                              glz::format_error(ec, components_json));
        }
        apply_scene_components(entity, sc);
        return {};
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Exception applying SceneComponents JSON.", e.what());
    }
}

Result<std::string> read_entity_components_json(const ecs::World& world, std::string_view entity_id) {
    flecs::entity e = find_entity_by_id(world, entity_id);
    if (!e.is_valid() || !e.is_alive()) {
        return make_error(ErrorCode::NotFound, "Entity not found: " + std::string(entity_id));
    }
    const ecs::SceneComponents sc = snapshot_entity_components(e);
    std::string out;
    if (auto ec = glz::write_json(sc, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize entity SceneComponents.");
    }
    return out;
}

Result<void> write_entity_property_json(ecs::World& world,
                                        std::string_view entity_id,
                                        std::string_view property_path,
                                        std::string_view value_json,
                                        std::string* out_before_json) {
    flecs::entity e = find_entity_by_id(world, entity_id);
    if (!e.is_valid() || !e.is_alive()) {
        return make_error(ErrorCode::NotFound, "Entity not found: " + std::string(entity_id));
    }
    auto cur_json = read_entity_components_json(world, entity_id);
    if (!cur_json) {
        return std::unexpected(cur_json.error());
    }
    if (out_before_json) {
        auto prev = PrefabRegistry::get_json_pointer(*cur_json, property_path);
        *out_before_json = prev ? *prev : "null";
    }
    const std::string_view op = (value_json == "null") ? "remove" : "replace";
    auto next_json = PrefabRegistry::apply_json_pointer(*cur_json, property_path, op, value_json);
    if (!next_json) {
        return std::unexpected(next_json.error());
    }
    return apply_components_json_to_entity(e, *next_json);
}

struct SyncCounts {
    u32 updated = 0;
    u32 spawned = 0;
    u32 removed = 0;
};

Result<SyncCounts> sync_resolved_entities_to_world(
    ecs::World& world,
    const std::vector<ResolvedPrefabEntity>& resolved,
    std::vector<std::string>& previously_spawned,
    std::unordered_map<std::string, u64>& entity_handles) {
    SyncCounts counts{};

    std::unordered_set<std::string> next_ids;
    next_ids.reserve(resolved.size());
    for (const auto& item : resolved) {
        next_ids.insert(item.entity_id);
    }

    // Remove entities that are no longer part of the resolved prefab (reverse order: children first).
    for (usize i = previously_spawned.size(); i > 0u; --i) {
        const std::string& old_id = previously_spawned[i - 1u];
        if (next_ids.contains(old_id)) {
            continue;
        }
        auto h_it = entity_handles.find(old_id);
        flecs::entity e{};
        if (h_it != entity_handles.end()) {
            e = world.raw().entity(h_it->second);
            entity_handles.erase(h_it);
        } else {
            e = find_entity_by_id(world, old_id);
        }
        if (e.is_valid() && e.is_alive()) {
            e.destruct();
            ++counts.removed;
        }
    }

    // Create or update entities in document order (parents before children), preserving flecs handles.
    std::unordered_map<std::string, flecs::entity> live_map;
    live_map.reserve(resolved.size());
    std::vector<std::string> new_spawned;
    new_spawned.reserve(resolved.size());

    for (const auto& item : resolved) {
        flecs::entity e{};
        bool existed = false;
        if (auto h_it = entity_handles.find(item.entity_id); h_it != entity_handles.end()) {
            flecs::entity candidate = world.raw().entity(h_it->second);
            if (candidate.is_valid() && candidate.is_alive()) {
                e = candidate;
                existed = true;
            }
        }
        if (!existed) {
            flecs::entity lookup = find_entity_by_id(world, item.entity_id);
            if (lookup.is_valid() && lookup.is_alive()) {
                e = lookup;
                existed = true;
            }
        }
        if (!existed) {
            if (item.parent_entity_id.empty()) {
                e = world.raw().entity(item.entity_id.c_str());
            } else {
                e = world.raw().entity();
            }
            ++counts.spawned;
        } else {
            ++counts.updated;
        }

        if (!item.parent_entity_id.empty()) {
            flecs::entity parent{};
            if (auto p_it = live_map.find(item.parent_entity_id); p_it != live_map.end()) {
                parent = p_it->second;
            } else {
                parent = find_entity_by_id(world, item.parent_entity_id);
            }
            if (parent.is_valid() && parent.is_alive()) {
                e.child_of(parent);
            }
            // Keep stable full entity_id as entity name under parent scope so lookups are unique.
            e.set_name(item.entity_id.c_str());
        } else {
            e.set_name(item.entity_id.c_str());
        }

        e.set<ecs::Name>({item.name.empty() ? item.entity_id : item.name});
        apply_tags(world, e, item.tags);

        if (auto r = apply_components_json_to_entity(e, item.components_json); !r) {
            return std::unexpected(r.error());
        }

        entity_handles[item.entity_id] = e.id();
        live_map[item.entity_id] = e;
        new_spawned.push_back(item.entity_id);
    }

    previously_spawned = std::move(new_spawned);
    return counts;
}

} // namespace yr::prefab::detail

namespace yr::prefab {

Result<std::string> PrefabRegistry::read_entity_components_json(const ecs::World& world,
                                                                std::string_view entity_id) {
    return detail::read_entity_components_json(world, entity_id);
}

Result<void> PrefabRegistry::write_entity_property_json(ecs::World& world,
                                                        std::string_view entity_id,
                                                        std::string_view property_path,
                                                        std::string_view value_json,
                                                        std::string* out_before_json) {
    return detail::write_entity_property_json(world, entity_id, property_path, value_json,
                                              out_before_json);
}

} // namespace yr::prefab
