#pragma once

#include "yunreal/runtime/engine_runtime.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/ecs/lens_droplets.hpp"
#include "yunreal/camera/inertialization.hpp"
#include "yunreal/ecs/render_style.hpp"
#include "yunreal/ecs/surface_fx.hpp"
#include "yunreal/ecs/weather.hpp"
#include "yunreal/render/diegetic_screen.hpp"
#include "yunreal/render/foliage.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/render/scalability.hpp"
#include "yunreal/render/spatial_upscaler.hpp"
#include "yunreal/scene/scene_authoring.hpp"
#include "yunreal/sequencer/sequence_player.hpp"

#include "runtime_terrain_vt.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/animation_system.hpp"
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/interaction_world.hpp"
#include "yunreal/physics_interact/machine_world.hpp"
#include "yunreal/ai/ai_world.hpp"
#include "yunreal/render/gpu_particles.hpp"
#include "yunreal/render/meshlet_pipeline.hpp"
#include "yunreal/render/rt_gi_pipeline.hpp"
#include "yunreal/render/rt_lighting.hpp"
#include "yunreal/render/effekseer_effects.hpp"
#include "yunreal/render/style_pass.hpp"
#include "yunreal/render/vfx_effects.hpp"
#include "yunreal/render/weather_particles.hpp"
#endif

#ifdef YR_RUNTIME_HAS_SCRIPT
#include "yunreal/script/script_engine.hpp"
#endif

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <deque>
#include <future>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::render {
struct RtDrawItem; // item 202 update_characters (rt_gi_pipeline.hpp with phase 3)
} // namespace yr::render

namespace yr::animation {
struct CharacterAsset;
} // namespace yr::animation

namespace yr::asset {
struct MsdfAtlas;
} // namespace yr::asset

namespace yr::facial {
struct FacialClip;
} // namespace yr::facial

namespace yr::coro {
class Scheduler;
} // namespace yr::coro

namespace yr::runtime {

struct AssetHotReload; // runtime_hot_reload.cpp (Phase G2-b)
struct AssetHotReloadDeleter {
    void operator()(AssetHotReload* p) const noexcept;
};

struct PreparedModel; // runtime_renderer.cpp
/// Item 236: character files parsed ahead by a level transition, by CharacterRuntime::asset key.
using CharacterPrefetch = std::unordered_map<std::string, Result<std::shared_ptr<const animation::CharacterAsset>>>;
namespace detail {
struct FoliageMeshCpu; // runtime_foliage.cpp (Phase B2 parallel foliage mesh preparation)
struct FoliagePrefetch;
} // namespace detail

namespace streaming {
struct StreamingState; // runtime_streaming.hpp
struct Cell;
} // namespace streaming

/// CPU half of a MeshRenderer model load: file parse (UV sphere fallback on failure) and texture
/// decode, skipping texture cache keys in `cached_textures`. Touches no runtime state, so it
/// runs on worker threads (runtime_preload.cpp).
[[nodiscard]] std::shared_ptr<PreparedModel> prepare_model(std::filesystem::path scene_dir,
                                                           std::string key,
                                                           std::unordered_set<std::string> cached_textures);
[[nodiscard]] const std::string& prepared_model_key(const PreparedModel& prepared) noexcept;
struct TextureData;
/// CPU half of a material texture load (decode + mips), for worker threads (item 236).
[[nodiscard]] TextureData decode_material_texture(const std::filesystem::path& path, bool srgb, bool cutout);

/// CPU texture ready for upload: an RGBA8 mip chain or block-compressed (DDS) mips.
struct TextureData {
    rhi::Format format = rhi::Format::RGBA8_UNORM;
    u32 width = 0;
    u32 height = 0;
    std::vector<std::vector<u8>> mips;
    [[nodiscard]] bool empty() const noexcept { return mips.empty(); }
};

/// One drawable range of a cached mesh (a glTF primitive) with its resolved material.
struct CachedMeshPart {
    u32 first_index = 0;
    u32 index_count = 0;
    render::PbrMaterialData material{};
    std::string material_name; ///< glTF material name (empty without one); foliage part overrides
};

/// Where the bodies that can touch the water were last frame (runtime_water_ripple.cpp).
struct WaterRippleTracker {
    struct Solid {
        Mat4 model{1.0f}; ///< world matrix without scale
        bool above = false;
        bool seen = false;
        u64 frame = 0;
    };
    struct Leg {
        Vec3 foot{0.0f};
        Vec3 cut{0.0f}; ///< where it went through the surface
        bool wet = false;
        u64 frame = ~u64{1};
    };
    bool running = false;
    f32 last_time = 0.0f;
    f32 level = 0.0f;
    u64 frame = 0;
    std::unordered_map<u64, Solid> solids;
    std::unordered_map<u64, std::vector<Leg>> legs;
};

struct CachedGpuMesh {
    asset::MeshAsset cpu_mesh;
    rhi::BufferHandle vb{};
    rhi::BufferHandle ib{};
    /// Empty for meshes without glTF materials: drawn as one range with the default material.
    std::vector<CachedMeshPart> parts;
    /// Local AABB of cpu_mesh (min xyz, max xyz); culls streamed draws (render_frame_internal).
    std::array<f32, 6> local_bounds{};
    /// LOD index ranges per part (one for a mesh without parts); empty = LOD0 only. `ib` holds
    /// cpu_mesh.indices (LOD0, what RT / meshlets / physics read) followed by LOD1 / LOD2.
    std::vector<asset::LodRanges> lods;
};

/// A MeshRenderer key's GPU data: the file's meshes plus every node placement of them. Instances
/// of one mesh share its vertex/index buffers.
struct CachedModelInstance {
    u32 mesh_index = 0;
    std::array<f32, 16> world{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct CachedGpuModel {
    std::vector<CachedGpuMesh> meshes;
    std::vector<CachedModelInstance> instances;
    bool fallback = false; ///< the file did not load: the placeholder sphere is drawn instead
    /// detail::model_source_stamp when it was loaded: with the mesh_cache key it identifies the
    /// file content. A scene activation drops the entry when the stamp no longer matches.
    std::string source_stamp;
};

/// CPU half of a Terrain build (decode, mips, BC encode): pure, so a level transition runs it on a
/// worker (item 236). Texture handles in `data` are indices into `textures` until the last upload step.
struct TerrainCpu {
    struct Upload {
        std::vector<u8> bytes;
        u32 level = 0;
        u32 slice = 0;
    };
    struct Texture {
        rhi::TextureDesc desc;
        std::vector<Upload> uploads;
    };
    render::PbrTerrainData data;
    std::vector<Texture> textures;
    u64 bytes = 0;
    u64 layer_bytes = 0;
    usize next_texture = 0; ///< upload progress
    usize next_upload = 0;
};

/// A Terrain build prepared ahead by a level transition; adopted by update_terrain_render().
struct TerrainPrefetch {
    std::string signature; ///< asset_signature of the Terrain it was made from
    std::optional<Result<TerrainCpu>> cpu; ///< set by the worker
    std::vector<rhi::TextureHandle> owned; ///< created so far (render thread)
    bool uploaded = false;
#ifdef YR_RUNTIME_HAS_PHASE3
    std::shared_ptr<const physics::HeightfieldSource> collider; ///< heights + cooked shape for the physics
#endif
};

/// GPU assets of the rendered Terrain (runtime_terrain.cpp), rebuilt when its asset inputs change.
struct TerrainGpuState {
    std::string signature; ///< empty = nothing built
    std::optional<render::PbrTerrainData> data; ///< nullopt = build failed (warned once)
    std::vector<rhi::TextureHandle> owned;
    std::unique_ptr<vt::VtStreamer> vt; ///< SVT macro albedo (Terrain.virtual_texture_pack)
    u64 texture_bytes = 0; ///< GPU texture bytes of the last successful build (RuntimeFrameStats)
    bool warned_transform = false;
    bool warned_holes = false;
};

/// GPU foliage of the rendered Terrain's FoliageField (runtime_foliage.cpp), rebuilt when the
/// scatter or asset inputs change; wind and interactors are refreshed per frame.
struct FoliageGpuState {
    std::string signature; ///< empty = nothing built
    bool built = false;
    render::PbrFoliageData data;
    std::vector<rhi::BufferHandle> buffers;
    std::vector<rhi::TextureHandle> textures;
    bool has_prev = false;
    bool rendered = false; ///< handed to the PBR pipeline by the last update_foliage_render
    u32 density_cut_species = 0; ///< species whose density max_instances cut (warned at build)
    f32 min_density_kept = 1.0f; ///< smallest kept / requested scatter share over the species
};

/// Content stamp (last_write_time + size) of the files an asset signature names, re-stat'ed at
/// most once per kFileStampInterval (and at once when the file list changes): a same-path edit
/// rebuilds within about a second without a disk stat every frame.
struct FileStampCache {
    static constexpr std::chrono::milliseconds kFileStampInterval{1000};
    std::string keys;
    std::string stamp;
    std::chrono::steady_clock::time_point checked{};
    std::future<std::string> pending; ///< background re-check in flight
};

/// Gust-field scroll of the foliage wind. Lives outside FoliageGpuState so a rebuild (scatter or
/// asset edit) never snaps the field back to its origin; f64 so long sessions keep sub-mm steps.
struct FoliageWindClock {
    std::array<f64, 2> scroll_offset{0.0, 0.0};
    f32 last_time_s = 0.0f;
    // This frame's wind (first enabled WindSettings) and interactors (CharacterController feet),
    // shared by the foliage and the grass (update_wind_frame).
    render::FoliageWindState wind{};
    std::vector<render::FoliageInteractor> interactors;
    f32 dt = 0.0f; ///< simulated time step of this frame (clamped to 0.25 s)
};

/// Stage 2.5 grass of the rendered Terrain's GrassField (runtime_grass.cpp): per-frame parameters only.
struct GrassRuntimeState {
    bool has_prev = false;
    render::FoliageWindState prev_wind{};
    bool rendered = false; ///< handed to the PBR pipeline by the last update_grass_render
    std::array<f32, 3> to_sun{0.0f, 1.0f, 0.0f}; ///< direct light of this frame (GrassField.backlight)
};

/// Phase H-b lens droplets (runtime_lens.cpp): simulated lens state and the camera of the last frame.
struct LensRuntimeState {
    ecs::LensState state{};
    Vec3 camera_position{0.0f};
    Vec3 camera_forward{0.0f, 0.0f, -1.0f};
    bool camera_valid = false;
    std::array<f32, 2> gravity{0.0f, 1.0f};
    f32 cover = 0.0f;  ///< last probe: share of the upward rays that hit something
    f32 indoor = 0.0f; ///< smoothed cover
    u32 probe_steps = 0;
};

/// Phase I-4: what an enabled SurfaceFx adds to one entity's draws (runtime_fx.cpp).
struct SurfaceFxDraw {
    std::shared_ptr<const render::PbrSurfaceFx> surface;     ///< on the object's own material
    std::shared_ptr<const render::PbrSurfaceFx> cloak;       ///< extra transparent draw: stealth refraction
    std::shared_ptr<const render::PbrSurfaceFx> see_through; ///< extra transparent draw: hidden silhouette
    bool hidden = false; ///< fully dissolved: skip the object
};

struct EngineRuntime::Impl {
    bool initialized = false;
    RuntimeConfig config{};

    ecs::World world;
    scene::SceneManager scene_mgr;
    scene::SceneCheckpointStack checkpoints;
    std::unique_ptr<ai_bridge::IMcpToolRegistry> mcp_registry;
    LiveSyncCallback live_sync_cb;

    std::filesystem::path active_scene_path;
    std::filesystem::path active_scene_dir;
    ecs::SceneSettings active_settings{};
    std::optional<u64> applied_seed;
    std::filesystem::path rdg_json_path;
    std::vector<std::filesystem::path> loaded_script_modules;

#ifdef YR_RUNTIME_HAS_SCRIPT
    std::unique_ptr<script::IScriptEngine> script_engine;
#endif
#if defined(YR_RUNTIME_HAS_PHASE3) && defined(YR_RUNTIME_HAS_SCRIPT)
    /// ctx.raycast / ctx.overlapSphere provider over physics_world (runtime_physics.cpp).
    std::unique_ptr<script::IScriptSceneQuery> scene_query;
    [[nodiscard]] std::unique_ptr<script::IScriptSceneQuery> make_scene_query() const;
#endif

#ifdef YR_RUNTIME_HAS_PHASE3
    physics::PhysicsWorld physics_world;
    bool physics_initialized = false;
    animation::AnimationSystem animation_system;
    audio::AudioEngine audio_engine;
    bool audio_initialized = false;
    bool audio_occlusion_installed = false;
    /// ECR-A02: CPU copy of the first Terrain's splat maps + heights for footstep hardness (loaded
    /// only when a layer sets footstep_hardness; key = its asset identity).
    struct FootstepSurface {
        std::string key;
        bool valid = false;
        std::vector<asset::ImageRgba8> splats;
        std::vector<f32> heights;
    };
    FootstepSurface footstep_surface;
    [[nodiscard]] f32 footstep_hardness_at(const Vec3& position);
    /// ECR-A01: static mesh colliders + terrain heightfields handed to the acoustics (only while an
    /// AudioListener has acoustics on); rebuilt when their signature changes.
    u64 acoustic_mesh_signature = 0;
    u32 acoustic_mesh_check = 0;
    void update_acoustic_meshes();
    u64 audio_listener_entity = 0; // active AudioListener, skipped by the occlusion ray
    /// AudioEngine::update + physics-raycast occlusion query (runtime_audio.cpp).
    [[nodiscard]] Result<void> update_audio(f32 dt);

    // Item 194 (Phase C1): tactile interaction, impact audio, render interpolation samples
    // (runtime_interact.cpp). Nothing here runs for scenes without Interactable / Interactor /
    // ImpactAudio, and interpolation samples are only taken while render_interpolation is on.
    physics_interact::InteractionWorld interaction;
    bool interaction_in_scene = false;
    std::optional<ecs::ImpactAudio> impact_cfg; ///< first enabled ImpactAudio of the scene
    bool impact_events_on = false;
    f32 impact_tokens = -1.0f; ///< token bucket of max_per_second (< 0 = full on first use)
    f32 impact_token_time = 0.0f;
    struct InterpSample {
        u64 entity = 0;
        bool rotation = true; ///< characters interpolate position only
        bool applied = false;
        ecs::Transform prev{};
        ecs::Transform cur{};
    };
    std::vector<InterpSample> interp_samples;
    bool interp_applied = false;
    /// Per step_simulation call, after the first physics sync: finds the scene's interaction /
    /// impact-audio components and (re)configures physics impact events.
    void interaction_begin_call();
    /// Per fixed step, after sync_physics and before PhysicsWorld::step.
    [[nodiscard]] Result<void> interaction_pre_physics(f32 dt);
    /// Per fixed step, after PhysicsWorld::sync_to_ecs.
    void interaction_post_physics(f32 dt);
    /// Physics world re-created / shut down: forget joints and bodies without touching them.
    void reset_interaction();
    // Item 195 (Phase C2): pressure doors, pistons, XPBD cables (runtime_machines.cpp).
    physics_interact::MachineWorld machines;
    bool machines_in_scene = false;
    void machines_begin_call();
    [[nodiscard]] Result<void> machines_pre_physics();
    void machines_post_physics(f32 dt);
    // Item 196 (Phase C3): AI director / stalkers / NavMesh (runtime_ai.cpp). Nothing runs for
    // scenes without AiNavigation / AiDirector / AiStalker.
    ai::AiWorld ai;
    bool ai_in_scene = false;
    bool ai_failed = false;
    void ai_begin_call();
    void ai_post_physics(f32 dt);
#endif
    /// Item 195 render-only draws (cable segments, first-person arm), collected per frame.
    struct ExtraDraw {
        const char* mesh = "procedural://cylinder";
        std::string material;
        std::array<f32, 16> model{};
        u64 motion_key = 0;
        std::array<f32, 4> tint{0.0f, 0.0f, 0.0f, 0.0f}; ///< rgb base colour override when w > 0
    };
    void collect_extra_draws(std::vector<ExtraDraw>& out);
    /// Item 195 diegetic screens (runtime_screens.cpp): texture per DiegeticScreen, redrawn when its
    /// text changes. Nothing is created for scenes without one.
    render::DiegeticScreens screens;
    bool screens_failed = false;
    struct ScreenState {
        u64 hash = 0;
        f32 last_eval = -1e9f;
        std::vector<u32> cells;
        i32 cursor_cell = -1;
    };
    std::unordered_map<std::string, ScreenState> screen_states;
    std::vector<render::DiegeticScreenFrame> screen_frames; ///< dirty screens of this frame
    void update_diegetic_screens();
    [[nodiscard]] rhi::TextureHandle rtt_texture(std::string_view name) const;
    InteractionInput interaction_input{};
    u32 interaction_input_steps = 0;
    bool interaction_input_pending = false;
    std::vector<InteractionEventInfo> interaction_events;
    u64 impacts_played = 0;
    u64 impacts_limited = 0;
    f64 interact_ms = 0.0;
    f64 impact_audio_ms = 0.0;
    f64 impact_audio_ms_max = 0.0;
    f64 physics_step_ms = 0.0; ///< PhysicsWorld::step CPU of the last step_simulation call
    u32 physics_steps_last = 0;
    bool render_interpolation = false;
    f32 render_alpha = 1.0f;
    /// render_frame: dynamic bodies / characters at mix(prev, cur, render_alpha); restore after.
    void apply_render_interpolation();
    void restore_render_interpolation();

    // GPU rendering state
    std::unique_ptr<rhi::IRhiDevice> device;
    render::RenderGraph render_graph;
    render::PbrPipeline pbr_pipeline;
    render::PostFxPipeline postfx_pipeline;
    render::IblResources ibl{};
    bool pbr_initialized = false;
    bool postfx_initialized = false;

#ifdef YR_RUNTIME_HAS_PHASE3
    render::MeshletPipeline meshlet_pipeline;
    render::RenderGraph meshlet_graph;
    bool meshlet_initialized = false;
    render::RtGiPipeline rt_gi_pipeline;
    bool rt_gi_initialized = false;
    /// What rt_gi_pipeline was started for. AccelOnly: acceleration structures for a WaterSurface in
    /// "rt" reflection mode or the 2026 lighting (probe GI / many lights). Full: --rt-gi.
    enum class RtSceneMode : u8 { Off, AccelOnly, Full, FullHalfRes };
    RtSceneMode rt_scene_mode = RtSceneMode::Off;
    bool rt_scene_failed = false;
    [[nodiscard]] Result<void> initialize_rt_scene(RtSceneMode mode);
    /// Phase G4-c: compute BVH the probe GI traces when the device has no ray query.
    render::SoftRayScene soft_scene;
    u32 logged_soft_triangles = 0;
    bool warned_no_many_lights = false;
    [[nodiscard]] bool software_rt_active() const noexcept;
    void update_soft_scene(std::span<const render::SoftRayInstance> draws, const std::array<f32, 3>& camera);
    /// 2026 lighting (runtime_rt_lighting.cpp): probe GI + ReSTIR DI, started on first use.
    render::RtLightingPipeline rt_lighting;
    bool rt_lighting_wanted = false; ///< the PostProcessVolume asks for probe GI or many lights this frame
    bool rt_lighting_failed = false; ///< init failed (warned once): features stay off
    /// Lighting inputs of this frame's deferred pass ({} = off); needs the frame's RT draws.
    [[nodiscard]] render::PbrExternalLighting prepare_rt_lighting(const ecs::PostProcessVolume& vol,
                                                                  const render::IblResources& env, bool has_rt_draws);
    render::GpuParticles gpu_particles;
    bool particles_initialized = false; ///< at scene load when it has a ParticleEmitter, else on first use
    bool particles_failed = false;      ///< init failed (warned once): particles stay skipped
    bool particles_need_reset = false;  ///< scene changed or no emitter ran: clear the pool before reuse
    /// Creates the particle pipelines/buffers once; false when particles are off or init failed.
    [[nodiscard]] bool ensure_particles();
    /// AI VFX P2 VfxEffect recipes. Pipelines are built at scene activation when the scene has a
    /// VfxEffect (no shader compile on a frame), else on first use.
    render::VfxEffects vfx_effects;
    bool vfx_failed = false; ///< init failed (warned once): VfxEffects stay skipped
    /// Tiered recipes by "<resolved path>|<tier>"; nullopt = failed to load (warned once).
    std::unordered_map<std::string, std::optional<render::VfxRecipe>> vfx_recipes;
    [[nodiscard]] bool ensure_vfx_effects();
    /// Item 214 (Phase E4): VfxEffects whose recipe is an Effekseer file (.efkefc / .efk) play through
    /// Effekseer (YR_ENABLE_EFFEKSEER builds only; otherwise warned once and skipped). No such
    /// effect = nothing created, no pass (runtime_phase_e4.cpp).
    render::EffekseerEffects effekseer;
    bool effekseer_failed = false;
    std::unordered_map<std::string, std::string> effekseer_paths; ///< recipe -> resolved path ("" = missing)
    [[nodiscard]] bool ensure_effekseer();
    /// Gathers the enabled Effekseer VfxEffects and registers "effekseer_draw" (none = release).
    [[nodiscard]] Result<void> register_effekseer(render::RenderGraph& graph, const render::PbrCameraData& camera);
    /// Scene activation: forget the old scene's effects, preload the new one's (no file I/O on a frame).
    void reset_effekseer_for_scene();
    [[nodiscard]] Result<std::string> effekseer_status_json(std::string_view params);
    /// Item 214: GPU bake of a material graph vs the CPU bake ({"graph_path","size"}).
    [[nodiscard]] Result<std::string> material_bake_gpu_json(std::string_view params);
    /// Item 181 weather particles: pipelines built at scene activation when the scene has a Weather
    /// (no shader compile on a frame), else on the first frame that wants particles.
    render::WeatherParticles weather_particles;
    bool weather_particles_failed = false; ///< init failed (warned once): weather particles stay off
    [[nodiscard]] bool ensure_weather_particles();
    /// Loads (once) the recipe of `fx` for the active scene; nullptr when it cannot be used.
    [[nodiscard]] const render::VfxRecipe* vfx_recipe_for(const ecs::VfxEffect& fx, std::string& key);
#endif

    std::unordered_map<std::string, CachedGpuModel> mesh_cache;
    /// Phase G4-a: optional signed .pak VFS and lazy GPU GDeflate decompressor (empty when off).
    vfs::PakVfs pak_vfs;
    vfs::GpuGDeflateDecompressor gpu_gdeflate;
    bool gpu_gdeflate_initialized = false;
    std::filesystem::path pak_staging_dir;
    /// Material textures by "<path>|srgb" / "<path>|linear"; uploaded once with a full mip chain.
    std::unordered_map<std::string, rhi::TextureHandle> texture_cache;
    TerrainGpuState terrain_gpu;
    std::shared_ptr<TerrainPrefetch> terrain_prefetch;       ///< item 236, null without a transition
    std::shared_ptr<detail::FoliagePrefetch> foliage_prefetch;
    /// Creates or fills the next piece of a prepared terrain; true once everything is on the GPU.
    [[nodiscard]] Result<bool> upload_terrain_step(TerrainPrefetch& p);
    std::optional<render::PbrTerrainData> rendered_terrain; ///< last data handed to pbr_pipeline.set_terrain
    FileStampCache terrain_files; ///< outside terrain_gpu: a rebuild keeps the throttle
    bool warned_terrain_bc = false; ///< compress_layers on a device without BC (warned once)
    std::vector<u64> warned_extra_terrains; ///< ignored Terrain entities already warned about
    std::unordered_set<std::string> warned_part_materials; ///< ECR-G15 "mesh\npart" keys matching nothing
    FoliageGpuState foliage_gpu;
    FileStampCache foliage_files;
    FoliageWindClock foliage_wind;
    GrassRuntimeState grass_state;
    std::unordered_map<u64, std::array<f32, 16>> prev_model_matrices;
    /// Last LOD level per motion key (hysteresis); cleared together with prev_model_matrices.
    std::unordered_map<u64, u8> lod_levels;
    std::array<f32, 16> prev_view_proj{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    bool has_prev_view_proj = false;
    CameraView last_camera_view{};
    /// AovCaptureRequest::camera_entity while a capture runs (0 = the primary camera).
    u64 capture_camera = 0;
    struct CaptureViewScope; // below

    u64 frame_index = 0;
    /// "dynamic_sky overrides environment_hdri" was logged for the current scene (once per load).
    bool warned_dynamic_sky_hdri = false;
    u64 total_sim_steps = 0;
    f32 sim_time_seconds = 0.0f;
    /// Real (unscaled) clock for eye adaptation; keeps running while the time scale is 0.
    f32 adapt_time_seconds = 0.0f;
    /// Last resolved PostProcessVolume::lut_texture: the file is looked up (and a bad one warned
    /// about) only when the path or the scene directory changes, never every frame.
    struct ColorLutCache {
        std::string lut_path;
        std::filesystem::path scene_dir;
        rhi::TextureHandle handle; // invalid = missing or not a 1024x32 strip
        bool resolved = false;
    } color_lut_cache;
    RuntimeFrameStats last_stats{};
    std::vector<ai_bridge::PassTimingReport> last_pass_reports;

    // Helpers implemented in engine_runtime.cpp / runtime_renderer.cpp / runtime_mcp_bridge.cpp
    [[nodiscard]] Result<void> reinit_physics_for_scene(const std::array<f32, 3>& gravity,
                                                        f32 fixed_dt);
    /// `reload_modules=false` (live patch / hot reload) reuses bundled modules and skips onInit.
    [[nodiscard]] Result<void> attach_scene_scripts(bool reload_modules = true);
    /// Re-syncs physics, audio, scripts and motion history after SceneManager recreated
    /// every user entity (scene.patch, file hot reload). Old script bindings die with the
    /// old entities, so scripts must be re-attached or gameplay stops.
    [[nodiscard]] Result<void> resync_after_scene_rebuild();
    [[nodiscard]] Result<void> apply_random_seed(u64 seed);
    /// Time scale 0 frame: onUpdate(dt = 0) with ctx.unscaledDt, script queues; nothing advances.
    [[nodiscard]] Result<void> run_paused_step(f32 unscaled_dt);
    /// Feeds "mesh"/"convex" colliders with CPU geometry of MeshRenderer keys (runtime_physics.cpp).
    void install_physics_mesh_provider() { install_physics_mesh_provider(physics_world); }
    void install_physics_mesh_provider(physics::PhysicsWorld& target);
    /// Feeds Terrain heightfield colliders from the same heightmap loader as the renderer.
    void install_physics_heightfield_provider() { install_physics_heightfield_provider(physics_world); }
    void install_physics_heightfield_provider(physics::PhysicsWorld& target);
    /// Passes the first Terrain to the PBR pipeline (uploading its assets on change); call per frame.
    void update_terrain_render();
    void destroy_terrain_gpu();
    /// Passes the FoliageField of the rendered Terrain entity (after update_terrain_render).
    void update_wind_frame();
    /// Item 181: moves every Weather's live weights by the simulation step (runtime_weather.cpp).
    void advance_weather(f32 dt);
    /// Item 181: this frame's weather mix (first enabled Weather, nullopt = none or settled clear),
    /// read once at the start of render_frame_internal and applied by every consumer.
    std::optional<ecs::WeatherMix> frame_weather;
    /// What the consumers received in the last rendered frame (weather.get).
    struct WeatherFrameInfo {
        f32 fog_density = 0.0f;
        f32 wind_strength = 0.0f;
        f32 sun_scale = 1.0f;
        f32 water_wind_mps = 0.0f;
    } weather_frame_info;
    /// weather.set changed the Weather after the last rendered frame: weather_frame_info and the
    /// particle counts still describe the previous weather until the next frame.
    bool weather_frame_pending = false;
    /// Last ambience parameters sent (weather.rain / .wind / .fog / .wetness); -1 = never sent.
    std::array<f32, 4> weather_audio_params{-1.0f, -1.0f, -1.0f, -1.0f};
    void update_weather_audio();
    [[nodiscard]] Result<std::string> weather_set_json(std::string_view params);
    [[nodiscard]] Result<std::string> weather_get_json();
    /// Phase H-b lens droplets (runtime_lens.cpp): camera.lens / camera.splash.
    LensRuntimeState lens_rt;
    [[nodiscard]] ecs::PostProcessVolume lens_volume();
    void set_lens_volume(const std::function<void(ecs::PostProcessVolume&)>& edit);
    [[nodiscard]] f32 lens_cover() const;
    void advance_lens(f32 dt);
    void update_lens_frame(render::PostFxSettings& settings, const Vec3& cam_pos, const Vec3& cam_fwd, const Mat4& view);
    [[nodiscard]] Result<void> splash_camera(std::string_view kind, f32 intensity, std::array<f32, 2> uv);
    [[nodiscard]] Result<std::string> lens_status_json(std::string note);
    [[nodiscard]] Result<std::string> camera_lens_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_splash_json(std::string_view params);
    // Phase I-4 shader effects (runtime_fx.cpp, runtime_fx_mcp.cpp). Null until an effect is used.
    struct FxRuntime;
    struct FxRuntimeDeleter {
        void operator()(FxRuntime* p) const noexcept;
    };
    std::unique_ptr<FxRuntime, FxRuntimeDeleter> fx_rt;
    [[nodiscard]] FxRuntime& ensure_fx();
    void advance_fx(f32 sim_dt, f32 real_dt);
    [[nodiscard]] std::optional<ecs::ScreenFx> screen_fx();
    /// Freezes the image shown last as the cover of a transition.
    [[nodiscard]] Result<void> fx_snapshot(bool may_render = true);
    [[nodiscard]] Result<void> start_fx_transition(const ecs::FxTransition& look, std::string source, bool may_render = true);
    void follow_scene_transition(const std::optional<ecs::ScreenFx>& settings);
    [[nodiscard]] world_stream::TransitionStatus scene_transition_status() const;
    /// Before the draws: this frame's screen passes. `wait` blocks for fluid bakes (captures).
    [[nodiscard]] Result<void> begin_fx_frame(const Mat4& view_proj, f32 proj_y, f32 near_plane, f32 far_plane, bool wait);
    [[nodiscard]] Result<void> register_fx_pass(render::RenderGraph& graph);
    /// SurfaceFx of an entity as material data; `local_box` = its geometry in entity space.
    [[nodiscard]] SurfaceFxDraw surface_fx_for(flecs::entity e, const Mat4& entity_world, const std::array<f32, 6>& local_box,
                                               const Vec3& camera, bool wait);
    bool fx_wait = false; ///< this frame is a capture / profile: fluid bakes finish first
    void release_fx();
    [[nodiscard]] Result<std::string> surface_fx_json(flecs::entity e, std::string name, std::string note);
    [[nodiscard]] Result<std::string> surface_fx_set_json(std::string_view params);
    [[nodiscard]] Result<std::string> surface_fx_get_json(std::string_view params);
    [[nodiscard]] Result<std::string> screen_fx_json(std::string note);
    [[nodiscard]] Result<std::string> screen_fx_set_json(std::string_view params);
    [[nodiscard]] Result<std::string> screen_fx_shockwave_json(std::string_view params);
    [[nodiscard]] Result<std::string> screen_fx_transition_json(std::string_view params);
    void register_fx_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
    // Art style presets and the orthographic camera (runtime_style.cpp). Null while photoreal.
    std::unique_ptr<render::StylePass> style_pass;
    render::StyleFrame style_frame; ///< this frame's style; inactive = no pass
    std::string style_warned;       ///< last invalid RenderStyle reported
    void begin_style_frame();
    /// Pose of an orthographic / isometric camera: rig target resolved, snapped to whole big pixels
    /// while a pixel style is on (a scrolling view then does not shimmer).
    [[nodiscard]] ecs::Transform resolve_ortho_camera(const ecs::Camera& cam, const ecs::Transform& authored);
    [[nodiscard]] Result<void> register_style_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                     const render::PbrCameraData& unjittered,
                                                     const std::vector<render::PbrDrawItem>& draws);
    /// Geometry views (AOVs "clay" and "wireframe"): the live debug_view and the ones a capture asks for.
    DebugView debug_view = DebugView::Off;
    std::unique_ptr<render::StylePass> view_pass; ///< null until the first view
    [[nodiscard]] Result<void> register_view_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                    const render::PbrCameraData& unjittered,
                                                    const std::vector<render::PbrDrawItem>& draws,
                                                    const std::vector<std::string>& extra_aov_outputs);
    [[nodiscard]] Result<std::string> set_debug_view_json(std::string_view params);
    void release_style();
    [[nodiscard]] Result<std::string> style_json(std::string note);
    [[nodiscard]] Result<std::string> set_style_json(std::string_view params);
    [[nodiscard]] Result<std::string> set_projection_json(std::string_view params);
    void register_style_tools(ai_bridge::IMcpToolRegistry& registry);
    /// Phase H-b grass biomes (runtime_grass_mcp.cpp): grass.set / grass.get.
    [[nodiscard]] flecs::entity rendered_terrain_entity();
    [[nodiscard]] Result<std::string> grass_set_json(std::string_view params);
    [[nodiscard]] Result<std::string> grass_get_json();
    // Item 194 MCP: interact.input / interact.status / physics.stats / level.sightline
    // (runtime_sightline.cpp).
    [[nodiscard]] Result<std::string> interact_input_json(EngineRuntime& runtime, std::string_view params);
    [[nodiscard]] Result<std::string> interact_status_json(EngineRuntime& runtime, std::string_view params);
    [[nodiscard]] Result<std::string> physics_stats_json();
    [[nodiscard]] Result<std::string> sightline_json(std::string_view params);
    /// scene_spatial_query (runtime_spatial_query.cpp).
    [[nodiscard]] Result<std::string> spatial_query_json(std::string_view params);
    void register_spatial_query_tools(ai_bridge::IMcpToolRegistry& registry);
    /// Item 195 (runtime_scene_delta.cpp): scene.save_delta (save = true) / scene.load_delta.
    [[nodiscard]] Result<std::string> scene_delta_json(std::string_view params, bool save);
    /// Item 196 (runtime_ai.cpp): ai.status / ai.noise / nav.path.
    [[nodiscard]] Result<std::string> ai_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> ai_noise_json(EngineRuntime& runtime, std::string_view params);
    [[nodiscard]] Result<std::string> nav_path_json(std::string_view params);
    void bind_ai_hooks(ai_bridge::McpEngineHooks& hooks, EngineRuntime& runtime);
    // Item 202 (Phase D1-a): GPU-skinned characters and VAT crowds (runtime_character.cpp). The
    // state object exists only while the scene has SkinnedCharacter / VatCrowd components.
    struct CharacterRuntime;
    struct CharacterRuntimeDeleter {
        void operator()(CharacterRuntime* p) const noexcept;
    };
    std::unique_ptr<CharacterRuntime, CharacterRuntimeDeleter> characters;
    struct CharacterFrameView {
        Vec3 camera{0.0f};
        f32 fov_y_rad = 1.0f;
        u32 viewport_height = 1080;
    };
    /// Per rendered frame, after the scene draws: advances the characters by the simulated time
    /// since the last call, queues their palettes, appends PBR draws (and RT draws when `rt`).
    [[nodiscard]] Result<void> update_characters(const CharacterFrameView& view, std::vector<render::PbrDrawItem>& draws,
                                                 std::vector<render::RtDrawItem>* rt);
    /// Adds the character_skinning compute pass first in the graph (no-op without characters).
    [[nodiscard]] Result<void> register_character_pass(render::RenderGraph& graph);
    /// Phase J-1: strand hair of the characters drawn this frame (none = no pass).
    [[nodiscard]] Result<void> register_hair_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                    const render::PbrLightData& lights);
    /// Phase J-3: skin and eyes of the characters drawn this frame (none = no pass).
    [[nodiscard]] Result<void> register_skin_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                    const render::PbrLightData& lights);
    void release_characters();
    [[nodiscard]] Result<std::string> character_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> character_drive_json(std::string_view params);
    void bind_character_hooks(ai_bridge::McpEngineHooks& hooks);
    // Item 221 (Phase F2-a): facial player of characters (runtime_facial.cpp) and the game-thread
    // coroutine scheduler (runtime_coro.cpp). Both exist only after a facial.* / coro.* call, so a
    // scene that never uses them runs exactly as before.
    struct CoroRuntime;
    struct CoroRuntimeDeleter {
        void operator()(CoroRuntime* p) const noexcept;
    };
    std::unique_ptr<CoroRuntime, CoroRuntimeDeleter> coro_rt;
    /// Once per simulation step (paused steps: scale 0): resumes due coroutines. No-op without coro_rt.
    void tick_coro(f32 unscaled_dt, f32 time_scale);
    void register_coro_tools(ai_bridge::IMcpToolRegistry& registry);
    [[nodiscard]] coro::Scheduler& coro_scheduler(); ///< creates coro_rt on the first use
    void register_facial_tools(ai_bridge::IMcpToolRegistry& registry);
    void register_audio_tools(ai_bridge::IMcpToolRegistry& registry); ///< runtime_audio_mcp.cpp
    // Item 229 (Phase F3-A): modular room-door level generator & subsystem inspector (lazy, zero-cost when off).
    struct InspectorRuntime;
    struct InspectorRuntimeDeleter {
        void operator()(InspectorRuntime* p) const noexcept;
    };
    std::unique_ptr<InspectorRuntime, InspectorRuntimeDeleter> inspector_rt;
    void install_inspector_adapters();
    void register_level_gen_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
    void register_inspector_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
    // Phase G2-a: sparse-override prefabs & Undo/Redo command stack (lazy: null until accessed).
    struct PrefabEditRuntime;
    struct PrefabEditRuntimeDeleter {
        void operator()(PrefabEditRuntime* p) const noexcept;
    };
    std::unique_ptr<PrefabEditRuntime, PrefabEditRuntimeDeleter> prefab_edit_rt;
    [[nodiscard]] PrefabEditRuntime& ensure_prefab_edit();
    void register_prefab_edit_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
    void register_anim_graph_tools(ai_bridge::IMcpToolRegistry& registry); // Phase G3-a
    // Item 235 (Phase G1-b): Game Flow & RmlUi 6.3 frontend UI (default off: null until enabled).
    struct FlowUiRuntime;
    struct FlowUiRuntimeDeleter {
        void operator()(FlowUiRuntime* p) const noexcept;
    };
    std::unique_ptr<FlowUiRuntime, FlowUiRuntimeDeleter> flow_ui_rt;
    void shutdown_flow_ui();
    void register_flow_ui_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
    [[nodiscard]] bool coro_inspector_snapshot(u64& frame, f64& time_s, f32& time_scale, u32& live,
                                               u64& spawned, u64& finished, u64& cancelled,
                                               u32& resumes_last, f64& last_ms, f64& max_ms) const noexcept;
    [[nodiscard]] Result<f32> coro_inspector_set_time_scale(f32 scale);
    void coro_inspector_cancel_all();
    /// Resolves a tool path (relative = scene folder) and keeps it inside the allowed roots.
    [[nodiscard]] Result<std::filesystem::path> f2a_tool_path(const std::string& path) const;
    /// Plays `clip` on the facial layer of the character labelled `entity` ("" = every character).
    [[nodiscard]] Result<u32> facial_play_clip(const std::string& entity, std::shared_ptr<const facial::FacialClip> clip,
                                               const std::string& layer, f32 fade_in_s, f32 fade_out_s);
    /// Runs fn(entity_id, instance, facial) for every animated character labelled `entity` ("" = all);
    /// create = true builds the face shapes / player on first use (runtime_character_state.hpp).
    template <typename Fn>
    [[nodiscard]] Result<u32> facial_each(const std::string& entity, bool create, Fn&& fn);
    /// True while the layer of the first matching character still plays a clip.
    [[nodiscard]] bool facial_layer_playing(const std::string& entity, const std::string& layer) const;
    // Item 205 (Phase D1-c): forensics (runtime_forensics*.cpp). The state object exists only while
    // the scene has a ForensicScan / ForensicScannable / ForensicOverlay / ForensicHologram /
    // ForensicTimeline / Destructible component.
    struct ForensicsRuntime;
    struct ForensicsRuntimeDeleter {
        void operator()(ForensicsRuntime* p) const noexcept;
    };
    std::unique_ptr<ForensicsRuntime, ForensicsRuntimeDeleter> forensics;
    // PortraitPerson components (runtime_portrait.cpp); nothing exists while the scene has none.
    struct PortraitRuntime;
    struct PortraitRuntimeDeleter {
        void operator()(PortraitRuntime* p) const noexcept;
    };
    std::unique_ptr<PortraitRuntime, PortraitRuntimeDeleter> portraits;
    [[nodiscard]] Result<void> composite_portraits(const glm::vec3& eye, const glm::mat4& view, const glm::mat4& proj);
    /// Per rendered frame before the scene draws are collected: timeline key / scrub (rigid tracks
    /// are posed for this render only and restored by end_forensics_frame).
    void begin_forensics_frame();
    void end_forensics_frame();
    /// After the characters: destructibles (pre-fracture, break, shard draws).
    [[nodiscard]] Result<void> update_forensic_debris(std::vector<render::PbrDrawItem>& draws);
    /// After the PostFX registration: scan / hologram / overlay passes (none without them).
    [[nodiscard]] Result<void> register_forensic_passes(render::RenderGraph& graph, const render::PbrCameraData& camera);
    /// True while a ForensicTimeline scrubs: simulation steps run as paused steps.
    [[nodiscard]] bool forensic_scrubbing() const noexcept;
    /// update_characters hooks: the recorded pose while scrubbing (true = use model / palette), and
    /// recording of the live pose on keyframes.
    [[nodiscard]] bool forensic_character_pose(u64 entity, u32 joints, Mat4& model, std::vector<Mat4>& palette);
    void forensic_record_character(u64 entity, const Mat4& model, std::span<const Mat4> palette);
    void release_forensics();
    void release_level_forensics(); ///< level swap: drops the state, keeps the compiled renderer
    [[nodiscard]] bool forensic_draws_possible() const; ///< scan / hologram / overlay components exist
    bool ensure_forensic_renderer(); ///< builds the passes once; false = unavailable
    [[nodiscard]] Result<std::string> forensics_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> forensics_scan_json(std::string_view params);
    [[nodiscard]] Result<std::string> forensics_timeline_json(std::string_view params);
    [[nodiscard]] Result<std::string> forensics_break_json(std::string_view params);
    void bind_forensics_hooks(ai_bridge::McpEngineHooks& hooks);
    [[nodiscard]] Result<std::string> forensics_status_with(const std::vector<f32>& hash_times, f64 last_break_ms);
    /// Destructible of `e` (its forensics->destructs entry): fracture + upload + shard shapes.
    [[nodiscard]] Result<void> forensic_fracture(flecs::entity e, const ecs::Destructible& dc, const ecs::Transform& tr);
    /// Spawns the shard bodies (fracturing first in "runtime" mode); returns the break CPU ms.
    [[nodiscard]] Result<f64> forensic_shatter(flecs::entity e, ecs::Destructible& dc, const ecs::Transform& tr,
                                               std::optional<Vec3> impact_world, std::optional<Vec3> direction);
    // Item 208 (Phase D1-d): narrative graph, hints, camera director, greybox telemetry
    // (runtime_narrative*.cpp). The state object exists only while the scene has a NarrativeDirector /
    // NarrativeClue / CameraDirector / CameraShot / GreyboxTelemetry component.
    // Item 213 (Phase E3): VoxelVolume streaming / meshing / colliders (runtime_voxel*.cpp). The state
    // object exists only while the scene has an enabled VoxelVolume (the first one is used).
    struct VoxelRuntime;
    struct VoxelRuntimeDeleter {
        void operator()(VoxelRuntime* p) const noexcept;
    };
    std::unique_ptr<VoxelRuntime, VoxelRuntimeDeleter> voxels;
    /// After the debris: streams / meshes the volume around `camera`, uploads finished chunk meshes,
    /// swaps LOD0 colliders and appends the shown chunks.
    [[nodiscard]] Result<void> update_voxels(const Vec3& camera, std::vector<render::PbrDrawItem>& draws);
    void release_voxels();
    [[nodiscard]] Result<std::string> voxel_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> voxel_edit_json(std::string_view params);
    [[nodiscard]] Result<std::string> voxel_status_with(f64 edit_wait_ms, std::array<f32, 3> edit_center,
                                                        bool seam_audit);
    void bind_voxel_hooks(ai_bridge::McpEngineHooks& hooks);
    struct NarrativeRuntime;
    struct NarrativeRuntimeDeleter {
        void operator()(NarrativeRuntime* p) const noexcept;
    };
    std::unique_ptr<NarrativeRuntime, NarrativeRuntimeDeleter> narrative;
    std::unique_ptr<AssetHotReload, AssetHotReloadDeleter> asset_reload; ///< Phase G2-b, null = off
    void start_asset_hot_reload();
    void pump_asset_hot_reload();
    /// Per rendered frame before the camera is collected: scan-revealed clues, hints, camera
    /// director (writes the camera Transform / fov), telemetry samples. No-op without components.
    void update_narrative();
    void release_narrative();
    void update_camera_directors(f32 dt);
    /// Fires `node` on the live graph (recorded on NarrativeDirector.fired, hints reset); false when
    /// there is no graph or the node is not enabled.
    bool narrative_fire_node(u32 node);
    void narrative_load_graph(const ecs::NarrativeDirector& nd);
    void narrative_update_highlight(bool enabled);
    void sample_telemetry(f32 dt);
    [[nodiscard]] Result<std::string> narrative_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> narrative_act_json(std::string_view params);
    [[nodiscard]] Result<std::string> narrative_hint_json(std::string_view params);
    [[nodiscard]] Result<std::string> narrative_export_ink_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_director_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_look_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_telemetry_json(std::string_view params);
    void bind_narrative_hooks(ai_bridge::McpEngineHooks& hooks);
    // Phase K camera rig (runtime_camera_rig*.cpp): render-only offsets, lens, near fade, comfort. The
    // state object is created by the first rig, impulse, near fade or non-default comfort setting.
    struct CameraRigRuntime;
    struct CameraRigRuntimeDeleter {
        void operator()(CameraRigRuntime* p) const noexcept;
    };
    std::unique_ptr<CameraRigRuntime, CameraRigRuntimeDeleter> camera_rig_rt;
    struct CameraClock {
        f32 game_dt = 0.0f;
        f32 real_dt = 0.0f;
        bool host = false; ///< set_camera_frame_time was called
    } camera_clock;
    camera::Comfort camera_comfort;
    /// What the running cutscene asks of the lens. gameplay = share of the gameplay camera.
    struct SequenceOptics {
        bool any = false;
        f32 gameplay = 1.0f;
        f32 f_stop = 0.0f;             ///< 0 = not set
        f32 focus_m = 10.0f;
        f32 shutter_angle_deg = -1.0f; ///< < 0 = not set
        f32 move_strength = 1.0f;
        std::string focus_entity;
        std::string move;
    };
    [[nodiscard]] SequenceOptics sequence_optics() const;
    CameraRigRuntime& ensure_camera_rig();
    [[nodiscard]] flecs::entity live_camera();
    void add_camera_impulse(const camera::Impulse& impulse);
    void update_camera_fade(flecs::entity camera, const ecs::Transform& tr);
    /// Edits this frame's copies of the camera and post settings.
    void update_camera_rig(flecs::entity entity, ecs::Transform& tr, ecs::Camera& cam, ecs::CameraOffset& offset,
                           render::PostFxSettings& post, f32 aspect);
    [[nodiscard]] Result<flecs::entity> rig_entity(std::string_view params, const char* tool);
    [[nodiscard]] Result<std::string> camera_rig_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_impulse_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_optics_json(std::string_view params);
    [[nodiscard]] Result<std::string> camera_comfort_json(std::string_view params);
    void register_camera_rig_tools(ai_bridge::IMcpToolRegistry& registry);
    // Item 239 (Phase G2-c): trigger volumes and the cutscene sequencer (runtime_triggers.cpp,
    // runtime_sequencer*.cpp). The state object is created by the first TriggerVolume step or the first
    // sequence.* / trigger.teleport call; without them no code path changes.
    struct SequencerRuntime;
    struct SequencerRuntimeDeleter {
        void operator()(SequencerRuntime* p) const noexcept;
    };
    std::unique_ptr<SequencerRuntime, SequencerRuntimeDeleter> sequencer_rt;
    /// While it lives the scene shows its gameplay values: around saves, snapshots and scene.patch.
    struct SequencerSuspend {
        explicit SequencerSuspend(Impl& impl);
        ~SequencerSuspend();
        SequencerSuspend(const SequencerSuspend&) = delete;
        SequencerSuspend& operator=(const SequencerSuspend&) = delete;
        Impl& self;
    };
    void ensure_sequencer();
    void tick_sequencer(f32 dt);             ///< once per simulated step
    void sequencer_paused_step(f32 unscaled_dt); ///< pause menu, held or scrubbing simulation
    void update_sequencer_frame();           ///< per rendered frame, after the camera directors
    void reset_sequencer();                  ///< scene activation
    void sequencer_scene_rebuilt();          ///< entities re-created from JSON
    [[nodiscard]] bool sequence_installed() const noexcept;
    [[nodiscard]] bool sequence_holds_sim() const noexcept; ///< paused cutscene
    [[nodiscard]] bool sequence_blocks_input() const noexcept;
    /// update_characters hook: what the active sequence drives on this character.
    struct SequenceCharacter {
        bool moved = false;                                  ///< transform track: no path following
        const sequencer::AnimationState* animation = nullptr;
    };
    [[nodiscard]] bool sequence_character(flecs::entity e, SequenceCharacter& out) const;
    void register_sequencer_tools(ai_bridge::IMcpToolRegistry& registry);
    // Internals of runtime_sequencer*.cpp / runtime_triggers.cpp.
    void tick_triggers(f32 dt);
    [[nodiscard]] static u64 trigger_key(flecs::entity e);
    void teleport_entity(flecs::entity e, const ecs::Transform& tr);
    /// Parses `path` once (and its facial clips); the result, or the error, is in SequencerRuntime::assets.
    void prepare_sequence(const std::string& path, bool reload = false);
    [[nodiscard]] Result<void> start_sequence(const std::string& path, f64 start_s, bool paused, bool watch);
    void refresh_sequence(); ///< evaluate at the player time and apply
    [[nodiscard]] bool skip_active_sequence();
    void stop_active_sequence();
    void consume_sequence_step(const sequencer::Step& step);
    void spawn_sequence_event(const sequencer::EventCue& cue, bool fast, u32 first_step);
    void cancel_sequence_events();
    void end_sequence(sequencer::EndReason reason);
    void poll_sequence_file(f32 dt);
    void apply_sequence_state();
    void release_sequence_overrides(bool finish);
    [[nodiscard]] sequencer::CameraPose sequence_gameplay_pose();
    void write_sequence_camera(const sequencer::CameraPose& pose, f32 weight, const camera::Inertializer* inertia = nullptr);
    void release_sequence_camera();
    void sequence_end_blend_out();
    void apply_sequence_blend_out();
    void tick_sequence_blend_out(f32 dt);
    void sync_sequence_audio();
    void stop_sequence_voices();
    [[nodiscard]] std::shared_ptr<const facial::FacialClip> sequence_facial_clip(const std::string& path);
    [[nodiscard]] static bool sequence_event_tool_allowed(std::string_view tool);
    [[nodiscard]] std::optional<std::vector<std::string>> character_clip_names(const std::string& entity);
    [[nodiscard]] Result<std::string> sequence_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> sequence_validate_json(std::string_view params);
    [[nodiscard]] Result<std::string> sequence_control_json(std::string_view params);
    [[nodiscard]] Result<std::string> trigger_status_json(std::string_view params);
    [[nodiscard]] Result<std::string> trigger_teleport_json(std::string_view params);
    void update_foliage_render();
    void update_grass_render();
    void update_wetness_render();
    void update_waterfall_render();
    /// FoliageStats of the last completed GPU frame (valid = false without rendered foliage).
    [[nodiscard]] ai_bridge::FoliageFrameReport foliage_frame_report();
    [[nodiscard]] ai_bridge::GrassFrameReport grass_frame_report();
    void destroy_foliage_gpu();
    [[nodiscard]] Result<void> build_foliage(const ecs::Transform& tr, const ecs::Terrain& terrain,
                                             const ecs::FoliageField& field);
    [[nodiscard]] Result<render::PbrFoliageMesh> upload_foliage_mesh(const std::string& key,
                                                                    const ecs::FoliageSpecies& species,
                                                                    const detail::FoliageMeshCpu& cpu);
    /// Passes every visible WaterSurface (oceans first, at most render::kMaxWaterBodies) to the PBR
    /// pipeline (none without one); call per frame.
    void update_water_render(const Vec3& camera);
    /// Interactive ripples (runtime_water_ripple.cpp): this frame's contacts for the closest body that
    /// wants them; no work without one.
    void update_water_ripples(const std::vector<render::PbrWaterData>& bodies, const Vec3& camera);
    void collect_water_contacts(f32 level, f32 dt, std::vector<render::WaterRippleContact>& out);
    WaterRippleTracker water_ripples;
    /// G06 / G4-c: picks this frame's RT scene mode (starts / stops rt_gi_pipeline) and sets
    /// rt_lighting_wanted; may turn `volume`'s probe GI on as the --rt-gi fallback. Call per frame
    /// before collecting RT draws.
    void update_rt_scene(ecs::PostProcessVolume& volume);
    u32 logged_render_width = 0; ///< last "Render resolution" log line
    QualityPreset logged_quality = QualityPreset::High;
    /// ECR-G09: passes every visible Decal to the PBR "decals" pass (runtime_decal.cpp); per frame.
    void update_decal_render();
    /// Item 176 light shaft cards (runtime_decal.cpp): sun-scaled beams for the "light_shafts" pass.
    void update_light_shaft_render(const render::PbrLightData& lights);
    /// Decal texture path -> resolved file (empty = missing); cleared with the scene.
    std::unordered_map<std::string, std::filesystem::path> decal_texture_paths;
    bool warned_water_mode = false;
    bool warned_water_spectrum = false;
    bool warned_water_foam_mask = false;
    bool warned_water_count = false;
    bool warned_water_extra_mask = false;
    /// WaterSurface.shore_foam_mask: outside texture_cache so a same-path edit or a file added later
    /// re-uploads (signature = scene dir, key and FileStampCache content stamp).
    struct WaterFoamMask {
        std::string signature;
        rhi::TextureHandle tex{};
    } water_foam_mask;
    FileStampCache water_foam_mask_files;
    FileStampCache render_graph_files;
    std::string render_graph_text; ///< cached graph JSON: not read from disk every frame
    std::string render_graph_stamp;
    [[nodiscard]] rhi::TextureHandle water_foam_mask_texture(const std::string& key);
    void destroy_water_foam_mask();
    /// Swaps the live world to the scene produced by `load_into` and re-initializes physics,
    /// audio and scripts for it.
    [[nodiscard]] Result<ecs::SceneDocument> activate_scene(
        const std::filesystem::path& scene_path,
        const std::function<Result<ecs::SceneDocument>(ecs::World&)>& load_into);
    void bind_mcp_tools(EngineRuntime& runtime);

    [[nodiscard]] Result<void> initialize_gpu();
    void shutdown_gpu();
    void clear_mesh_cache();
    /// Drops mesh_cache models whose source_stamp differs from their file under active_scene_dir
    /// (another scene folder, or the file changed); they upload again on first use.
    void evict_stale_models();
    [[nodiscard]] Result<CachedGpuModel*> get_or_upload_model(const std::string& mesh_key);
    /// GPU half of a model load (render thread); counts into model_upload_count.
    [[nodiscard]] Result<CachedGpuModel*> upload_prepared_model(PreparedModel& prepared);
    u64 model_upload_count = 0;
    u64 terrain_build_count = 0; ///< update_terrain_render rebuilds (RuntimeFrameStats::terrain_builds)
    u64 foliage_build_count = 0; ///< update_foliage_render rebuilds (RuntimeFrameStats::foliage_builds)
    /// begin_preload / poll_preload (runtime_preload.cpp). Futures join on destruction.
    struct PreloadState {
        std::vector<std::string> keys; ///< unique, not yet cached at begin_preload
        std::deque<std::future<std::shared_ptr<PreparedModel>>> in_flight;
        usize launched = 0;
        usize done = 0;
        std::string current;
        std::future<void> font; ///< forensic label atlas (seconds of CPU), process-wide cache
    } preload;
    /// accessibility.motion_blur = false: forces PostProcessVolume::motion_blur_enabled off.
    bool motion_blur_allowed = true;
    QualityPreset quality_preset = QualityPreset::High;
    /// Phase G4-c (runtime_scalability.cpp).
    render::HardwareProfile hardware;
    render::DynamicResolution dynamic_resolution;
    bool dynamic_resolution_active = false;
    bool render_scaling_allowed = true;
    bool full_resolution_capture = false; ///< a capture reads internal targets: render at its size
    u32 render_width = 0;                 ///< internal size of the current frame
    u32 render_height = 0;
    render::SpatialUpscaler upscaler;
    bool upscaled_frame = false; ///< "lit" of the last frame is the upscaler's output
    [[nodiscard]] GraphicsStatus graphics_status() const;
    [[nodiscard]] f32 next_render_scale();
    [[nodiscard]] Result<void> begin_frame_scaling();
    [[nodiscard]] Result<void> upscale_frame();
    /// Overrides the authored volume / sun of this frame (High changes nothing).
    static void apply_quality_preset(QualityPreset preset, ecs::PostProcessVolume& volume, ecs::DirectionalLight& sun);
    /// Invalid handle when the image cannot be loaded (the PBR pass then uses its fallback).
    [[nodiscard]] rhi::TextureHandle get_or_upload_texture(
        const std::filesystem::path& path,
        bool srgb,
        TextureData* predecoded = nullptr,
        u32 mip_strip_levels = 0, ///< > 0: HLOD atlas with a baked mip strip (runtime_renderer.cpp)
        bool cutout = false);     ///< base colour of a MASK / BLEND material (item 191 cutout mips)
    /// Creates and uploads one texture from its decoded mips and caches it under `key` (an
    /// invalid handle is cached too when creation or upload fails).
    rhi::TextureHandle upload_texture_mips(const std::string& key,
                                           const std::string& debug_name,
                                           const TextureData& data);
    /// Creates and uploads one texture from its decoded mips without caching it (invalid on failure).
    [[nodiscard]] rhi::TextureHandle create_texture_mips(const std::string& debug_name,
                                                         const TextureData& data);
    /// Decodes `path` (warned on failure) and creates an uncached texture; invalid on failure.
    [[nodiscard]] rhi::TextureHandle upload_uncached_texture(const std::filesystem::path& path, bool srgb);
    /// Uploads one not yet cached texture of `prepared` and returns its texture_cache key; nullopt
    /// when none is left (then upload_prepared_model only creates the buffers). Lets the streamer
    /// spend its frame budget one texture at a time.
    [[nodiscard]] std::optional<std::string> upload_next_texture(PreparedModel& prepared);
    /// `exact_timings`: block until this frame's GPU work finishes so its pass timings are
    /// reported (profile/capture). Otherwise timings lag one frame and the GPU overlaps the CPU.
    [[nodiscard]] Result<RuntimeFrameStats> render_frame_internal(
        const std::vector<std::string>& extra_aov_outputs, bool exact_timings = false);
    u64 prev_frame_last_submission = 0;
    [[nodiscard]] Result<std::vector<std::string>> capture_aov_internal(
        const ai_bridge::AovCaptureRequest& request);
    /// render.profile_frame (runtime_profile.cpp).
    [[nodiscard]] Result<ai_bridge::FrameReport> profile_frame_internal(const ai_bridge::ProfileFrameRequest& request);
    /// MCP "warnings": of one entity, one material file, or (both empty) the scene
    /// (runtime_warnings.cpp).
    [[nodiscard]] std::vector<ai_bridge::AssetWarning> collect_asset_warnings(
        std::string_view entity_id, const std::filesystem::path& material);
    /// Drops failed texture uploads from the cache, so an edited asset is tried again.
    void retry_failed_textures() {
        std::erase_if(texture_cache, [](const auto& entry) { return !entry.second.is_valid(); });
    }
    void log_resource_stats_if_due();
    [[nodiscard]] u64 material_texture_bytes() const noexcept {
        u64 total = 0;
        for (const auto& [key, tex] : texture_cache) total += device->texture_memory_bytes(tex);
        return total;
    }
    [[nodiscard]] rhi::TextureHandle resolve_aov_texture(std::string_view aov_name) const noexcept;
    /// Sets config.width/height and resizes the post-fx targets (runtime_screenshot.cpp).
    [[nodiscard]] Result<void> set_render_size(u32 width, u32 height);
    /// Restores the live render size on every exit path of a temporary capture resolution.
    struct LiveSizeRestore {
        Impl& self;
        u32 width;
        u32 height;
        ~LiveSizeRestore();
    };
    /// True while particles must not advance (time scale 0 or a screenshot warm-up).
    [[nodiscard]] bool particles_frozen() const noexcept;
    bool capture_in_progress = false;
    /// PostProcessVolume::lut_texture as a 1024x32 strip, or invalid (missing / wrong size).
    [[nodiscard]] rhi::TextureHandle resolve_color_lut(const ecs::PostProcessVolume& volume);

    /// ECR-G09 World Partition (runtime_streaming.cpp): launches / commits / unloads cells around
    /// the primary camera and toggles HLOD proxies. Called at the start of every rendered frame
    /// (`render`: it closes the frame's commit budget) and once per step_simulation call.
    void update_streaming(bool render = false);
    /// Joins the workers, destroys every streamed entity and releases its models. `immediate`
    /// (shutdown) waits for the GPU and destroys evicted buffers now instead of deferring them.
    void reset_streaming(bool immediate = false);
    [[nodiscard]] StreamingStats collect_streaming_stats() const;
    void commit_streamed_cells();
    /// Destroys a cell's entities and releases its model references (any state -> Unloaded).
    void unload_streamed_cell(streaming::Cell& cell);
    /// Drops one reference per key (evicting models that reach zero) and clears `keys`.
    void release_model_refs(std::vector<std::string>& keys);
    /// Drops a streamer-uploaded model from mesh_cache (and its now unused textures); the GPU
    /// objects are destroyed destroy_delay_frames later, once their last submission completed.
    void evict_streamed_model(const std::string& key);
    /// Destroys (delayed) textures upload_next_texture staged for a model that no cached model
    /// references, e.g. its cell unloaded mid-commit; clears `keys`.
    void release_staged_textures(std::vector<std::string>& keys);
    /// True while a model still committing (cell or HLOD) staged the texture `key`: evictions keep it.
    [[nodiscard]] bool texture_staged(const std::string& key) const;
    /// Erases the motion-vector history of an entity's model instances.
    void forget_motion(flecs::entity e);
    // Item 236 (runtime_world_stream.cpp): scene transitions + persistent world. Created by the first
    // API / MCP call, so a host that never uses them runs exactly as before.
    struct WorldStreamRuntime;
    struct WorldStreamRuntimeDeleter {
        void operator()(WorldStreamRuntime* p) const noexcept;
    };
    std::unique_ptr<WorldStreamRuntime, WorldStreamRuntimeDeleter> world_stream;
    WorldStreamRuntime& ensure_world_stream();
    /// Start of every EngineRuntime::render_frame (not captures): one transition step.
    void update_world_stream();
    void launch_world_stream_jobs();
    void launch_world_stream_level_jobs();
    void upload_world_stream_units();
    /// One render-thread step of the swap per frame; true once the new level is active.
    [[nodiscard]] Result<bool> step_world_stream_swap();
    [[nodiscard]] Result<void> swap_level();
    void retire_level_gpu(const std::filesystem::path& next_dir);
    /// After the warm-up: retires textures no frame of the new level looked up.
    void sweep_level_textures();
    void drop_world_stream_load();
    /// load_scene_file() replaced the level: a running transition ends (Cancelled, or Failed once swapping).
    void supersede_world_stream();
    /// Shutdown: joins the workers and destroys everything the queue still holds.
    void release_world_stream();
    /// While set, get_or_upload_texture records every key it is asked for (sweep_level_textures).
    std::unordered_set<std::string>* texture_touch = nullptr;
    void register_world_stream_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime);
#ifdef YR_RUNTIME_HAS_PHASE3
    /// Collision geometry a transition's worker already read for the scene being activated.
    std::unordered_map<std::string, std::shared_ptr<const physics::MeshColliderSource>> collision_prefetch;
    /// Same for character files (CharacterRuntime::asset key); emptied when the new level is revealed.
    CharacterPrefetch character_prefetch;
#endif
    /// Declared last: destroyed first, joining its worker threads before anything they use.
    std::shared_ptr<streaming::StreamingState> streaming;
};

namespace detail {

/// MSDF atlas of a monospace font (empty path = system font), built once per process and thread-safe.
[[nodiscard]] Result<std::shared_ptr<const asset::MsdfAtlas>> terminal_font_atlas(const std::filesystem::path& custom);
[[nodiscard]] std::filesystem::path screen_font_file(const std::filesystem::path& scene_dir, const std::string& font);

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8);
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path find_repo_file(const std::filesystem::path& rel_path);
/// Item 211: asset::load_gltf_scene, or the lossless .yrscene cache under YR_MESH_CACHE_DIR when
/// that variable is set (runtime_mesh_cache.cpp). Unset = exactly load_gltf_scene.
[[nodiscard]] Result<asset::SceneAsset> load_gltf_scene_cached(const std::filesystem::path& model_path);
[[nodiscard]] std::filesystem::path resolve_scene_asset_path(
    const std::filesystem::path& active_scene_dir,
    std::string_view asset_path_utf8);
[[nodiscard]] std::string aov_to_rdg_resource(std::string_view aov_name);
/// texture_cache key of a material texture (`cutout`: the sRGB base colour of an alpha-tested
/// material, decoded with the item 191 cutout mips; a separate entry from the plain one).
[[nodiscard]] std::string texture_cache_key(const std::filesystem::path& path, bool srgb, bool cutout = false);
/// Whether a material alpha-tests (MASK: cutoff > 0) or blends its base colour alpha. Only those
/// get the cutout mips: an OPAQUE material shows the RGB under alpha 0 as authored.
[[nodiscard]] bool is_cutout_material(f32 alpha_cutoff, bool transparent) noexcept;
/// Identity of the file a MeshRenderer key loads from `scene_dir`: normalized resolved path plus
/// mtime and size ("-" when missing). Procedural keys stamp as themselves.
[[nodiscard]] std::string model_source_stamp(const std::filesystem::path& scene_dir, const std::string& key);
/// Terrain heights in entity-local meters (height_offset + height_scale * normalized sample).
[[nodiscard]] Result<std::vector<f32>> load_terrain_heights(const std::filesystem::path& scene_dir,
                                                            const ecs::Terrain& terrain);
/// Item 213: decoded Terrain.control_map (runtime_terrain_control.cpp).
struct TerrainControlMap {
    std::vector<u32> texels; ///< heightmap_width x heightmap_height, row-major
    bool has_holes = false;  ///< some texel has the hole bit
    u32 max_layer = 0;       ///< highest base / overlay layer id referenced
};
/// Loads Terrain.control_map (`.r32`: little-endian uint32 per heightmap sample).
[[nodiscard]] Result<TerrainControlMap> load_terrain_control(const std::filesystem::path& scene_dir,
                                                             const ecs::Terrain& terrain);
/// World-space surface height over every terrain of `world` (empty function without terrains) for
/// grounded placement. Fails when a terrain heightmap cannot be loaded.
[[nodiscard]] Result<scene::TerrainHeightFn> make_terrain_height_fn(
    ecs::World& world, const std::filesystem::path& scene_dir);
/// Terrain asset key -> path (scene-relative, else the key itself), as the terrain builder loads it.
[[nodiscard]] std::filesystem::path resolve_terrain_asset(const std::filesystem::path& scene_dir,
                                                          std::string_view key);
/// FileStampCache stamp of `keys` (empty keys skipped; a missing file stamps "-").
/// mtime/size stamp of `keys`, refreshed at most once per FileStampCache::kFileStampInterval.
/// New keys are stamped inline; `background` refreshes run on a worker and apply when ready.
[[nodiscard]] const std::string& file_stamp(FileStampCache& cache, const std::filesystem::path& scene_dir,
                                            const std::vector<std::string>& keys, bool background);
/// PbrWaterData of a WaterSurface (textures left invalid) at wave clock time_seconds.
[[nodiscard]] render::PbrWaterData water_render_data(const ecs::WaterSurface& surface, f32 time_seconds);

/// Names a FoliageSpecies.part_materials key can match for one part of a foliage mesh.
struct FoliagePartNames {
    std::string material; ///< glTF material name (empty without one)
    std::string mesh;     ///< glTF mesh name of the part
};
/// Which part_materials entries apply to each part (in list order), and the entries matching none.
/// A key matches a part by glTF material name, glTF mesh name or "#<part index>"; the first 16 count.
struct FoliagePartAssignment {
    std::vector<std::vector<usize>> per_part;
    std::vector<usize> unmatched;
};
/// Every mesh placement of a model file merged into one foliage mesh (node transforms baked in,
/// file order): parts keep their material and glTF material / mesh names.
struct FoliageMergedMesh {
    asset::MeshAsset mesh;
    std::vector<CachedMeshPart> parts;
    std::vector<FoliagePartNames> names; ///< parallel to parts
};
[[nodiscard]] FoliageMergedMesh merge_foliage_model(const CachedGpuModel& model);
/// Phase B2: CPU half of upload_foliage_mesh (merge, vertex conversion, pivot bake). Pure, so
/// build_foliage runs one per mesh key on worker threads instead of serially on the frame thread.
struct FoliageMeshCpu {
    FoliageMergedMesh merged;
    std::vector<render::FoliageVertex> verts;
    render::FoliagePivots pivots;
};
[[nodiscard]] FoliageMeshCpu prepare_foliage_mesh_cpu(const CachedGpuModel& model);

/// Item 236: FoliageField work done on workers while a level loads; build_foliage() takes what matches.
struct FoliagePrefetch {
    std::string signature; ///< foliage_signature of the scatter inputs
    std::optional<render::foliage::ScatterResult> scatter;
    std::map<std::string, std::optional<FoliageMeshCpu>> meshes; ///< MeshRenderer key (stable nodes)
};
/// Heightmap / mask reads and the deterministic scatter (thread-safe; warns about unusable species).
[[nodiscard]] Result<render::foliage::ScatterResult> prepare_foliage_scatter(const std::filesystem::path& scene_dir,
    const ecs::Transform& tr, const ecs::Terrain& t, const ecs::FoliageField& f);
[[nodiscard]] std::string foliage_signature(const std::filesystem::path& scene_dir, const ecs::Transform& tr,
                                            const ecs::Terrain& t, const ecs::FoliageField& f);
[[nodiscard]] std::string terrain_signature(const std::filesystem::path& scene_dir, const ecs::Terrain& t);
[[nodiscard]] Result<TerrainCpu> prepare_terrain_cpu(const std::filesystem::path& scene_dir, const ecs::Terrain& t, bool bc);

[[nodiscard]] FoliagePartAssignment assign_foliage_part_materials(std::span<const FoliagePartNames> parts,
                                                                  std::span<const ecs::FoliagePartMaterial> overrides);
/// ECR-G15: whether a part_materials key names this part (glTF material, glTF mesh or "#<index>").
[[nodiscard]] bool part_material_matches(const ecs::FoliagePartMaterial& o, const FoliagePartNames& part,
                                         usize part_index);

/// Uploads a `.yun.mat` texture (path, srgb, cutout) through a runtime's texture cache.
using MaterialTextureLoader =
    std::function<rhi::TextureHandle(const std::filesystem::path&, bool, bool)>;

/// Binds the loader `apply_material_file` uses on this thread for the guard's lifetime and
/// restores the previous binding on scope exit (early return or exception included).
class MaterialTextureLoaderScope {
public:
    explicit MaterialTextureLoaderScope(MaterialTextureLoader loader);
    ~MaterialTextureLoaderScope();
    MaterialTextureLoaderScope(const MaterialTextureLoaderScope&) = delete;
    MaterialTextureLoaderScope& operator=(const MaterialTextureLoaderScope&) = delete;

private:
    MaterialTextureLoader previous_;
};

/// Overrides `out_mat` with the scalars/vectors/textures of a `.yun.mat.json`
/// (missing/invalid file: no-op). Textures load only inside a MaterialTextureLoaderScope.
/// Parsed documents are cached by path and re-read only when the file's last_write_time changes
/// (checked once per advance_material_cache_frame).
void apply_material_file(const std::filesystem::path& scene_dir,
                         const std::string& mat_rel_path,
                         render::PbrMaterialData& out_mat);
#ifdef YR_RUNTIME_HAS_PHASE3
/// CPU collision geometry of a MeshRenderer key (renderer key resolution; a missing or broken
/// file yields nullptr, never the renderer's fallback sphere). Thread-safe.
[[nodiscard]] std::shared_ptr<physics::MeshColliderSource> load_collision_model(
    const std::filesystem::path& scene_dir, std::string_view key);
[[nodiscard]] std::shared_ptr<physics::HeightfieldSource> make_heightfield_source(const ecs::Terrain& terrain,
                                                                                  std::vector<f32> heights);
#endif

/// Terrain.compress_layers honored only when the device has BC formats; otherwise warns once
/// (`warned`) and the layers stay RGBA8.
[[nodiscard]] bool terrain_use_bc(bool requested, bool supported, bool& warned);

/// Current problems of one material file; `load_failed(path, srgb)` tells whether the GPU upload of
/// a texture already failed (runtime_material.cpp).
[[nodiscard]] std::vector<ai_bridge::AssetWarning> material_warnings(
    const std::filesystem::path& scene_dir, const std::string& mat_rel_path,
    const std::function<bool(const std::filesystem::path&, bool)>& load_failed);
/// Item 236: textures `mat_rel_path` will look up when drawn (no GPU access; any thread).
struct MaterialTextureUse {
    std::filesystem::path path;
    bool srgb = false;
    bool cutout = false;
};
[[nodiscard]] std::vector<MaterialTextureUse> material_texture_uses(const std::filesystem::path& scene_dir,
                                                                    const std::string& mat_rel_path);
/// Resolved files of every material parsed so far (hot reload watches them).
[[nodiscard]] std::vector<std::filesystem::path> material_files();
/// "" when `file` is valid material JSON, else what is wrong with it.
[[nodiscard]] std::string check_material_file(const std::filesystem::path& file);
/// Starts a new material-cache frame: the next lookup of each material re-checks its mtime.
void advance_material_cache_frame() noexcept;
/// `.yun.mat.json` files opened and read so far (process-wide; tests).
[[nodiscard]] u64 material_file_read_count() noexcept;
/// Latest material texture warnings (also logged), oldest first (process-wide).
[[nodiscard]] std::vector<std::string> material_diagnostics();
/// Forgets every parsed material (and its texture lookups): the next use reads the files again.
void invalidate_material_cache();
/// The entity named by `id`: its scene id ("parent__leaf") first, then leaf name or Name.
/// Only entities with component `T` are considered; 0 if none.
template <class T>
[[nodiscard]] u64 find_scene_entity(ecs::World& world, std::string_view id) {
    u64 by_scene_id = 0;
    u64 by_name = 0;
    world.raw().each([&](flecs::entity e, const T&) {
        std::string scene_id = e.name().c_str();
        for (flecs::entity p = e.parent(); p.is_valid() && p.name().size() > 0; p = p.parent()) {
            scene_id = std::string(p.name().c_str()) + "__" + scene_id;
        }
        const ecs::Name* name = e.try_get<ecs::Name>();
        if (scene_id == id) {
            by_scene_id = e.id();
        } else if (id == std::string_view(e.name().c_str()) || (name != nullptr && name->value == id)) {
            by_name = e.id();
        }
    });
    return by_scene_id != 0 ? by_scene_id : by_name;
}

/// RuntimeConfig::pipeline_cache_dir, else YR_PIPELINE_CACHE_DIR ("off"/"0" = none), else
/// %LOCALAPPDATA%/YunReal/pipeline-cache (runtime_renderer.cpp).
[[nodiscard]] std::filesystem::path resolve_pipeline_cache_dir(const std::filesystem::path& configured);

/// A camera with a Transform, by scene id or name (see find_scene_entity); 0 if none.
[[nodiscard]] inline u64 find_camera_entity(ecs::World& world, std::string_view id) {
    const u64 found = find_scene_entity<ecs::Camera>(world, id);
    return found != 0 && flecs::entity(world.raw(), found).has<ecs::Transform>() ? found : 0;
}

} // namespace detail

/// Renders from `camera` (0 = live) for the guard's lifetime. A warm-up or another viewpoint must
/// not blend history from the live view, nor leave its own, nor become the reported camera_view.
struct EngineRuntime::Impl::CaptureViewScope {
    Impl& self;
    f32 adapt_time;
    CameraView view;
    bool fresh;

    CaptureViewScope(Impl& impl, u64 camera, bool reset)
        : self(impl), adapt_time(impl.adapt_time_seconds), view(impl.last_camera_view), fresh(reset) {
        self.capture_camera = camera;
        reset_history();
    }
    CaptureViewScope(const CaptureViewScope&) = delete;
    CaptureViewScope& operator=(const CaptureViewScope&) = delete;
    ~CaptureViewScope() {
        self.capture_camera = 0;
        self.adapt_time_seconds = adapt_time;
        self.last_camera_view = view;
        reset_history();
    }
    void reset_history() {
        if (fresh) {
            self.postfx_pipeline.reset_history();
            self.has_prev_view_proj = false;
        }
    }
};

} // namespace yr::runtime
