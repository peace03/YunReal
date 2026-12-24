#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ai_bridge {

struct McpToolInfo {
    std::string name;
    std::string description;
    std::string input_schema_json;
};

using McpToolHandler = std::function<Result<std::string>(std::string_view params_json)>;

/// A material / texture / mesh problem that makes the render fall back (MCP "warnings" field).
struct AssetWarning {
    std::string code;     ///< material_not_found | material_parse_error | unknown_texture_slot |
                          ///< invalid_texture_ref | texture_not_found | texture_invalid |
                          ///< texture_format_mismatch | texture_load_failed | mesh_load_failed
    std::string message;
    std::string material; ///< MeshRenderer.material as authored (empty when not tied to one)
    std::string slot;     ///< texture slot
    std::string path;     ///< texture / mesh path as authored
    std::vector<std::string> entities; ///< entities rendering with the fallback (first 16)
};

/// Optional engine runtime callbacks hooked into MCP default tools.
struct McpEngineHooks {
    std::function<Result<std::vector<std::string>>(const AovCaptureRequest&)> capture_aov;
    /// camera_entity empty = the live primary camera.
    std::function<Result<FrameReport>(u32 frames, std::string_view camera_entity)> profile_frame;
    /// Phase B2: full render.profile_frame request (warmup, samples, trace). Preferred over
    /// profile_frame when set.
    std::function<Result<FrameReport>(const ProfileFrameRequest& request)> profile_frame_ex;
    /// Phase B2 scene.prewarm: off-screen frames that run the scene's lazy builds and pipeline
    /// creation now; returns the pipelines created.
    std::function<Result<u32>(u32 frames)> prewarm_scene;
    std::function<Result<std::string>(std::string_view shader_path)> recompile_shader;

    // Phase 4 runtime & live-editor synchronization hooks.
    std::function<Result<std::string>(std::string_view scene_path)> load_scene;
    std::function<Result<std::string>(std::string_view patch_json)> patch_live_scene;
    std::function<Result<ImageDiffResult>(std::string_view candidate_path,
                                          std::string_view golden_path,
                                          f64 ssim_threshold,
                                          std::optional<f64> flip_threshold)>
        compare_golden;
    std::function<Result<std::string>(std::string_view module_path)> reload_script;
    std::function<Result<std::string>(u32 steps, f32 fixed_dt, u64 seed)> step_simulation;
    // Optional workflow hooks (params JSON in, result JSON out); tools return UnsupportedFeature when unbound.
    std::function<Result<std::string>(std::string_view params_json)> place_grounded;
    std::function<Result<std::string>(std::string_view params_json)> scatter_grounded;
    std::function<Result<std::string>(std::string_view params_json)> add_decals;
    /// Item 181 dynamic weather (weather.set / weather.get).
    std::function<Result<std::string>(std::string_view params_json)> weather_set;
    std::function<Result<std::string>(std::string_view params_json)> weather_get;
    /// Phase H-b: grass biome look (grass.set / grass.get), lens droplets (camera.lens / camera.splash).
    std::function<Result<std::string>(std::string_view params_json)> grass_set;
    std::function<Result<std::string>(std::string_view params_json)> grass_get;
    std::function<Result<std::string>(std::string_view params_json)> camera_lens;
    std::function<Result<std::string>(std::string_view params_json)> camera_splash;
    /// Item 214 (Phase E4): Effekseer runtime statistics (vfx.effekseer_status) and the GPU bake of
    /// a material graph compared with the CPU bake (material.graph_bake gpu = true).
    std::function<Result<std::string>(std::string_view params_json)> effekseer_status;
    std::function<Result<std::string>(std::string_view params_json)> material_bake_gpu;
    /// Item 194 (Phase C1): tactile interaction input / status, physics statistics and the
    /// headless level sightline check.
    std::function<Result<std::string>(std::string_view params_json)> interact_input;
    std::function<Result<std::string>(std::string_view params_json)> interact_status;
    std::function<Result<std::string>(std::string_view params_json)> physics_stats;
    std::function<Result<std::string>(std::string_view params_json)> level_sightline;
    std::function<Result<std::string>(std::string_view params_json)> checkpoint_scene;
    std::function<Result<std::string>(std::string_view params_json)> rollback_scene;
    /// Item 195 ECS delta saves ({"path"}).
    std::function<Result<std::string>(std::string_view params_json)> scene_save_delta;
    std::function<Result<std::string>(std::string_view params_json)> scene_load_delta;
    /// Item 196 AI layer: ai.status (director / stalkers / NavMesh / CPU cost), ai.noise (inject a
    /// gameplay noise, optionally step), nav.path (path query on the live NavMesh).
    std::function<Result<std::string>(std::string_view params_json)> ai_status;
    std::function<Result<std::string>(std::string_view params_json)> ai_noise;
    std::function<Result<std::string>(std::string_view params_json)> nav_path;
    /// Item 202 characters: character.status (per character state / URO / warping / IK, skinning
    /// and animation cost), character.drive (speed, path, LOD, IK solver, twist, RT mode).
    std::function<Result<std::string>(std::string_view params_json)> character_status;
    std::function<Result<std::string>(std::string_view params_json)> character_drive;
    /// Item 205 forensics: forensics.status (scan / hologram / overlay pass stats, pose cache timeline,
    /// destructibles), forensics.scan, forensics.timeline (record / scrub, pose hashes), forensics.break.
    std::function<Result<std::string>(std::string_view params_json)> forensics_status;
    std::function<Result<std::string>(std::string_view params_json)> forensics_scan;
    std::function<Result<std::string>(std::string_view params_json)> forensics_timeline;
    std::function<Result<std::string>(std::string_view params_json)> forensics_break;
    /// Item 213 voxels: voxel.status (chunks per LOD, triangles, worker / main-thread timings,
    /// colliders), voxel.edit (sphere add / remove, optionally waits for the commit).
    std::function<Result<std::string>(std::string_view params_json)> voxel_status;
    std::function<Result<std::string>(std::string_view params_json)> voxel_edit;
    /// Item 208 narrative / camera: narrative.status (graph state, enabled nodes, hint blackboard),
    /// narrative.act (fire a node / fail / idle scan), narrative.hint (advance hint time),
    /// narrative.export_ink, camera.status (director stack, pose, penetration / pop stats),
    /// camera.director (push / pop shots, mode), camera.telemetry (reset / dump heatmaps).
    std::function<Result<std::string>(std::string_view params_json)> narrative_status;
    std::function<Result<std::string>(std::string_view params_json)> narrative_act;
    std::function<Result<std::string>(std::string_view params_json)> narrative_hint;
    std::function<Result<std::string>(std::string_view params_json)> narrative_export_ink;
    std::function<Result<std::string>(std::string_view params_json)> camera_status;
    std::function<Result<std::string>(std::string_view params_json)> camera_director;
    std::function<Result<std::string>(std::string_view params_json)> camera_look; ///< player orbit input
    std::function<Result<std::string>(std::string_view params_json)> camera_telemetry;
    std::function<Result<std::string>(std::string_view params_json)> run_playtest;
    std::function<void(std::string_view event_name, std::string_view payload_json)> on_live_sync;
    /// Phase H-a asset.*_polyhaven: transport and cache folder overrides (empty = WinHTTP and
    /// yr::asset::polyhaven::default_cache_dir()).
    std::function<Result<std::string>(const std::string& url, u64 max_bytes)> polyhaven_http;
    std::filesystem::path polyhaven_cache_dir;
    /// scene.save writer (falls back to ecs::save_scene_file of the registry's world).
    std::function<Result<void>(std::string_view scene_path)> save_scene;
    /// Loads `scene_path` only when it is not already the active scene (render.capture_review_pack).
    std::function<Result<void>(std::string_view scene_path)> ensure_scene;
    /// Folder of the loaded scene: a scene.save base when no allowed_path_roots are set.
    std::function<std::filesystem::path()> active_scene_dir;
    /// Live entities as text, compared around a review pack (default: serialize the world).
    std::function<Result<std::string>()> snapshot_entities;
    /// World-space terrain height lookup of the live scene (camera.frame_qa); unbound = no terrain.
    /// Returns an empty function when the scene has no terrain.
    std::function<Result<std::function<std::optional<f32>(f32 x, f32 z)>>()> terrain_height_fn;

    /// asset.apply: sets MeshRenderer mesh / material of a live entity (nullopt = unchanged).
    std::function<Result<void>(std::string_view entity_id,
                               const std::optional<std::string>& mesh,
                               const std::optional<std::string>& material)>
        apply_asset;
    /// Current asset warnings: of one entity, of one material file, or (both empty) of the scene.
    /// Surfaced by scene.load / scene.inspect / scene.patch / asset.apply / material.write.
    std::function<std::vector<AssetWarning>(std::string_view entity_id,
                                            const std::filesystem::path& material)>
        asset_warnings;
    /// material.write wrote `path`: reloads it now; returns the entities that render with it.
    std::function<std::vector<std::string>(const std::filesystem::path& path)> on_material_written;

    /// Extra folders (e.g. the game project) the disk tools may use when allowed_path_roots is
    /// empty, besides the working directory and the loaded scene's folder.
    std::vector<std::filesystem::path> writable_roots{};
    /// When non-empty, path arguments of the default tools must stay inside one of these roots.
    std::vector<std::filesystem::path> allowed_path_roots{};
};

/// Registry for YunReal MCP / JSON-RPC 2.0 tools (CLI & live editor bridge).
class IMcpToolRegistry {
public:
    virtual ~IMcpToolRegistry() = default;

    virtual void register_tool(McpToolInfo info, McpToolHandler handler) = 0;
    [[nodiscard]] virtual std::vector<McpToolInfo> list_tools() const = 0;
    [[nodiscard]] virtual Result<std::string> invoke(std::string_view tool_name,
                                                     std::string_view params_json) = 0;
};

/// Creates a standard MCP tool registry instance.
[[nodiscard]] std::unique_ptr<IMcpToolRegistry> create_mcp_registry();

/// Registers YunReal's canonical MCP tools against a live ECS world + optional runtime hooks.
void register_default_tools(IMcpToolRegistry& registry,
                            ecs::World& world,
                            McpEngineHooks hooks = {});

/// Processes a single JSON-RPC 2.0 request line and returns serialized JSON-RPC 2.0 response.
[[nodiscard]] std::string handle_json_rpc_message(IMcpToolRegistry& registry,
                                                  std::string_view json_line);

/// Runs line-delimited JSON-RPC 2.0 MCP server loop until EOF.
void run_mcp_stdio_loop(IMcpToolRegistry& registry, std::istream& in, std::ostream& out);

/// Serializes any Glaze-reflectable AI Bridge report to JSON and JSON Schema.
[[nodiscard]] Result<std::string> frame_report_to_json(const FrameReport& report);
[[nodiscard]] Result<std::string> frame_report_schema_json();

} // namespace yr::ai_bridge
