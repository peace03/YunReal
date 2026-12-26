#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/camera/post_offset.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/scene/scene_manager.hpp"
#include "yunreal/vfs/pak_vfs.hpp"
#include "yunreal/world_stream/deferred_destroy.hpp"
#include "yunreal/world_stream/entity_guid.hpp"
#include "yunreal/world_stream/persistent_world.hpp"
#include "yunreal/world_stream/transition.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::physics {
class PhysicsWorld;
}
namespace yr::nav {
class NavMesh;
}
namespace yr::inspector {
class SubsystemInspector;
}
namespace yr::prefab {
class PrefabRegistry;
class CommandStack;
}
namespace yr::animation {
class AnimationSystem;
}
namespace yr::audio {
class AudioEngine;
}
namespace yr::script {
class IScriptEngine;
}

namespace yr::hot_reload {
class HotReloader;
}

namespace yr::runtime {

/// Configuration for initializing EngineRuntime (headless or windowed).
struct RuntimeConfig {
    bool headless = true;
    bool enable_validation = true;
    bool enable_gpu_timestamps = true;
    bool enable_rhi = true;
    bool enable_physics = true;
    bool enable_audio = true;
    bool enable_animation = true;
    bool enable_scripts = true;
    bool enable_meshlets = false;
    bool enable_rt_gi = false;
    /// Trace RT-GI at half resolution and bilaterally upsample it in the composite.
    bool rt_gi_half_res = false;
    /// Phase G4-c: create the device as on a GPU without the RT extensions (compatibility fallback).
    bool force_no_rt = false;
    /// Use ray query even where the driver emulates it on shader cores (GTX; very slow).
    bool allow_emulated_rt = false;
    /// Fixed internal render scale 0.5..1 (0 = the quality preset's); below 1 the frame is upscaled.
    f32 render_scale = 0.0f;
    /// Dynamic resolution GPU budget in ms: 0 = automatic (windowed play on Low / Medium, 15 ms),
    /// > 0 = always on with that budget, < 0 = off.
    f32 dynamic_resolution_ms = 0.0f;
    bool enable_particles = true;
    bool enable_hot_reload = true;
    u32 width = 640;
    u32 height = 360;
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    std::filesystem::path ts_sdk_dir;
    std::filesystem::path shader_root;
    platform::IWindow* window = nullptr;
    /// Restricts MCP tool path arguments to these roots; empty = unrestricted.
    std::vector<std::filesystem::path> allowed_path_roots{};
    /// Extra folders (the game project) MCP disk tools may use when allowed_path_roots is empty.
    std::vector<std::filesystem::path> writable_roots{};
    /// Re-check watched asset files (terrain, foliage, water mask, render graph) on a worker, so
    /// the periodic stat never stalls a frame (a change applies a few frames later). false = check
    /// on the render thread (deterministic tests).
    bool background_file_checks = true;
    /// ECR-G09 World Partition: load and commit cells inline on the calling thread with no
    /// per-frame budget (deterministic tests, offline captures). false = worker threads + budget.
    bool synchronous_streaming = false;
    /// ECR-G09: the CSM and G-Buffer passes skip streamed entities (cells, HLOD proxies) whose
    /// bounds miss the pass's clip volume. Output is identical either way; false = record every
    /// draw (comparison tests).
    bool cull_streamed_draws = true;
    /// Millisecond clock for the streaming commit budget; empty = steady_clock (tests inject one).
    std::function<f64()> streaming_clock{};
    /// Phase B2 persistent Vulkan pipeline cache folder. Empty = `YR_PIPELINE_CACHE_DIR` when set
    /// ("off" or "0" disables it), else %LOCALAPPDATA%/YunReal/pipeline-cache. Never changes pixels.
    std::filesystem::path pipeline_cache_dir{};
    /// Item 236: journal compute / ray query pipelines next to the pipeline cache, so scene transitions
    /// compile them on a worker (rhi::RhiDeviceDesc::compute_pipeline_journal). Never changes pixels.
    bool compute_pipeline_journal = false;
    /// Jolt body capacity (streamed worlds hold many static colliders).
    u32 physics_max_bodies = 8192;
    /// Phase G2-b: > 0 turns on asset hot reload (shaders, textures, materials, narrative graphs) with
    /// this debounce in ms (clamped to 50-150). 0 = off: nothing is watched or recorded.
    u32 asset_hot_reload_debounce_ms = 0;
};

/// ECR-G09 World Partition streaming counters (EngineRuntime::streaming_stats).
struct StreamingStats {
    bool active = false;             ///< a WorldPartition entity is driving the streamer
    u32 cells_loading = 0;           ///< on a worker (or queued)
    u32 cells_committing = 0;        ///< loaded, being committed under the frame budget
    u32 cells_active = 0;
    std::vector<std::array<i32, 2>> active_cells; ///< sorted (x, z)
    u64 cell_loads = 0;              ///< cells that became Active (cumulative)
    u64 cell_unloads = 0;            ///< Active / committing cells unloaded (cumulative)
    u64 load_failures = 0;           ///< missing or corrupt cell files (each warned once)
    u32 streamed_entities = 0;       ///< live entities created from cells
    u32 hlod_visible = 0;            ///< HLOD proxies drawn this frame
    u32 resident_models = 0;         ///< GPU model cache entries
    u32 resident_textures = 0;       ///< GPU texture cache entries
    u32 motion_entries = 0;          ///< previous-frame model matrices kept for motion vectors
    u32 pending_destroys = 0;        ///< evicted GPU batches waiting for their last submission
    u32 commit_units_last_update = 0;
    f64 commit_ms_last_update = 0.0;
};

/// Item 236: what the last scene transition cost and what it left behind (EngineRuntime::world_stream_stats).
struct WorldStreamStats {
    u64 swaps = 0;             ///< completed level swaps (cumulative)
    f64 prepare_ms = 0.0;      ///< worker: scene parse, material and collision reads
    f64 validate_ms = 0.0;     ///< render thread, one frame each, behind the cover:
    f64 snapshot_ms = 0.0;     ///<   rollback snapshot of the old level
    f64 retire_ms = 0.0;       ///<   old level -> deferred destroy queue
    f64 activate_ms = 0.0;     ///<   entities, physics, audio, scripts of the new level
    f64 upload_ms_max = 0.0;   ///< longest upload slice in one frame while loading
    u32 warm_frames = 0;
    u32 retired_models = 0;
    u32 retired_textures = 0;
    world_stream::DeferredDestroyStats deferred{};
    rhi::ComputePrewarmReport compute_prewarm{};
};

/// Per-entity transform delta emitted by deterministic simulation stepping.
struct EntityTransformDiff {
    std::string entity;
    std::array<f32, 3> prev_position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> prev_rotation_euler_deg{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_euler_deg{0.0f, 0.0f, 0.0f};
};

/// Deterministic simulation step output (Glaze-reflectable C++23 aggregate).
struct SimStepResult {
    u32 steps = 0;
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    u64 physics_state_hash = 0;
    u64 total_sim_steps = 0;
    std::vector<EntityTransformDiff> diffs;
    std::vector<std::string> logs;
};

/// Summary of script reload execution (Glaze-reflectable C++23 aggregate).
struct ScriptReloadSummary {
    bool ok = true;
    u32 reloaded_count = 0;
    f64 total_ms = 0.0;
    std::vector<std::string> modules;
    std::vector<std::string> diagnostics;
};

/// Metrics produced by EngineRuntime::render_frame().
struct RuntimeFrameStats {
    u64 frame_index = 0;
    u32 width = 0;
    u32 height = 0;
    f64 cpu_ms = 0.0;
    f64 gpu_ms = 0.0;
    u32 active_passes = 0;
    u32 draw_calls = 0; ///< GPU-reported draws; arrives one frame late (see take_pass_timings)
    u32 scene_draws = 0; ///< Opaque scene draws submitted this frame (one per instance x primitive)
    u32 scene_materials = 0; ///< distinct materials among scene_draws (profiling / capture frames only)
    u32 scene_instances = 0; ///< instances of scene_draws (profiling / capture frames only)
    u32 validation_errors = 0;
    u32 meshlets_visible = 0;
    u32 rt_instances = 0;
    u32 alive_particles = 0;
    u32 model_uploads = 0; ///< MeshRenderer models uploaded by this frame (0 after a finished preload)
    u64 terrain_texture_bytes = 0; ///< GPU bytes of the rendered Terrain's textures (mips, SVT page cache)
    u32 terrain_builds = 0; ///< Terrain GPU asset (re)builds by this frame (0 while its inputs are unchanged)
    u32 foliage_builds = 0; ///< FoliageField GPU scatter (re)builds by this frame
    ai_bridge::FoliageFrameReport foliage{}; ///< ECR-G03 counters of the last completed GPU frame
    ai_bridge::GrassFrameReport grass{};     ///< stage 2.5 grass counters of the last completed GPU frame
    std::array<u32, 3> mesh_lod_instances{}; ///< MeshRenderer node instances drawn at LOD0 / 1 / 2
    u64 material_texture_bytes = 0; ///< GPU bytes of the cached material textures (all mips)
    /// Phase B2 frame-pacing QA. Heap counts need the counting allocator (yr::heap_tracking) and
    /// core::set_heap_tracking_enabled(true); otherwise 0.
    u64 heap_allocations = 0;     ///< operator new calls (all threads) during this frame's CPU work
    u64 heap_bytes = 0;
    u32 pipelines_created = 0;    ///< pipelines created during this frame (first-use stutter)
    f64 pipeline_create_ms = 0.0; ///< wall time inside those creations
    u32 render_width = 0;         ///< internal size (Phase G4-c); width / height are the output size
    u32 render_height = 0;
};

/// begin_preload / poll_preload progress (models of the active scene, FoliageField species meshes).
struct PreloadProgress {
    u32 done = 0;
    u32 total = 0;
    std::string current; ///< MeshRenderer key uploaded by the last poll (empty if none)
    bool finished = true;
};

/// Unjittered camera of the last rendered frame, for host-side world -> screen UI.
struct CameraView {
    /// Column-major; clip = view_proj * (world, 1). Screen: x = (ndc.x * 0.5 + 0.5) * width,
    /// y = (0.5 - ndc.y * 0.5) * height (NDC +y is up).
    std::array<f32, 16> view_proj{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    /// Compass heading of the view direction: 0 = -Z (north), 90 = +X (east), 0..360.
    f32 heading_deg = 0.0f;
    /// Camera roll (Transform + CameraOffset z rotation), degrees.
    f32 roll_deg = 0.0f;
    bool valid = false; ///< false before the first rendered frame
};

/// Item 239 (Phase G2-c): action of the "sequence" input context, hold to skip.
inline constexpr std::string_view kSequenceSkipAction = "sequence_skip";

/// Item 239: what a host shows and blocks while a cutscene is active.
struct SequenceView {
    struct Subtitle {
        std::string key;            ///< string table key ("" = use text)
        std::string speaker;
        std::string text;
    };
    bool active = false;
    bool paused = false;
    bool authoring = false;         ///< opened with watch = true: keep the tool HUD on screen
    bool skippable = false;
    bool blocks_input = false;
    std::string name;
    f32 time_s = 0.0f;
    f32 duration_s = 0.0f;
    std::vector<Subtitle> subtitles;
};

/// Item 194 (Phase C1): one rendered frame of mouse input for the tactile interaction layer
/// (ecs::Interactor / ecs::Interactable); the next step_simulation call's steps share it.
struct InteractionInput {
    bool grab_held = false;
    bool grab_pressed = false;  ///< pressed since the previous input (latched by the host)
    bool throw_pressed = false;
    f32 drag_dx = 0.0f;         ///< mouse pixels this frame (+x right)
    f32 drag_dy = 0.0f;         ///< mouse pixels this frame (+y down)
};

struct InteractionEventInfo {
    std::string kind; ///< grab_begin | grab_end | thrown | grab_broke | opened | closed | valve_done | plugged | unplugged
    std::string entity;
    f32 value = 0.0f;
};

/// Live state of one ecs::Interactable (value: door rad / drawer m / valve turns / plug distance m).
struct InteractableInfo {
    std::string entity;
    std::string kind;
    f32 value = 0.0f;
    bool done = false;
};

/// Item 195: live state of one ecs::PressureDoor.
struct PressureDoorInfo {
    std::string entity;
    std::string state;
    f32 open_fraction = 0.0f;
};

/// Item 195: machines (pressure doors, pistons) and XPBD cables of the last step.
struct MachineInfo {
    u32 doors = 0;
    u32 pistons = 0;
    u32 cables = 0;
    u32 cable_particles = 0;
    u32 cable_contacts = 0;
    f32 cable_max_stretch = 0.0f;
    bool cable_non_finite = false;
    u32 cables_sleeping = 0;
    u32 cable_candidates = 0;
    f32 cable_rms_speed = 0.0f;
    f64 machines_ms = 0.0;  ///< doors + pistons CPU of the last step
    f64 cables_ms = 0.0;    ///< XPBD CPU of the last step
    std::vector<PressureDoorInfo> pressure_doors;
};

/// State of the interaction layer after the last step_simulation call (Glaze aggregate).
struct InteractionInfo {
    bool active = false; ///< the scene has an Interactable or Interactor
    std::string interactor;
    std::string hovered;
    std::string hovered_kind;
    std::string grabbed;
    bool captures_mouse = false; ///< a door / drawer / valve is dragged: do not turn the camera
    u32 mechanisms = 0;
    std::array<f32, 3> hand{0.0f, 0.0f, 0.0f};
    f32 grab_separation_m = 0.0f;
    f32 grab_force_n = 0.0f;
    u64 impacts_played = 0;  ///< impact one-shots started (ImpactAudio)
    u64 impacts_limited = 0; ///< impacts dropped by ImpactAudio.max_per_second
    f64 interact_ms = 0.0;      ///< interaction CPU of the last step_simulation call
    f64 impact_audio_ms = 0.0;  ///< impact-to-audio dispatch CPU of the last call (main thread)
    f64 impact_audio_ms_max = 0.0;
    bool render_interpolation = false;
    f32 render_alpha = 1.0f;
    std::vector<InteractionEventInfo> events; ///< since the last take (newest last, <= 64)
    std::vector<InteractableInfo> interactables;
    MachineInfo machines; ///< item 195
};

using LiveSyncCallback =
    std::function<void(std::string_view event_name, std::string_view payload_json)>;

/// Layer 4 unified engine runtime integrating ECS, Scene, Scripting, Physics, Animation,
/// Audio, RHI, RenderGraph, PBR/PostFX/Meshlet/RT-GI/Particles, and the 9-tool MCP registry.
/// Low: no volumetric fog, bloom, AO, contact shadows or screen-space sky occlusion, 1/4 shadow map
/// texels. Medium: no contact shadows, 1/4 shadow map texels, half the probe rays. Ultra: 4096 shadows.
/// Phase G4-c: Low renders at 0.67 of the output size per axis (0.5-0.77 with dynamic resolution) and
/// turns --rt-gi into probe GI; Medium at 0.85 (0.67-1) with half-resolution RT.
enum class QualityPreset : u8 { Low, Medium, High, Ultra };

[[nodiscard]] std::string_view to_string(QualityPreset preset) noexcept;

/// Phase G4-c (EngineRuntime::graphics_status).
struct GraphicsStatus {
    QualityPreset quality = QualityPreset::High;
    QualityPreset recommended = QualityPreset::High; ///< from the adapter's tier
    std::string adapter;                             ///< name, memory, ray tracing support
    bool hardware_rt = false;
    std::string gi = "ibl"; ///< last frame: ibl | probe_software | probe_rt | rt_half | rt
    u32 render_width = 0;   ///< internal size of the last frame
    u32 render_height = 0;
    bool dynamic_resolution = false;
    u32 resolution_changes = 0; ///< since dynamic resolution started
};

enum class DebugView : u32 { Off = 0, Clay, Wireframe };

class EngineRuntime {
public:
    EngineRuntime();
    ~EngineRuntime();

    EngineRuntime(const EngineRuntime&) = delete;
    EngineRuntime& operator=(const EngineRuntime&) = delete;
    EngineRuntime(EngineRuntime&&) noexcept;
    EngineRuntime& operator=(EngineRuntime&&) noexcept;

    [[nodiscard]] Result<void> initialize(const RuntimeConfig& config = {});
    void shutdown();

    [[nodiscard]] bool is_initialized() const noexcept;
    [[nodiscard]] const RuntimeConfig& config() const noexcept;

    /// Loads a `.yun.scene.json` file, resets deterministic subsystems, and attaches entity scripts.
    [[nodiscard]] Result<ecs::SceneDocument> load_scene_file(
        const std::filesystem::path& scene_path);

    /// Applies an RFC 6902 JSON Patch atomically to the active live ECS world.
    [[nodiscard]] Result<std::string> patch_scene_atomic(std::string_view patch_json);

    /// Reloads TypeScript modules ("all" or specific path) into QuickJS-NG.
    [[nodiscard]] Result<ScriptReloadSummary> reload_scripts(std::string_view module_path = "all");

    /// Polls watched scene and script files for live hot-reload updates.
    [[nodiscard]] Result<void> poll_hot_reload();

    /// The asset hot reloader (RuntimeConfig::asset_hot_reload_debounce_ms), pumped by render_frame();
    /// nullptr when off. Hosts register their own groups and remove them before their objects die.
    [[nodiscard]] hot_reload::HotReloader* hot_reloader() noexcept;

    /// Deterministically advances scripts, Jolt physics, ozz-animation, miniaudio, and ECS.
    [[nodiscard]] Result<SimStepResult> step_simulation(u32 steps = 1,
                                                        f32 fixed_dt = 1.0f / 60.0f,
                                                        u64 seed = 42);

    /// Script-controlled time scale (ctx.setTimeScale; 1 without scripts). Hosts advance their
    /// fixed-step accumulator by frame_dt * time_scale() and call step_paused() while it is 0.
    [[nodiscard]] f32 time_scale() const noexcept;

    /// One paused frame (time scale 0): onUpdate(ctx, dt = 0) with ctx.unscaledDt = unscaled_dt,
    /// input consumption and script queues only. Physics, animation, onFixedUpdate, ECS systems,
    /// particles and sim time stay frozen; eye adaptation keeps using unscaled_dt.
    [[nodiscard]] Result<void> step_paused(f32 unscaled_dt);

    /// Item 194 (Phase C1): input of the next `steps` fixed steps (one rendered frame).
    void set_interaction_input(const InteractionInput& input, u32 steps);
    /// Cheap per-frame query: a door / drawer / valve is dragged (the host keeps the camera still).
    [[nodiscard]] bool interaction_captures_mouse() const noexcept;
    /// `take_events` empties the event list after copying it.
    [[nodiscard]] InteractionInfo interaction_info(bool take_events = false);
    // ---- Item 239 (Phase G2-c): cutscene sequences (MCP sequence.* / trigger.*). ----
    [[nodiscard]] SequenceView sequence_view(std::string_view locale = "en") const;
    [[nodiscard]] bool sequence_blocks_input() const noexcept;
    /// Runs the mandatory events that are left and ends the cutscene; false when nothing was skipped.
    bool skip_sequence();
    /// Call once per frame: pushes the "sequence" context (priority kCutscene, blocks every layer below:
    /// movement and camera look) while a cutscene blocks input, and pops it afterwards.
    void sync_sequence_input(platform::InputActionSystem& input) const;
    /// Render interpolation (default off: frames render the last fixed step bit-identically).
    /// On: dynamic bodies and characters render at mix(previous step, last step, alpha).
    void set_render_interpolation(bool enabled) noexcept;
    /// Accumulator fraction of the next frame (FixedStepClock::alpha), clamped to [0, 1].
    void set_render_alpha(f32 alpha) noexcept;

    /// Draws UI into the captured `final_ldr` (RGBA8) before readback; arguments are the target
    /// and the capture size.
    using CaptureOverlayFn =
        std::function<Result<void>(rhi::IRhiDevice&, rhi::TextureHandle target, u32 width, u32 height)>;

    /// Renders the current (frozen) frame at width x height (16..8192), warms TAA/streaming up
    /// for a few frames and writes the tonemapped image as PNG to `png_path`. The live size is
    /// restored afterwards. `overlay` (may be empty) composites UI before readback.
    [[nodiscard]] Result<void> capture_screenshot(u32 width,
                                                  u32 height,
                                                  const std::filesystem::path& png_path,
                                                  const CaptureOverlayFn& overlay = {});

    /// Starts loading every visible MeshRenderer model of the active scene that is not cached
    /// yet: file parsing and texture decoding run on worker threads (two models in flight).
    /// Windowed hosts call it after load_scene_file and show progress; headless/MCP runs keep the
    /// synchronous load inside render_frame (deterministic). Restarts a running preload.
    void begin_preload();
    /// Uploads at most one prepared model per call (render thread) and reports progress. A model
    /// that fails to load still counts (it renders as the UV sphere fallback).
    [[nodiscard]] PreloadProgress poll_preload();
    /// Phase B2 stutter fix: finishes the model preload (begin_preload / poll_preload, blocking),
    /// then renders `frames` off-screen frames (history reset afterwards) so the scene's lazy GPU
    /// builds (terrain, foliage scatter, impostors) and every pipeline it uses are created now,
    /// behind a loading screen, instead of in the first visible frame. Saves the pipeline cache.
    /// Returns the pipelines created. Never changes what later frames show.
    [[nodiscard]] Result<u32> prewarm_frames(u32 frames = 2);

    // ---- Item 236 (Phase G1-c): scene transitions. Nothing exists before the first call. ----
    /// Starts replacing the active scene while it keeps running. The host goes on calling
    /// step_simulation / render_frame (each render_frame advances the transition once), draws
    /// TransitionStatus::cover over the frame and may show TransitionStatus::progress. Fails while
    /// another transition runs. A failed transition leaves the old scene active.
    [[nodiscard]] Result<u64> begin_scene_transition(const world_stream::TransitionDesc& desc);
    /// Only before the swap; false when it is too late or nothing runs.
    bool cancel_scene_transition();
    [[nodiscard]] world_stream::TransitionStatus scene_transition() const;
    /// Events with sequence > `after_sequence` (the last 64 are kept). Reading does not consume.
    [[nodiscard]] std::vector<world_stream::TransitionEvent> scene_transition_events(u64 after_sequence = 0) const;
    /// Data that outlives levels: progress, inventory, mixer, settings, GUID references.
    [[nodiscard]] world_stream::PersistentWorld& persistent_world();
    /// "<scene folder>/<scene name>" of a scene file: the level half of an EntityGuid.
    [[nodiscard]] static std::string level_id_of(const std::filesystem::path& scene_path);
    /// Live entity of a GUID; nullopt while its level is not loaded or the entity was destroyed.
    [[nodiscard]] std::optional<u64> resolve_persistent_entity(const world_stream::EntityGuid& guid);
    [[nodiscard]] WorldStreamStats world_stream_stats() const;

    /// ECR-G09 World Partition streaming state (zeroed without a WorldPartition entity).
    [[nodiscard]] StreamingStats streaming_stats() const;

    /// false forces motion blur off whatever the scene's PostProcessVolume says
    /// (accessibility.motion_blur). Default true.
    void set_motion_blur_allowed(bool allowed) noexcept;

    /// Phase K: time the next render_frame() covers, scaled by time_scale (0 = paused) and unscaled. A
    /// windowed host calls this before every frame: camera transitions, shake and smoothing then run at
    /// the same speed at any refresh rate. Never called (MCP, headless): the simulated time is used.
    void set_camera_frame_time(f32 game_dt, f32 real_dt) noexcept;
    /// Trauma and directional kick on the live camera's picture (hits, recoil, explosions, landings).
    void add_camera_impulse(const camera::Impulse& impulse);
    /// The player's motion comfort settings. The defaults change nothing.
    void set_camera_comfort(const camera::Comfort& comfort) noexcept;
    [[nodiscard]] camera::Comfort camera_comfort() const noexcept;

    /// Player graphics preset, applied on top of the scene's authored values from the next frame
    /// (nothing is rebuilt). High (default) = as authored.
    void set_quality_preset(QualityPreset preset) noexcept;
    [[nodiscard]] QualityPreset quality_preset() const noexcept;

    /// Phase G4-c: adapter tier, recommended preset and what the last frame rendered with.
    [[nodiscard]] GraphicsStatus graphics_status() const;
    /// false renders at the output size whatever the preset says (a host drawing depth-tested
    /// overlays over the frame needs matching sizes). Default true.
    void set_render_scaling_allowed(bool allowed) noexcept;

    /// Resizes offscreen rendering targets.
    [[nodiscard]] Result<void> resize(u32 width, u32 height);

    /// Renders a single frame through RDG + PBR + PostFX (+ optional Meshlet/RT-GI/Particles).
    [[nodiscard]] Result<RuntimeFrameStats> render_frame();

    /// Camera of the last render_frame() / capture frame (CameraView::valid = false before).
    [[nodiscard]] CameraView camera_view() const noexcept;
    /// Phase H-b camera.splash: throws "water" or "dust" of `intensity` 0-1 at the lens around `uv`
    /// (0,0 = top left). Nothing shows while PostProcessVolume.lens_droplets_enabled is false.
    [[nodiscard]] Result<void> splash_camera(std::string_view kind, f32 intensity,
                                             std::array<f32, 2> uv = {0.5f, 0.75f});

    /// Phase I-4: input action ScreenFx.transition.hold_action while the transition look is enabled ("" =
    /// none). The host feeds InputActionSystem::hold_progress of it to set_fx_hold every frame.
    [[nodiscard]] std::string fx_hold_action() const;
    /// Charge 0-1 of a held action: the image is drawn in, a shockwave fires at 1, 0 releases.
    void set_fx_hold(f32 progress);
    /// True when ScreenFx acts on the UI layer (reveal.layer = ui, distortion.layer = all): the UI must
    /// then be drawn through draw_ui_layer into a target that can be copied (not the swapchain image).
    [[nodiscard]] bool ui_fx_active() const noexcept;
    /// Runs `draw_ui` (its own command lists) over `target` with the UI-layer effects around it; just
    /// draw_ui() while none is active. has_ui = false: no UI is drawn, only the refraction applies.
    [[nodiscard]] Result<void> draw_ui_layer(rhi::TextureHandle target, bool has_ui, const std::function<Result<void>()>& draw_ui);

    /// Returns the final tonemapped LDR texture produced by the last render_frame() call.
    [[nodiscard]] rhi::TextureHandle last_lit_texture() const noexcept;

    /// Renders a geometry view beside the final image from the next frame on (editor split view):
    /// aov_texture("clay") / aov_texture("wireframe"). The final image never changes; Off adds no pass.
    void set_debug_view(DebugView view) noexcept;
    [[nodiscard]] DebugView debug_view() const noexcept;

    /// Returns the GPU texture handle for a named RDG resource/AOV from the last frame.
    [[nodiscard]] rhi::TextureHandle aov_texture(std::string_view aov_name) const noexcept;

    /// Captures requested AOV layers to PNG files on disk.
    [[nodiscard]] Result<std::vector<std::string>> capture_aov(
        const ai_bridge::AovCaptureRequest& request);

    /// Profiles `frames` rendered frames and returns a Glaze-serializable FrameReport.
    /// frames > 1 also samples that many consecutive pipelined frames (p50/p95/max/hitch_count).
    /// camera_entity (scene id or name) measures from that camera without touching the live view.
    [[nodiscard]] Result<ai_bridge::FrameReport> profile_frame(u32 frames = 1,
                                                               std::string_view camera_entity = {});
    /// Phase B2: warmup_frames, per-frame samples (heap allocations, pipeline creations) and a
    /// Chrome trace of the sampled frames (see ai_bridge::ProfileFrameRequest).
    [[nodiscard]] Result<ai_bridge::FrameReport> profile_frame(const ai_bridge::ProfileFrameRequest& request);

    [[nodiscard]] const RuntimeFrameStats& last_frame_stats() const noexcept;
    /// Per-pass GPU timings of the frame reported by the last render_frame() (all of its graphs:
    /// main, meshlet, particles). Lags one frame unless the frame was profiled/captured.
    [[nodiscard]] const std::vector<ai_bridge::PassTimingReport>& last_pass_reports() const noexcept;

    [[nodiscard]] ecs::World& world() noexcept;
    [[nodiscard]] const ecs::World& world() const noexcept;
    [[nodiscard]] scene::SceneManager& scene_manager() noexcept;
    [[nodiscard]] rhi::IRhiDevice* rhi_device() noexcept;
    [[nodiscard]] const rhi::IRhiDevice* rhi_device() const noexcept;
    [[nodiscard]] physics::PhysicsWorld* physics_world() noexcept;
    [[nodiscard]] const nav::NavMesh* navmesh() const noexcept;
    [[nodiscard]] inspector::SubsystemInspector* ensure_subsystem_inspector();
    [[nodiscard]] prefab::PrefabRegistry& prefab_registry();
    [[nodiscard]] prefab::CommandStack& edit_commands();
    [[nodiscard]] animation::AnimationSystem* animation_system() noexcept;
    [[nodiscard]] audio::AudioEngine* audio_engine() noexcept;
    [[nodiscard]] script::IScriptEngine* script_engine() noexcept;
    [[nodiscard]] ai_bridge::IMcpToolRegistry& mcp_registry() noexcept;
    [[nodiscard]] const ai_bridge::IMcpToolRegistry& mcp_registry() const noexcept;

    // ---- Phase G4-a: optional signed .pak VFS mounts (off by default: zero effect when unused). ----
    [[nodiscard]] Result<void> mount_pak(const std::filesystem::path& pak_path,
                                         vfs::MountLayer layer,
                                         const vfs::PublicKey& trusted_public_key,
                                         u32 sub_priority = 0);
    bool unmount_pak(std::string_view pack_name);
    [[nodiscard]] vfs::PakVfs& pak_vfs() noexcept;
    [[nodiscard]] const vfs::PakVfs& pak_vfs() const noexcept;
    /// Loads a scene from mounted .pak archives (verifies signature + hashes; extracts to a staging
    /// directory using Zstd CPU + optional GPU GDeflate batch decompression for large GPU assets).
    [[nodiscard]] Result<ecs::SceneDocument> load_scene_from_pak(
        std::string_view virtual_scene_path,
        vfs::GpuDecompressBackend gpu_backend = vfs::GpuDecompressBackend::Auto);

    void set_live_sync_callback(LiveSyncCallback callback);
    [[nodiscard]] const std::filesystem::path& active_scene_path() const noexcept;
    /// Settings block of the active scene (render_graph, gravity, fixed_dt, ...), kept so saves
    /// round-trip it.
    [[nodiscard]] const ecs::SceneSettings& active_scene_settings() const noexcept;

    /// One placement of a model mesh (glTF node world transform, column-major 4x4).
    struct SceneModelInstance {
        u32 mesh_index = 0;
        std::array<f32, 16> world{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    };
    /// CPU-side model for a MeshRenderer key: its meshes and every instance of them.
    struct SceneModel {
        std::vector<asset::MeshAsset> meshes;
        std::vector<SceneModelInstance> instances;
    };
    /// Resolves a MeshRenderer key (procedural or scene-relative glTF) like the runtime renderer
    /// does. Falls back to a UV sphere when loading fails.
    [[nodiscard]] SceneModel load_scene_model(const std::string& mesh_key) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::runtime
