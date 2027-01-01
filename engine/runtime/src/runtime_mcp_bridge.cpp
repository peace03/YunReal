#include "runtime_internal.hpp"

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/playtest_runner.hpp"

#include <chrono>
#include <glaze/glaze.hpp>
#include <optional>
#include <unordered_map>
#include <string>
#include <string_view>

namespace yr::runtime {

namespace mcp_bridge_detail {

struct SceneLoadResponse {
    bool ok = true;
    std::string scene_path;
    u64 entity_count = 0;
    f64 load_ms = 0.0;
    std::vector<ai_bridge::AssetWarning> warnings;
};

struct ShaderRecompileResponse {
    bool ok = true;
    std::string shader_path;
    u64 bindings = 0;
    std::string diagnostics;
};

struct PlaytestFileParams {
    std::string replay_path;
};

struct LabelParams {
    std::string label;
};

struct IdParams {
    std::string id;
};

struct ScatterResponse {
    bool ok = true;
    std::vector<std::string> ids;
};

struct CheckpointResponse {
    bool ok = true;
    std::string id;
    std::vector<scene::CheckpointInfo> checkpoints;
};

struct RollbackResponse {
    bool ok = true;
    std::string id;
};

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

template <class T>
[[nodiscard]] Result<T> parse_params(std::string_view json, std::string_view tool) {
    T value{};
    if (!json.empty()) {
        if (glz::read<kLenient>(value, json)) {
            return make_error(ErrorCode::ParseError,
                              "Failed to parse " + std::string(tool) + " parameters.");
        }
    }
    return value;
}

template <class T>
[[nodiscard]] Result<std::string> to_json(const T& value, std::string_view tool) {
    std::string out;
    if (glz::write_json(value, out)) {
        return make_error(ErrorCode::ParseError,
                          "Failed to serialize " + std::string(tool) + " response.");
    }
    return out;
}

} // namespace mcp_bridge_detail

void EngineRuntime::Impl::bind_mcp_tools(EngineRuntime& runtime) {
    ai_bridge::McpEngineHooks hooks{};

    // 1. scene.load
    hooks.load_scene = [this, &runtime](std::string_view scene_path) -> Result<std::string> {
        const auto t0 = std::chrono::steady_clock::now();
        auto doc = runtime.load_scene_file(detail::path_from_utf8(scene_path));
        if (!doc) {
            return std::unexpected(doc.error());
        }
        const auto t1 = std::chrono::steady_clock::now();
        const mcp_bridge_detail::SceneLoadResponse resp{
            .ok = true,
            .scene_path = std::string(scene_path),
            .entity_count = static_cast<u64>(doc->entities.size()),
            .load_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count(),
            .warnings = collect_asset_warnings({}, {}),
        };
        std::string out;
        if (glz::write_json(resp, out)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize scene.load response.");
        }
        return out;
    };

    // scene.save (keeps the active scene settings)
    hooks.active_scene_dir = [this] { return active_scene_dir; };
    hooks.save_scene = [this](std::string_view scene_path) -> Result<void> {
        if (!initialized) {
            return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not initialized.");
        }
        const std::filesystem::path path = detail::path_from_utf8(scene_path);
        const SequencerSuspend suspend(*this); // item 239: a cutscene pose is never saved
        if (auto saved = ecs::save_scene_file(world, path, active_settings); !saved) {
            return saved;
        }
        std::error_code ec;
        if (!active_scene_path.empty() &&
            std::filesystem::equivalent(path, active_scene_path, ec) && !ec) {
            // Our own write must not hot-reload (and reset) the scene it came from.
            if (config.enable_hot_reload) {
                scene_mgr.unwatch_file(active_scene_path);
                scene_mgr.watch_file(active_scene_path);
            }
        } else if (!std::filesystem::equivalent(path.parent_path(), active_scene_dir, ec) || ec) {
            log_warn("scene.save: written outside the scene folder; scene-relative asset paths "
                     "resolve against the new location: " + std::string(scene_path));
        }
        return {};
    };

    // review pack: load a requested scene before its camera is looked up
    hooks.ensure_scene = [&runtime](std::string_view scene_path) -> Result<void> {
        const std::filesystem::path path = detail::path_from_utf8(scene_path);
        std::error_code ec;
        // Reloading the active scene would drop unsaved live edits.
        if (!std::filesystem::equivalent(path, runtime.active_scene_path(), ec) || ec) {
            if (auto doc = runtime.load_scene_file(path); !doc) {
                return std::unexpected(doc.error());
            }
        }
        return {};
    };

    // 3. scene.patch (live world atomic patch)
    hooks.patch_live_scene = [&runtime](std::string_view patch_json) -> Result<std::string> {
        return runtime.patch_scene_atomic(patch_json);
    };

    // 4. render.capture_aov
    hooks.capture_aov =
        [&runtime](const ai_bridge::AovCaptureRequest& req) -> Result<std::vector<std::string>> {
        return runtime.capture_aov(req);
    };

    // 5. render.profile_frame
    hooks.profile_frame = [&runtime](u32 frames, std::string_view camera_entity)
        -> Result<ai_bridge::FrameReport> {
        return runtime.profile_frame(frames, camera_entity);
    };
    hooks.prewarm_scene = [&runtime](u32 frames) -> Result<u32> { return runtime.prewarm_frames(frames); };
    hooks.profile_frame_ex = [&runtime](const ai_bridge::ProfileFrameRequest& request)
        -> Result<ai_bridge::FrameReport> {
        return runtime.profile_frame(request);
    };

    // asset.apply: component edit only, so scripts and physics keep their state.
    hooks.apply_asset = [this](std::string_view entity_id,
                               const std::optional<std::string>& mesh,
                               const std::optional<std::string>& material) -> Result<void> {
        if (!initialized) {
            return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not initialized.");
        }
        u64 id = detail::find_scene_entity<ecs::MeshRenderer>(world, entity_id);
        if (id == 0 && mesh) {
            id = detail::find_scene_entity<ecs::Transform>(world, entity_id);
        }
        if (id == 0) {
            return make_error(ErrorCode::NotFound,
                              "No entity with a MeshRenderer: " + std::string(entity_id));
        }
        flecs::entity entity(world.raw(), id);
        ecs::MeshRenderer renderer{};
        if (const ecs::MeshRenderer* current = entity.try_get<ecs::MeshRenderer>()) {
            renderer = *current;
        }
        if (mesh) {
            renderer.mesh = *mesh;
        }
        if (material) {
            renderer.material = *material;
        }
        entity.set<ecs::MeshRenderer>(renderer);
        detail::invalidate_material_cache();
        retry_failed_textures();
        return {};
    };

    // material.write: re-read now and report who renders with the file.
    hooks.asset_warnings = [this](std::string_view entity_id, const std::filesystem::path& material) {
        return collect_asset_warnings(entity_id, material);
    };

    hooks.on_material_written = [this](const std::filesystem::path& path) {
        detail::invalidate_material_cache();
        retry_failed_textures();
        std::vector<std::string> users;
        std::unordered_map<std::string, bool> same; // many entities share one material string
        world.raw().each([&](flecs::entity e, const ecs::MeshRenderer& mr) {
            if (mr.material.empty()) {
                return;
            }
            auto it = same.find(mr.material);
            if (it == same.end()) {
                std::error_code ec;
                const auto resolved =
                    detail::resolve_scene_asset_path(active_scene_dir, mr.material);
                const bool match = !resolved.empty() &&
                                   std::filesystem::equivalent(resolved, path, ec) && !ec;
                it = same.emplace(mr.material, match).first;
            }
            if (it->second) {
                users.emplace_back(e.name().c_str());
            }
        });
        return users;
    };

    // 6. render.compare_golden
    hooks.compare_golden = [](std::string_view candidate_path,
                              std::string_view golden_path,
                              f64 ssim_threshold,
                              std::optional<f64> flip_threshold)
        -> Result<ai_bridge::ImageDiffResult> {
        auto res = ai_bridge::compare_png_files(
            std::string(candidate_path), std::string(golden_path), ssim_threshold);
        if (!res) {
            return std::unexpected(res.error());
        }
        if (flip_threshold.has_value()) {
            res->passed = res->passed && (res->flip_mean <= *flip_threshold);
        }
        return res;
    };

    // 7. shader.recompile
    hooks.recompile_shader = [](std::string_view shader_path) -> Result<std::string> {
        auto compiler = asset::create_slang_compiler();
        if (!compiler) {
            return std::unexpected(compiler.error());
        }
        std::filesystem::path resolved = detail::path_from_utf8(shader_path);
        std::error_code ec;
        if (!std::filesystem::exists(resolved, ec) || ec) {
            auto found = detail::find_repo_file(resolved);
            if (!found.empty()) {
                resolved = std::move(found);
            }
        }
        const std::string resolved_utf8 = detail::path_to_utf8(resolved);
        const std::array<const char*, 4> entry_candidates = {"main", "cs_main", "vs_main",
                                                             "fs_main"};
        Result<asset::CompiledShader> comp = make_error(ErrorCode::CompilationError,
                                                        "No shader entry point compiled.");
        for (const char* entry : entry_candidates) {
            comp = (*compiler)->compile(asset::ShaderCompileDesc{
                .source_path = resolved_utf8,
                .entry_point = entry,
            });
            if (comp) {
                break;
            }
        }
        if (!comp) {
            return std::unexpected(comp.error());
        }
        const mcp_bridge_detail::ShaderRecompileResponse resp{
            .ok = true,
            .shader_path = std::string(shader_path),
            .bindings = static_cast<u64>(comp->bindings.size()),
            .diagnostics = comp->diagnostics,
        };
        std::string out;
        if (glz::write_json(resp, out)) {
            return make_error(ErrorCode::ParseError,
                              "Failed to serialize shader.recompile response.");
        }
        return out;
    };

    // 8. script.reload
    hooks.reload_script = [&runtime](std::string_view module_path) -> Result<std::string> {
        auto summary = runtime.reload_scripts(module_path);
        if (!summary) {
            return std::unexpected(summary.error());
        }
        std::string out;
        if (glz::write_json(*summary, out)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize script.reload response.");
        }
        return out;
    };

    // 9. sim.step
    hooks.step_simulation =
        [&runtime](u32 steps, f32 fixed_dt, u64 seed) -> Result<std::string> {
        auto res = runtime.step_simulation(steps, fixed_dt, seed);
        if (!res) {
            return std::unexpected(res.error());
        }
        std::string out;
        if (glz::write_json(*res, out)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize sim.step response.");
        }
        return out;
    };

    // Live scene <-> JSON helpers for the authoring workflow tools.
    const auto snapshot_scene = [this]() -> Result<std::string> {
        if (!initialized) {
            return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not initialized.");
        }
        const SequencerSuspend suspend(*this);
        return ecs::save_scene_json(world, active_settings);
    };
    // Re-activates the active scene from `json`; restores the previous state if that fails.
    const auto apply_scene = [this, snapshot_scene](const std::string& json) -> Result<void> {
        auto prev = snapshot_scene();
        if (!prev) {
            return std::unexpected(prev.error());
        }
        auto res = activate_scene(active_scene_path, [&](ecs::World& w) {
            return ecs::load_scene_json(w, json);
        });
        if (!res) {
            (void)activate_scene(active_scene_path, [&](ecs::World& w) {
                return ecs::load_scene_json(w, *prev);
            });
            return std::unexpected(res.error());
        }
        return {};
    };
    // Parses the live scene, lets `edit` mutate it, then applies the edited document.
    const auto edit_scene =
        [snapshot_scene, apply_scene](
            const std::function<Result<std::string>(ecs::SceneDocument&)>& edit)
        -> Result<std::string> {
        auto json = snapshot_scene();
        if (!json) {
            return std::unexpected(json.error());
        }
        ecs::SceneDocument doc{};
        if (glz::read<mcp_bridge_detail::kLenient>(doc, *json)) {
            return make_error(ErrorCode::ParseError, "Failed to parse live scene JSON.");
        }
        auto out = edit(doc);
        if (!out) {
            return out;
        }
        std::string edited;
        if (glz::write_json(doc, edited)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize edited scene.");
        }
        if (auto ok = apply_scene(edited); !ok) {
            return std::unexpected(ok.error());
        }
        return out;
    };

    // camera.frame_qa: terrain surface under the camera
    hooks.terrain_height_fn = [this]() -> Result<scene::TerrainHeightFn> {
        return detail::make_terrain_height_fn(world, active_scene_dir);
    };

    // 10. scene.place_grounded
    hooks.place_grounded = [this, edit_scene](std::string_view params) -> Result<std::string> {
        auto req = mcp_bridge_detail::parse_params<scene::GroundedPlaceRequest>(
            params, "scene.place_grounded");
        if (!req) {
            return std::unexpected(req.error());
        }
        auto terrain = detail::make_terrain_height_fn(world, active_scene_dir);
        if (!terrain) {
            return std::unexpected(terrain.error());
        }
        return edit_scene([&](ecs::SceneDocument& doc) -> Result<std::string> {
            auto placed = scene::place_grounded(doc, *req, *terrain);
            if (!placed) {
                return std::unexpected(placed.error());
            }
            return mcp_bridge_detail::to_json(*placed, "scene.place_grounded");
        });
    };

    // 11. scene.scatter_grounded
    hooks.scatter_grounded = [this, edit_scene](std::string_view params) -> Result<std::string> {
        auto req = mcp_bridge_detail::parse_params<scene::ScatterRequest>(
            params, "scene.scatter_grounded");
        if (!req) {
            return std::unexpected(req.error());
        }
        auto terrain = detail::make_terrain_height_fn(world, active_scene_dir);
        if (!terrain) {
            return std::unexpected(terrain.error());
        }
        return edit_scene([&](ecs::SceneDocument& doc) -> Result<std::string> {
            auto ids = scene::scatter_grounded(doc, *req, *terrain);
            if (!ids) {
                return std::unexpected(ids.error());
            }
            return mcp_bridge_detail::to_json(
                mcp_bridge_detail::ScatterResponse{.ok = true, .ids = std::move(*ids)},
                "scene.scatter_grounded");
        });
    };

    // 11b. scene.add_decals (item 176 procedural decals)
    hooks.add_decals = [this, edit_scene](std::string_view params) -> Result<std::string> {
        auto req = mcp_bridge_detail::parse_params<scene::DecalPlaceRequest>(params, "scene.add_decals");
        if (!req) {
            return std::unexpected(req.error());
        }
        auto terrain = detail::make_terrain_height_fn(world, active_scene_dir);
        if (!terrain) {
            return std::unexpected(terrain.error());
        }
        return edit_scene([&](ecs::SceneDocument& doc) -> Result<std::string> {
            auto ids = scene::add_decals(doc, *req, *terrain);
            if (!ids) {
                return std::unexpected(ids.error());
            }
            return mcp_bridge_detail::to_json(
                mcp_bridge_detail::ScatterResponse{.ok = true, .ids = std::move(*ids)}, "scene.add_decals");
        });
    };

    // 11c. weather.set / weather.get (item 181 dynamic weather, live world only)
    hooks.weather_set = [this](std::string_view params) -> Result<std::string> { return weather_set_json(params); };
    hooks.weather_get = [this](std::string_view) -> Result<std::string> { return weather_get_json(); };
    // 11c-1. Phase H-b: grass biome look, lens droplets
    hooks.grass_set = [this](std::string_view params) { return grass_set_json(params); };
    hooks.grass_get = [this](std::string_view) { return grass_get_json(); };
    hooks.camera_lens = [this](std::string_view params) { return camera_lens_json(params); };
    hooks.camera_splash = [this](std::string_view params) { return camera_splash_json(params); };
#ifdef YR_RUNTIME_HAS_PHASE3
    // 11c'. Item 214 (Phase E4): vfx.effekseer_status, material.graph_bake gpu.
    hooks.effekseer_status = [this](std::string_view params) { return effekseer_status_json(params); };
    hooks.material_bake_gpu = [this](std::string_view params) { return material_bake_gpu_json(params); };
#endif

    // 11d. Item 194: interact.input / interact.status / physics.stats / level.sightline
    hooks.interact_input = [this, &runtime](std::string_view params) -> Result<std::string> {
        return interact_input_json(runtime, params);
    };
    hooks.interact_status = [this, &runtime](std::string_view params) -> Result<std::string> {
        return interact_status_json(runtime, params);
    };
    hooks.physics_stats = [this](std::string_view) -> Result<std::string> { return physics_stats_json(); };
    hooks.level_sightline = [this](std::string_view params) -> Result<std::string> { return sightline_json(params); };

    // Item 195: ECS delta saves.
    hooks.scene_save_delta = [this](std::string_view params) { return scene_delta_json(params, true); };
    hooks.scene_load_delta = [this](std::string_view params) { return scene_delta_json(params, false); };

    bind_ai_hooks(hooks, runtime); // item 196 (runtime_ai.cpp; keeps this object file under the section limit)
    bind_character_hooks(hooks);   // item 202 (runtime_character.cpp)
    bind_forensics_hooks(hooks);   // item 205 (runtime_forensics_mcp.cpp)
    bind_voxel_hooks(hooks);       // item 213 (runtime_voxel_mcp.cpp)
    bind_narrative_hooks(hooks);   // item 208 (runtime_narrative_mcp.cpp)

    // 12. scene.checkpoint
    hooks.checkpoint_scene = [this, snapshot_scene](std::string_view params) -> Result<std::string> {
        auto p = mcp_bridge_detail::parse_params<mcp_bridge_detail::LabelParams>(
            params, "scene.checkpoint");
        if (!p) {
            return std::unexpected(p.error());
        }
        auto json = snapshot_scene();
        if (!json) {
            return std::unexpected(json.error());
        }
        std::string id = checkpoints.push(std::move(p->label), std::move(*json));
        return mcp_bridge_detail::to_json(
            mcp_bridge_detail::CheckpointResponse{
                .ok = true, .id = std::move(id), .checkpoints = checkpoints.list()},
            "scene.checkpoint");
    };

    // 13. scene.rollback
    hooks.rollback_scene = [this, apply_scene](std::string_view params) -> Result<std::string> {
        auto p =
            mcp_bridge_detail::parse_params<mcp_bridge_detail::IdParams>(params, "scene.rollback");
        if (!p) {
            return std::unexpected(p.error());
        }
        // rollback() truncates the stack, so keep a copy to restore if the scene cannot be applied.
        auto backup = checkpoints;
        auto json = checkpoints.rollback(p->id);
        if (!json) {
            return std::unexpected(json.error());
        }
        if (auto ok = apply_scene(*json); !ok) {
            checkpoints = std::move(backup);
            return std::unexpected(ok.error());
        }
        const auto list = checkpoints.list();
        return mcp_bridge_detail::to_json(
            mcp_bridge_detail::RollbackResponse{.ok = true,
                                                .id = list.empty() ? std::string{} : list.back().id},
            "scene.rollback");
    };

    // 14. sim.playtest
    hooks.run_playtest = [&runtime](std::string_view params) -> Result<std::string> {
        auto cfg = mcp_bridge_detail::parse_params<PlaytestConfig>(params, "sim.playtest");
        if (!cfg) {
            return std::unexpected(cfg.error());
        }
        auto file = mcp_bridge_detail::parse_params<mcp_bridge_detail::PlaytestFileParams>(
            params, "sim.playtest");
        if (!file) {
            return std::unexpected(file.error());
        }
        if (!file->replay_path.empty()) {
            auto replay = load_replay_file(detail::path_from_utf8(file->replay_path));
            if (!replay) {
                return std::unexpected(replay.error());
            }
            cfg->replay = std::move(*replay);
        }
        auto report = run_headless_playtest(runtime, *cfg);
        if (!report) {
            return std::unexpected(report.error());
        }
        return mcp_bridge_detail::to_json(*report, "sim.playtest");
    };

    // Live-editor synchronization notification hook
    hooks.on_live_sync = [this](std::string_view event_name, std::string_view payload_json) {
        if (live_sync_cb) {
            live_sync_cb(event_name, payload_json);
        }
    };

    hooks.allowed_path_roots = config.allowed_path_roots;
    hooks.writable_roots = config.writable_roots;

    ai_bridge::register_default_tools(*mcp_registry, world, std::move(hooks));
    // Item 221 (Phase F2-a): facial.* and coro.* (state created by the first call only).
    register_facial_tools(*mcp_registry);
    register_audio_tools(*mcp_registry);
    register_coro_tools(*mcp_registry);
    register_sequencer_tools(*mcp_registry); // item 239
    // Item 229 (Phase F3-A): level.generate_modular and inspector.* (zero-cost when unused).
    register_level_gen_tools(*mcp_registry, runtime);
    register_world_stream_tools(*mcp_registry, runtime); // item 236
    register_inspector_tools(*mcp_registry, runtime);
    register_prefab_edit_tools(*mcp_registry, runtime); // Phase G2-a
    register_anim_graph_tools(*mcp_registry);           // Phase G3-a
    register_flow_ui_tools(*mcp_registry, runtime);
    register_fx_tools(*mcp_registry, runtime); // Phase I-4
    register_style_tools(*mcp_registry);
    register_camera_rig_tools(*mcp_registry); // Phase K
    register_spatial_query_tools(*mcp_registry);
}

} // namespace yr::runtime
