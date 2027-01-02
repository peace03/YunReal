#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/render_style.hpp"
#include "yunreal/ecs/world.hpp"

#include <array>
#include <filesystem>
#include <glaze/core/common.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ecs {

struct SceneSettings {
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    std::optional<std::string> render_graph;
    std::optional<std::string> environment_hdri;
    std::array<f32, 3> gravity{0.0f, -9.81f, 0.0f};
};

struct SceneComponents {
    std::optional<Transform> transform;
    std::optional<Camera> camera;
    std::optional<MeshRenderer> mesh_renderer;
    std::optional<DirectionalLight> directional_light;
    std::optional<PointLight> point_light;
    std::optional<ScriptComponent> script;
    std::optional<SkyAtmosphere> sky_atmosphere;
    std::optional<PostProcessVolume> post_process_volume;
    std::optional<RigidBody> rigid_body;
    std::optional<Collider> collider;
    std::optional<AudioSource> audio_source;
    std::optional<AudioListener> audio_listener;
    std::optional<ReverbZone> reverb_zone;
    std::optional<AmbientLayer> ambient_layer;
    std::optional<AmbientOneShot> ambient_one_shot;
    std::optional<AnimationPlayer> animation_player;
    std::optional<ParticleEmitter> particle_emitter;
    std::optional<CharacterController> character_controller;
    std::optional<Terrain> terrain;
    std::optional<FoliageField> foliage_field;
    std::optional<GrassField> grass_field;
    std::optional<WindSettings> wind_settings;
    std::optional<SurfaceWetness> surface_wetness;
    std::optional<WaterSurface> water_surface;
    std::optional<Waterfall> waterfall;
    std::optional<WorldPartition> world_partition;
    std::optional<Decal> decal;
    std::optional<LocalFogVolume> local_fog_volume;
    std::optional<VfxEffect> vfx_effect;
    std::optional<LightShaft> light_shaft;
    std::optional<SurfaceFx> surface_fx;
    std::optional<ScreenFx> screen_fx;
    std::optional<RenderStyle> render_style;
    std::optional<Weather> weather;
    std::optional<Interactable> interactable;
    std::optional<Interactor> interactor;
    std::optional<ImpactAudio> impact_audio;
    std::optional<HydraulicPiston> hydraulic_piston;
    std::optional<PressureDoor> pressure_door;
    std::optional<Cable> cable;
    std::optional<DiegeticScreen> diegetic_screen;
    std::optional<AiNavigation> ai_navigation;
    std::optional<AiDirector> ai_director;
    std::optional<AiStalker> ai_stalker;
    std::optional<SkinnedCharacter> skinned_character;
    std::optional<VatCrowd> vat_crowd;
    std::optional<ForensicScan> forensic_scan;
    std::optional<ForensicScannable> forensic_scannable;
    std::optional<ForensicOverlay> forensic_overlay;
    std::optional<PortraitPerson> portrait_person;
    std::optional<ForensicHologram> forensic_hologram;
    std::optional<ForensicTimeline> forensic_timeline;
    std::optional<Destructible> destructible;
    std::optional<VoxelVolume> voxel_volume; // item 213
    std::optional<NarrativeDirector> narrative_director;
    std::optional<NarrativeClue> narrative_clue;
    std::optional<CameraDirector> camera_director;
    std::optional<CameraShot> camera_shot;
    std::optional<CameraRig> camera_rig; // Phase K
    std::optional<GreyboxTelemetry> greybox_telemetry;
    std::optional<TriggerVolume> trigger_volume; // item 239
    std::optional<TriggerActor> trigger_actor;
};

struct SceneEntityDesc {
    std::string id;
    std::optional<std::string> name;
    std::optional<std::string> parent;
    std::optional<std::string> prefab;
    std::optional<std::vector<std::string>> tags;
    std::optional<SceneComponents> components;
    std::optional<SceneComponents> overrides;
};

struct SceneDocument {
    std::optional<std::string> schema;
    std::string version = "1.0";
    std::optional<SceneSettings> settings;
    std::vector<SceneEntityDesc> entities;
    /// Ignored on load and never saved: scene.patch responses may carry MCP asset warnings.
    std::optional<std::vector<glz::raw_json>> warnings{};
};

/// Parses and structurally validates `.yun.scene.json` text (ids, versions, in-document parent
/// cycles) without touching any World, so it is safe on worker threads.
[[nodiscard]] Result<SceneDocument> parse_scene_document(std::string_view json_text);

/// Creates the entities of a parsed document in `world` (parents/prefabs outside the document
/// resolve against it). Returns the created entities in document order.
[[nodiscard]] Result<std::vector<flecs::entity>> instantiate_scene_document(World& world,
                                                                            const SceneDocument& doc);

/// Item 239: scene tags of an entity (EntityDescriptor "tags"), sorted.
[[nodiscard]] std::vector<std::string> entity_tags(const World& world, flecs::entity e);

/// Parses canonical `.yun.scene.json` text into a `yr::ecs::World`.
[[nodiscard]] Result<SceneDocument> load_scene_json(World& world, std::string_view json_text);

/// Reads and parses a `.yun.scene.json` file from disk into a `yr::ecs::World`.
[[nodiscard]] Result<SceneDocument> load_scene_file(World& world,
                                                    const std::filesystem::path& scene_path);

/// Exports the active `yr::ecs::World` into canonical `.yun.scene.json` text. Entities tagged
/// StreamedCell (World Partition cells) are runtime state and never written.
[[nodiscard]] Result<std::string> save_scene_json(const World& world,
                                                  const SceneSettings& settings = {});

/// Writes canonical `.yun.scene.json` text to disk.
[[nodiscard]] Result<void> save_scene_file(const World& world,
                                           const std::filesystem::path& scene_path,
                                           const SceneSettings& settings = {});

/// Applies an RFC 6902 JSON Patch atomically to a `.yun.scene.json` string and validates result.
[[nodiscard]] Result<std::string> apply_scene_patch_json(std::string_view scene_json,
                                                         std::string_view rfc6902_patch_json);

/// Inspects active entities (optionally filtered by name/component substring) as JSON.
[[nodiscard]] Result<std::string> inspect_world_json(const World& world,
                                                     std::string_view query_filter = {});

} // namespace yr::ecs

template <>
struct glz::meta<yr::ecs::SceneComponents> {
    using T = yr::ecs::SceneComponents;
    static constexpr auto value = glz::object(
        "Transform", &T::transform,
        "Camera", &T::camera,
        "MeshRenderer", &T::mesh_renderer,
        "DirectionalLight", &T::directional_light,
        "PointLight", &T::point_light,
        "ScriptComponent", &T::script,
        "SkyAtmosphere", &T::sky_atmosphere,
        "PostProcessVolume", &T::post_process_volume,
        "RigidBody", &T::rigid_body,
        "Collider", &T::collider,
        "AudioSource", &T::audio_source,
        "AudioListener", &T::audio_listener,
        "ReverbZone", &T::reverb_zone,
        "AmbientLayer", &T::ambient_layer,
        "AmbientOneShot", &T::ambient_one_shot,
        "AnimationPlayer", &T::animation_player,
        "ParticleEmitter", &T::particle_emitter,
        "CharacterController", &T::character_controller,
        "Terrain", &T::terrain,
        "FoliageField", &T::foliage_field,
        "GrassField", &T::grass_field,
        "WindSettings", &T::wind_settings,
        "SurfaceWetness", &T::surface_wetness,
        "WaterSurface", &T::water_surface,
        "Waterfall", &T::waterfall,
        "WorldPartition", &T::world_partition,
        "Decal", &T::decal,
        "LocalFogVolume", &T::local_fog_volume,
        "VfxEffect", &T::vfx_effect,
        "LightShaft", &T::light_shaft,
        "SurfaceFx", &T::surface_fx,
        "ScreenFx", &T::screen_fx,
        "RenderStyle", &T::render_style,
        "Weather", &T::weather,
        "Interactable", &T::interactable,
        "Interactor", &T::interactor,
        "ImpactAudio", &T::impact_audio,
        "HydraulicPiston", &T::hydraulic_piston,
        "PressureDoor", &T::pressure_door,
        "Cable", &T::cable,
        "DiegeticScreen", &T::diegetic_screen,
        "AiNavigation", &T::ai_navigation,
        "AiDirector", &T::ai_director,
        "AiStalker", &T::ai_stalker,
        "SkinnedCharacter", &T::skinned_character,
        "VatCrowd", &T::vat_crowd,
        "ForensicScan", &T::forensic_scan,
        "ForensicScannable", &T::forensic_scannable,
        "ForensicOverlay", &T::forensic_overlay,
        "PortraitPerson", &T::portrait_person,
        "ForensicHologram", &T::forensic_hologram,
        "ForensicTimeline", &T::forensic_timeline,
        "Destructible", &T::destructible,
        "VoxelVolume", &T::voxel_volume,
        "NarrativeDirector", &T::narrative_director,
        "NarrativeClue", &T::narrative_clue,
        "CameraDirector", &T::camera_director,
        "CameraShot", &T::camera_shot,
        "CameraRig", &T::camera_rig,
        "GreyboxTelemetry", &T::greybox_telemetry,
        "TriggerVolume", &T::trigger_volume,
        "TriggerActor", &T::trigger_actor);
};

template <>
struct glz::meta<yr::ecs::SceneDocument> {
    using T = yr::ecs::SceneDocument;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "version", &T::version,
        "settings", &T::settings,
        "entities", &T::entities,
        "warnings", &T::warnings);
};
