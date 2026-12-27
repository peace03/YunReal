#include "yunreal/ai_bridge/mcp_server.hpp"
#include "mcp_tool_paths.hpp"
#include "look_live.hpp"
#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/vfs.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>
#include <memory>
#include <optional>
#include <format>
#include <chrono>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace yr::ai_bridge {

namespace mcp_tools_detail {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::string json_escape(std::string_view value) {
    std::string encoded;
    if (glz::write_json(value, encoded)) {
        return "\"\"";
    }
    return encoded;
}

// Rewrites `path` to the validated absolute path so the tool uses exactly what was checked.
// No-op when no roots are configured.
[[nodiscard]] Result<void> guard_path(const McpEngineHooks& hooks, std::string& path) {
    if (hooks.allowed_path_roots.empty()) {
        return {};
    }
    auto valid = validate_path_within_roots(path_from_utf8(path), hooks.allowed_path_roots);
    if (!valid) {
        return std::unexpected(valid.error());
    }
    const std::u8string u8 = valid->u8string();
    path.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
    return {};
}

void notify_live_sync(const McpEngineHooks& hooks,
                      std::string_view event_name,
                      std::string_view payload_json) {
    if (hooks.on_live_sync) {
        hooks.on_live_sync(event_name, payload_json);
    }
}

struct SceneLoadParams {
    std::string scene_path;
};

struct SceneSaveParams {
    std::string scene_path;
};

struct SceneSaveReport {
    bool ok = true;
    std::string scene_path;
    u64 entity_count = 0;
};

struct SceneInspectParams {
    std::string query;
};

struct ScenePatchParams {
    std::optional<std::string> scene_json;
    std::optional<std::string> scene_path;
    glz::raw_json patch;
    bool atomic = true;
};

struct ProfileFrameParams {
    u32 frames = 1;
    std::string camera_entity;
    std::optional<u32> warmup_frames;
    bool include_samples = false;
    std::string trace_path;
};

struct PrewarmParams {
    u32 frames = 2;
};

struct CompareGoldenParams {
    std::string candidate_path;
    std::string golden_path;
    f64 ssim_threshold = 0.99;
    std::optional<f64> flip_threshold;
};

struct ShaderRecompileParams {
    std::string shader_path;
};

struct ScriptReloadParams {
    std::string module_path = "all";
};

struct SimStepParams {
    u32 steps = 1;
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
};

struct SimStepFallbackReport {
    u32 steps = 0;
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    u64 physics_state_hash = 0;
    std::vector<std::string> diffs;
    std::vector<std::string> logs;
};

/// look_preset / look_overrides / look_pack_path of a capture request, split from the rest.
struct LookArgs {
    std::string preset;
    std::string overrides;
    std::string pack;
};

[[nodiscard]] Result<std::optional<LookArgs>> split_look_args(std::string_view params_json, std::string& rest) {
    rest.assign(params_json);
    if (params_json.find("\"look_") == std::string_view::npos) {
        return std::optional<LookArgs>{};
    }
    glz::generic doc{};
    if (glz::read_json(doc, params_json) || !doc.is_object()) {
        return make_error(ErrorCode::ParseError, "Failed to parse render.capture_aov parameters.");
    }
    auto& obj = doc.get_object();
    LookArgs look;
    const auto take_string = [&](const char* key, std::string& out) -> Result<void> {
        const auto it = obj.find(key);
        if (it == obj.end()) {
            return {};
        }
        if (!it->second.is_string()) {
            return make_error(ErrorCode::InvalidArgument, std::string(key) + " must be a string.");
        }
        out = it->second.get_string();
        obj.erase(it);
        return {};
    };
    if (auto r = take_string("look_preset", look.preset); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = take_string("look_pack_path", look.pack); !r) {
        return std::unexpected(r.error());
    }
    if (const auto it = obj.find("look_overrides"); it != obj.end()) {
        if (!it->second.is_object() || glz::write_json(it->second, look.overrides)) {
            return make_error(ErrorCode::InvalidArgument, "look_overrides must be an object.");
        }
        obj.erase(it);
    }
    if (look.preset.empty()) {
        return make_error(ErrorCode::InvalidArgument, "look_overrides / look_pack_path need a look_preset.");
    }
    rest.clear();
    if (glz::write_json(doc, rest)) {
        return make_error(ErrorCode::ParseError, "Failed to re-serialize render.capture_aov parameters.");
    }
    return std::optional<LookArgs>(std::move(look));
}

/// Adds the look_* properties to the generated capture_aov schema.
[[nodiscard]] std::string with_look_properties(const std::string& schema) {
    glz::generic doc{};
    if (glz::read_json(doc, schema) || !doc.is_object()) {
        return schema;
    }
    auto& obj = doc.get_object();
    auto props = obj.find("properties");
    if (props == obj.end() || !props->second.is_object()) {
        return schema;
    }
    glz::generic extra{};
    if (glz::read_json(extra, std::string_view(
            R"({"look_preset":{"type":"string","description":"Named look (look.list_presets); applied during the capture, the live scene is restored afterwards."},"look_overrides":{"type":"object","description":"Partial override of the preset."},"look_pack_path":{"type":"string"}})"))) {
        return schema;
    }
    for (auto& [key, value] : extra.get_object()) {
        props->second.get_object()[key] = value;
    }
    std::string out;
    return glz::write_json(doc, out) ? schema : out;
}

/// Appends "warnings" to a JSON object response; unchanged when there is nothing to report.
[[nodiscard]] std::string with_warnings(const McpEngineHooks& hooks, std::string json) {
    if (!hooks.asset_warnings) {
        return json;
    }
    const std::vector<AssetWarning> warnings = hooks.asset_warnings({}, {});
    std::string list;
    const usize close = json.rfind('}');
    if (warnings.empty() || close == std::string::npos || glz::write_json(warnings, list)) {
        return json;
    }
    const usize last = json.find_last_not_of(" \t\r\n", close - 1);
    const char* separator = last != std::string::npos && json[last] == '{' ? "" : ",";
    json.insert(close, separator + std::string("\"warnings\":") + list);
    return json;
}

} // namespace mcp_tools_detail

void register_default_tools(IMcpToolRegistry& registry,
                            ecs::World& world,
                            McpEngineHooks hooks) {
    using namespace mcp_tools_detail;
    // Folder of the last scene.load without a runtime hook (scene.save base).
    const auto loaded_dir = std::make_shared<std::filesystem::path>();
    const std::function<std::filesystem::path()> scene_dir_fn = [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    };
    // 1. scene.load
    registry.register_tool(
        McpToolInfo{
            .name = "scene.load",
            .description = "Loads a scene file into the active ECS world.",
            .input_schema_json = R"({"type":"object","properties":{"scene_path":{"type":"string"}},"required":["scene_path"]})",
        },
        [&world, hooks, loaded_dir](std::string_view params_json) -> Result<std::string> {
            SceneLoadParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.load parameters.");
            }
            if (p.scene_path.empty()) {
                return make_error(ErrorCode::InvalidArgument, "scene_path cannot be empty.");
            }
            if (auto ok = guard_path(hooks, p.scene_path); !ok) {
                return std::unexpected(ok.error());
            }
            if (hooks.load_scene) {
                auto res = hooks.load_scene(p.scene_path);
                if (!res) {
                    return std::unexpected(res.error());
                }
                notify_live_sync(hooks, "scene.load", *res);
                return res;
            }
            auto load_res = ecs::load_scene_file(world, path_from_utf8(p.scene_path));
            if (!load_res) {
                return std::unexpected(load_res.error());
            }
            *loaded_dir = path_from_utf8(p.scene_path).parent_path();
            const std::string payload = std::string(R"({"ok":true,"scene_path":)") +
                                        json_escape(p.scene_path) + "}";
            notify_live_sync(hooks, "scene.load", payload);
            return payload;
        });

    // scene.save: live world -> disk, then re-parsed to prove the file loads.
    registry.register_tool(
        McpToolInfo{
            .name = "scene.save",
            .description = "Saves the live scene to a .json file and verifies it parses back.",
            .input_schema_json = R"({"type":"object","properties":{"scene_path":{"type":"string"}},"required":["scene_path"]})",
        },
        [&world, hooks, loaded_dir](std::string_view params_json) -> Result<std::string> {
            SceneSaveParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.save parameters.");
            }
            // Only .json targets: the tool must not overwrite scripts, assets or binaries.
            if (p.scene_path.empty() || path_from_utf8(p.scene_path).extension() != ".json") {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene_path must name a .json scene file.");
            }
            // Writing is always confined (see tool_paths::confine). Relative paths resolve against
            // the host's project folder when it set one, else the working directory.
            auto resolved = tool_paths::confine(
                hooks, path_from_utf8(p.scene_path),
                hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir);
            if (!resolved) {
                return std::unexpected(resolved.error());
            }
            // A link named *.json must not lead the write to another kind of file.
            if (resolved->extension() != ".json") {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene_path resolves to a non-.json file.");
            }
            const std::u8string resolved_u8 = resolved->u8string();
            p.scene_path.assign(reinterpret_cast<const char*>(resolved_u8.data()), resolved_u8.size());
            const auto fs_path = path_from_utf8(p.scene_path);
            auto saved = hooks.save_scene ? hooks.save_scene(p.scene_path)
                                          : ecs::save_scene_file(world, fs_path);
            if (!saved) {
                return std::unexpected(saved.error());
            }
            std::ifstream file(fs_path, std::ios::in | std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
            auto doc = ecs::parse_scene_document(text);
            if (!doc) {
                return std::unexpected(doc.error());
            }
            std::string out;
            if (glz::write_json(SceneSaveReport{.ok = true,
                                                .scene_path = p.scene_path,
                                                .entity_count = doc->entities.size()},
                                out)) {
                return make_error(ErrorCode::ParseError, "Failed to serialize scene.save result.");
            }
            return out;
        });

    // 2. scene.inspect
    registry.register_tool(
        McpToolInfo{
            .name = "scene.inspect",
            .description = "Inspects active ECS world entities and components as JSON. "
                           "Broken materials / textures / meshes are listed in \"warnings\".",
            .input_schema_json = R"({"type":"object","properties":{"query":{"type":"string"}}})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            SceneInspectParams p{};
            if (!params_json.empty()) {
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse scene.inspect parameters.");
                }
            }
            auto inspect_res = ecs::inspect_world_json(world, p.query);
            if (!inspect_res && inspect_res.error().code == ErrorCode::NotImplemented) {
                return world.export_world_json();
            }
            if (!inspect_res) {
                return inspect_res;
            }
            return with_warnings(hooks, std::move(*inspect_res));
        });

    // 3. scene.patch
    registry.register_tool(
        McpToolInfo{
            .name = "scene.patch",
            .description = "Applies RFC 6902 JSON patch atomically to a scene document or live world.",
            .input_schema_json = R"({"type":"object","properties":{"scene_json":{"type":"string"},"scene_path":{"type":"string"},"patch":{"type":"array"},"atomic":{"type":"boolean","default":true}},"required":["patch"]})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            ScenePatchParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.patch parameters.");
            }
            if (p.patch.str.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene.patch requires a RFC 6902 'patch' array.");
            }
            if (p.scene_path.has_value()) {
                if (auto ok = guard_path(hooks, *p.scene_path); !ok) {
                    return std::unexpected(ok.error());
                }
            }

            if (!p.scene_json.has_value() && !p.scene_path.has_value()) {
                if (hooks.patch_live_scene) {
                    auto live_res = hooks.patch_live_scene(p.patch.str);
                    if (!live_res) {
                        return std::unexpected(live_res.error());
                    }
                    notify_live_sync(hooks, "scene.patch", *live_res);
                    return with_warnings(hooks, std::move(*live_res));
                }
                return make_error(ErrorCode::InvalidArgument,
                                  "scene.patch requires either scene_json, scene_path, or a live scene hook.");
            }

            std::string scene_text;
            if (p.scene_json.has_value()) {
                scene_text = *p.scene_json;
            } else {
                const auto fs_path = path_from_utf8(*p.scene_path);
                std::error_code fs_ec;
                if (!std::filesystem::is_regular_file(fs_path, fs_ec) || fs_ec) {
                    return make_error(ErrorCode::NotFound,
                                      "Scene file not found for patching: " + *p.scene_path);
                }
                std::ifstream file(fs_path, std::ios::in | std::ios::binary);
                if (!file.is_open()) {
                    return make_error(ErrorCode::IoError,
                                      "Failed to open scene file for patching: " + *p.scene_path);
                }
                scene_text.assign((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
                if (file.bad()) {
                    return make_error(ErrorCode::IoError,
                                      "Failed while reading scene file for patching: " +
                                          *p.scene_path);
                }
            }

            auto patched = ecs::apply_scene_patch_json(scene_text, p.patch.str);
            if (!patched) {
                return std::unexpected(patched.error());
            }
            notify_live_sync(hooks, "scene.patch", *patched);
            return patched;
        });

    // 4. render.capture_aov
    std::string aov_schema;
    if (glz::write_json_schema<AovCaptureRequest>(aov_schema)) {
        aov_schema = R"({"type":"object"})";
    }
    registry.register_tool(
        McpToolInfo{
            .name = "render.capture_aov",
            .description = "Captures rendered AOV layers to disk. look_preset (+ look_overrides) renders "
                           "with a named look and restores the live scene afterwards.",
            .input_schema_json = with_look_properties(aov_schema),
        },
        [&world, hooks, scene_dir_fn](std::string_view params_json) -> Result<std::string> {
            AovCaptureRequest req{};
            std::string capture_json;
            auto look = split_look_args(params_json, capture_json);
            if (!look) {
                return std::unexpected(look.error());
            }
            if (auto ec = glz::read_json(req, capture_json); ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse render.capture_aov parameters.");
            }
            if (!hooks.capture_aov) {
                return make_error(ErrorCode::NotImplemented,
                                  "render.capture_aov hook is not bound.");
            }
            // Empty values are left to the hook ("use active scene" / "output_dir required").
            for (std::string* path : {&req.scene_path, &req.output_dir}) {
                if (!path->empty()) {
                    if (auto ok = guard_path(hooks, *path); !ok) {
                        return std::unexpected(ok.error());
                    }
                }
            }
            std::unique_ptr<look_live::LookSession> session;
            if (*look) {
                if (!req.scene_path.empty() && hooks.ensure_scene) {
                    // Load first: a per-capture reload would discard the look.
                    if (auto ok = hooks.ensure_scene(req.scene_path); !ok) {
                        return std::unexpected(ok.error());
                    }
                    req.scene_path.clear();
                }
                auto begun = look_live::LookSession::begin(
                    world, hooks, scene_dir_fn(),
                    look_live::LookRequest{(*look)->preset, (*look)->overrides, (*look)->pack});
                if (!begun) {
                    return std::unexpected(begun.error());
                }
                session = std::move(*begun);
            }
            auto cap_res = hooks.capture_aov(req);
            if (session && !session->restore()) {
                return make_error(ErrorCode::Unknown,
                                  "The live scene could not be restored after the look capture.");
            }
            if (!cap_res) {
                return std::unexpected(cap_res.error());
            }
            std::string out;
            if (glz::write_json(*cap_res, out)) {
                return make_error(ErrorCode::ParseError, "Failed to serialize capture result.");
            }
            return out;
        });

    // 5. render.profile_frame
    registry.register_tool(
        McpToolInfo{
            .name = "render.profile_frame",
            .description = "Profiles GPU and CPU frame metrics. frames > 1 samples that many consecutive frames "
                           "(p50/p95/p99/max/hitch_count, heap allocations and pipeline creations per frame); "
                           "camera_entity measures from that camera. warmup_frames (default 24, 0 = measure the "
                           "very next frames, e.g. first-use stutter after scene.load), include_samples returns "
                           "per-frame arrays, trace_path writes a Chrome trace of the sampled frames.",
            .input_schema_json = R"({"type":"object","properties":{"frames":{"type":"integer","default":1,"minimum":0,"maximum":600},"camera_entity":{"type":"string"},"warmup_frames":{"type":"integer","default":24,"minimum":0,"maximum":600},"include_samples":{"type":"boolean","default":false},"trace_path":{"type":"string"}}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            ProfileFrameParams p{};
            if (!params_json.empty()) {
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse render.profile_frame parameters.");
                }
            }
            if (p.warmup_frames && *p.warmup_frames > 600) {
                return make_error(ErrorCode::InvalidArgument, "warmup_frames must be <= 600.");
            }
            if (!p.trace_path.empty()) {
                if (auto ok = guard_path(hooks, p.trace_path); !ok) {
                    return std::unexpected(ok.error());
                }
            }
            if (hooks.profile_frame_ex) {
                ProfileFrameRequest req{.frames = p.frames,
                                        .camera_entity = p.camera_entity,
                                        .include_samples = p.include_samples,
                                        .trace_path = p.trace_path};
                if (p.warmup_frames) {
                    req.warmup_frames = *p.warmup_frames;
                }
                auto rep_res = hooks.profile_frame_ex(req);
                if (!rep_res) {
                    return std::unexpected(rep_res.error());
                }
                return frame_report_to_json(*rep_res);
            }
            if (hooks.profile_frame) {
                auto rep_res = hooks.profile_frame(p.frames, p.camera_entity);
                if (!rep_res) {
                    return std::unexpected(rep_res.error());
                }
                return frame_report_to_json(*rep_res);
            }

            FrameReport baseline{
                .frame_index = 0,
                .width = 1280,
                .height = 720,
                .total_cpu_ms = 0.0,
                .total_gpu_ms = 0.0,
                .vram_used_mb = 0.0,
                .validation_errors = 0,
                .passes = {},
            };
            return frame_report_to_json(baseline);
        });

    // Phase B2: scene.prewarm (lazy builds + pipelines before the first measured / visible frame).
    registry.register_tool(
        McpToolInfo{
            .name = "scene.prewarm",
            .description = "Preloads the scene's models (as the player's loading screen does), then renders "
                           "off-screen frames (history reset afterwards) so the lazy GPU builds (terrain, foliage "
                           "scatter, impostors) and pipelines are created now instead of stalling the first visible "
                           "frame. frames 0 = preload only. Saves the pipeline cache. Returns pipelines_created.",
            .input_schema_json = R"({"type":"object","properties":{"frames":{"type":"integer","default":2,"minimum":0,"maximum":16}}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            PrewarmParams p{};
            if (!params_json.empty()) {
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError, "Failed to parse scene.prewarm parameters.");
                }
            }
            if (p.frames > 16) {
                return make_error(ErrorCode::InvalidArgument, "frames must be in [0, 16].");
            }
            if (!hooks.prewarm_scene) {
                return make_error(ErrorCode::NotImplemented, "scene.prewarm needs a live runtime.");
            }
            const auto t0 = std::chrono::steady_clock::now();
            auto created = hooks.prewarm_scene(p.frames);
            if (!created) {
                return std::unexpected(created.error());
            }
            const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
            return std::format(R"({{"ok":true,"frames":{},"pipelines_created":{},"elapsed_ms":{:.1f}}})", p.frames,
                               *created, ms);
        });

    // 6. render.compare_golden
    registry.register_tool(
        McpToolInfo{
            .name = "render.compare_golden",
            .description = "Compares candidate image against golden reference image using FLIP/SSIM/PSNR.",
            .input_schema_json = R"({"type":"object","properties":{"candidate_path":{"type":"string"},"golden_path":{"type":"string"},"ssim_threshold":{"type":"number","default":0.99},"flip_threshold":{"type":"number"}},"required":["candidate_path","golden_path"]})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            CompareGoldenParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse render.compare_golden parameters.");
            }
            if (p.flip_threshold.has_value() &&
                (!std::isfinite(*p.flip_threshold) || *p.flip_threshold < 0.0 ||
                 *p.flip_threshold > 1.0)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "flip_threshold must be a finite number in [0.0, 1.0].");
            }
            for (std::string* path : {&p.candidate_path, &p.golden_path}) {
                if (auto ok = guard_path(hooks, *path); !ok) {
                    return std::unexpected(ok.error());
                }
            }

            Result<ImageDiffResult> diff_res =
                hooks.compare_golden
                    ? hooks.compare_golden(
                          p.candidate_path, p.golden_path, p.ssim_threshold, p.flip_threshold)
                    : compare_png_files(p.candidate_path, p.golden_path, p.ssim_threshold);
            if (!diff_res) {
                return std::unexpected(diff_res.error());
            }
            if (!hooks.compare_golden && p.flip_threshold.has_value()) {
                diff_res->passed =
                    diff_res->passed && (diff_res->flip_mean <= *p.flip_threshold);
            }

            std::string out;
            if (glz::write_json(*diff_res, out)) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to serialize ImageDiffResult to JSON.");
            }
            return out;
        });

    // 7. shader.recompile
    registry.register_tool(
        McpToolInfo{
            .name = "shader.recompile",
            .description = "Recompiles a Slang shader and refreshes reflection bindings.",
            .input_schema_json = R"({"type":"object","properties":{"shader_path":{"type":"string"}},"required":["shader_path"]})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            ShaderRecompileParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse shader.recompile parameters.");
            }
            if (p.shader_path.empty()) {
                return make_error(ErrorCode::InvalidArgument, "shader_path cannot be empty.");
            }
            if (p.shader_path != "all") {
                if (auto ok = guard_path(hooks, p.shader_path); !ok) {
                    return std::unexpected(ok.error());
                }
            }
            if (hooks.recompile_shader) {
                auto res = hooks.recompile_shader(p.shader_path);
                if (!res) {
                    return std::unexpected(res.error());
                }
                notify_live_sync(hooks, "shader.recompile", *res);
                return res;
            }
            auto compiler_res = asset::create_slang_compiler();
            if (!compiler_res) {
                return std::unexpected(compiler_res.error());
            }
            auto comp_res = (*compiler_res)->compile(asset::ShaderCompileDesc{
                .source_path = p.shader_path,
            });
            if (!comp_res) {
                return std::unexpected(comp_res.error());
            }
            const std::string payload = std::string(R"({"ok":true,"bindings":)") +
                                        std::to_string(comp_res->bindings.size()) +
                                        R"(,"diagnostics":)" + json_escape(comp_res->diagnostics) +
                                        "}";
            notify_live_sync(hooks, "shader.recompile", payload);
            return payload;
        });

    // 8. script.reload
    registry.register_tool(
        McpToolInfo{
            .name = "script.reload",
            .description = "Reloads TypeScript modules into the QuickJS-NG scripting runtime.",
            .input_schema_json = R"({"type":"object","properties":{"module_path":{"type":"string","default":"all"}}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            ScriptReloadParams p{};
            if (!params_json.empty()) {
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse script.reload parameters.");
                }
            }
            if (p.module_path.empty()) {
                p.module_path = "all";
            }
            if (p.module_path != "all") {
                if (auto ok = guard_path(hooks, p.module_path); !ok) {
                    return std::unexpected(ok.error());
                }
            }
            if (!hooks.reload_script) {
                return make_error(ErrorCode::NotImplemented,
                                  "script.reload hook is not bound.");
            }
            auto res = hooks.reload_script(p.module_path);
            if (!res) {
                return std::unexpected(res.error());
            }
            notify_live_sync(hooks, "script.reload", *res);
            return res;
        });

    // 9. sim.step
    registry.register_tool(
        McpToolInfo{
            .name = "sim.step",
            .description = "Advances deterministic physics, script, animation, and audio simulation.",
            .input_schema_json = R"({"type":"object","properties":{"steps":{"type":"integer","default":1,"minimum":0},"fixed_dt":{"type":"number","default":0.016666667},"seed":{"type":"integer","default":42}}})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            SimStepParams p{};
            if (!params_json.empty()) {
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse sim.step parameters.");
                }
            }
            if (!std::isfinite(p.fixed_dt) || p.fixed_dt <= 0.0f) {
                return make_error(ErrorCode::InvalidArgument,
                                  "fixed_dt must be a finite positive number.");
            }
            if (hooks.step_simulation) {
                auto res = hooks.step_simulation(p.steps, p.fixed_dt, p.seed);
                if (!res) {
                    return std::unexpected(res.error());
                }
                notify_live_sync(hooks, "sim.step", *res);
                return res;
            }
            for (u32 i = 0; i < p.steps; ++i) {
                world.step(p.fixed_dt);
            }
            SimStepFallbackReport report{
                .steps = p.steps,
                .fixed_dt = p.fixed_dt,
                .seed = p.seed,
                .physics_state_hash = 0,
            };
            std::string out;
            if (glz::write_json(report, out)) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to serialize sim.step fallback result.");
            }
            notify_live_sync(hooks, "sim.step", out);
            return out;
        });

    // 11-15. Workflow tools: thin pass-through to optional runtime hooks.
    const auto register_hook_tool = [&registry, &hooks](
                                        std::string name,
                                        std::string description,
                                        std::string schema,
                                        std::function<Result<std::string>(std::string_view)> hook,
                                        bool sync_live,
                                        bool guard_replay_path) {
        registry.register_tool(
            McpToolInfo{.name = name,
                        .description = std::move(description),
                        .input_schema_json = std::move(schema)},
            [hooks, name, hook = std::move(hook), sync_live, guard_replay_path](
                std::string_view params_json) -> Result<std::string> {
                if (!hook) {
                    return make_error(ErrorCode::UnsupportedFeature, name + " hook is not bound.");
                }
                std::string params(params_json.empty() ? "{}" : std::string(params_json));
                if (guard_replay_path && !hooks.allowed_path_roots.empty()) {
                    glz::generic doc{};
                    if (glz::read_json(doc, params) || !doc.is_object()) {
                        return make_error(ErrorCode::ParseError,
                                          "Failed to parse " + name + " parameters.");
                    }
                    auto& obj = doc.get_object();
                    bool rewritten = false;
                    // Item 195: scene.save_delta / scene.load_delta guard "path" the same way.
                    for (const char* key : {"replay_path", "path"}) {
                        auto it = obj.find(key);
                        if (it == obj.end()) continue;
                        if (!it->second.is_string()) {
                            return make_error(ErrorCode::InvalidArgument,
                                              std::string(key) + " must be a string.");
                        }
                        std::string path = it->second.get_string();
                        if (auto ok = guard_path(hooks, path); !ok) {
                            return std::unexpected(ok.error());
                        }
                        it->second = path;
                        rewritten = true;
                    }
                    if (rewritten) {
                        params.clear();
                        if (glz::write_json(doc, params)) {
                            return make_error(ErrorCode::ParseError,
                                              "Failed to re-serialize " + name + " parameters.");
                        }
                    }
                }
                auto res = hook(params);
                if (res && sync_live) {
                    notify_live_sync(hooks, name, *res);
                }
                return res;
            });
    };
    register_hook_tool(
        "scene.place_grounded",
        "Moves (or creates) an entity so its bottom face rests on the highest support at (x, z): "
        "terrain surface or entity top. pivot \"base\" for meshes standing on y = 0; ground_radius_m and "
        "sink_m seat wide props on slopes.",
        R"({"type":"object","properties":{"entity_id":{"type":"string"},"x":{"type":"number"},"z":{"type":"number"},"create_if_missing":{"type":"boolean","default":false},"support_entity_id":{"type":"string"},"default_ground_y":{"type":"number","default":0},"avoid_overlap":{"type":"boolean","default":false},"overlap_search_step":{"type":"number","default":0.25},"pivot":{"type":"string","enum":["center","base"],"default":"center","description":"base: the mesh stands on y = 0 - scans, trees, props; the pivot goes onto the support"},"ground_radius_m":{"type":"number","default":0,"description":"slope footprint: lowest terrain of the centre and 8 points on this circle"},"sink_m":{"type":"number","default":0,"description":"bury below the support, m"}},"required":["entity_id","x","z"]})",
        hooks.place_grounded, true, false);
    register_hook_tool(
        "scene.scatter_grounded",
        "Deterministically scatters count grounded entities inside an XZ rectangle with minimum spacing.",
        R"({"type":"object","properties":{"id_prefix":{"type":"string","default":"scatter"},"count":{"type":"integer"},"min_x":{"type":"number"},"max_x":{"type":"number"},"min_z":{"type":"number"},"max_z":{"type":"number"},"min_spacing":{"type":"number"},"seed":{"type":"integer","default":42},"scale":{"type":"array","items":{"type":"number"}},"prefab":{"type":"string"},"default_ground_y":{"type":"number"},"max_attempts_per_entity":{"type":"integer","default":64}},"required":["count","min_x","max_x","min_z","max_z"]})",
        hooks.scatter_grounded, true, false);
    register_hook_tool(
        "scene.add_decals",
        "Adds procedural decals (no texture): crack, water_stain, moss or grime. Scatter on the terrain "
        "(count, radius_m, slope filter: cracks / stains on cliffs min_slope_deg 40, moss on gentle ground), "
        "one decal at center with a surface normal (walls), or wrap_half_extents around a rock / wall block "
        "(4 sides + top). Breaks the clean CG look of rock faces, walls and paths.",
        R"({"type":"object","properties":{"kind":{"type":"string","enum":["crack","water_stain","moss","grime"]},"id_prefix":{"type":"string"},"center":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"normal":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"surface normal; default terrain normal (scatter) or up"},"wrap_half_extents":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"wrap a mesh of these half extents around center: 4 sides + top"},"count":{"type":"integer","default":1,"maximum":512},"radius_m":{"type":"number","default":0},"size_m":{"type":"number","default":1.5},"depth_m":{"type":"number","default":1.0},"size_jitter":{"type":"number","default":0.3},"min_slope_deg":{"type":"number","default":0},"max_slope_deg":{"type":"number","default":90},"opacity":{"type":"number","default":1},"color":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"linear tint of the pattern"},"pattern_scale_m":{"type":"number","default":0,"description":"0 = per-kind default"},"fade_distance_m":{"type":"number","default":80},"seed":{"type":"integer","default":1}},"required":["kind","center"]})",
        hooks.add_decals, true, false);
    register_hook_tool(
        "weather.set",
        "Item 181 dynamic weather: sets the scene Weather (adds one on a 'Weather' entity when the scene has "
        "none) to state clear | fog | rain | wind | storm at intensity 0-1, blended over transition_s seconds "
        "of simulation (0 = now). Drives sky / sun, froxel fog, foliage wind, water waves, ground wetness, "
        "GPU rain / fog / leaf particles and the procedural rain / wind audio together; clear renders the "
        "scene as authored. audio_beds adds proc:rain / proc:wind AmbientLayer beds (parameters weather.rain "
        "/ weather.wind) when the scene has none. Returns weather.get; its derived values describe the last "
        "rendered frame (frame_pending = true until the next frame applies the new weather).",
        R"json({"type":"object","properties":{"state":{"type":"string","enum":["clear","fog","rain","wind","storm"]},"intensity":{"type":"number","minimum":0,"maximum":1,"default":1},"transition_s":{"type":"number","minimum":0,"description":"seconds of simulation for a full blend; 0 = jump now; default keeps the Weather's value (20)"},"particles":{"type":"boolean"},"particle_density":{"type":"number","minimum":0,"maximum":1},"audio_beds":{"type":"boolean","default":false},"enabled":{"type":"boolean"}},"required":["state"]})json",
        hooks.weather_set, true, false);
    register_hook_tool(
        "weather.get",
        "Item 181: the scene Weather (target state, intensity, transition) and its live blend weights (fog, "
        "rain, wind, ground wetness), the derived values of the last rendered frame (fog density, wind "
        "strength, sun scale, water wind), the weather particles drawn in it, and frame_pending = true when "
        "weather.set ran after that frame. exists = false without a Weather.",
        R"({"type":"object","properties":{}})",
        hooks.weather_get, false, false);
    register_hook_tool(
        "grass.set",
        "Phase H-b: biome look of the GPU grass on the live scene's terrain. preset overlays a shipped biome "
        "(meadow | autumn_gold | dry_steppe | swamp_reed; preset_path = your own .yun.grass.json), params then "
        "overlays single GrassField fields. Shape: width_m, min_height_m, max_height_m, tip_taper (small = blunt), "
        "bend, rest_lean, clump_tightness, clump_size_m, clump_strength. Colour: root_color, root_ground_inherit "
        "(1 = terrain albedo), base_color (middle), tip_color, macro_color / macro_strength / macro_scale_m "
        "(large patches), backlight / backlight_color (against the sun), translucency. reset starts from the "
        "defaults; a terrain without a GrassField gets one. Unknown keys and out-of-range values are errors. "
        "Live world only (scene.save keeps it). Returns grass.get.",
        R"json({"type":"object","properties":{"preset":{"type":"string"},"preset_path":{"type":"string","description":".yun.grass.json, relative to the scene"},"params":{"type":"object","description":"partial GrassField, e.g. {\"tip_color\":[0.6,0.4,0.1],\"width_m\":0.01}"},"visible":{"type":"boolean"},"reset":{"type":"boolean","default":false}}})json",
        hooks.grass_set, true, false);
    register_hook_tool(
        "grass.get",
        "Phase H-b: the live GrassField, the shipped biome presets and the blade counts of the last frame. "
        "exists = false without grass.",
        R"({"type":"object","properties":{}})",
        hooks.grass_get, false, false);
    register_hook_tool(
        "camera.lens",
        "Phase H-b lens droplets: switches rain drops, trickles, splashes and dust on the camera lens on or off "
        "(off by default) and sets their look; without parameters it only reports. While on, rain from weather.set "
        "wets the lens (more when the camera looks up, none under a roof) as the simulation steps; "
        "camera.splash adds water or dust. clear wipes the lens.",
        R"json({"type":"object","properties":{"enabled":{"type":"boolean"},"amount":{"type":"number","minimum":0,"maximum":2},"size":{"type":"number","minimum":0.25,"maximum":4},"refraction":{"type":"number","minimum":0,"maximum":3},"blur":{"type":"number","minimum":0,"maximum":4},"highlight":{"type":"number","minimum":0,"maximum":4},"trickle":{"type":"number","minimum":0,"maximum":4},"evaporation_s":{"type":"number","minimum":0.1,"maximum":600},"clear":{"type":"boolean","default":false}}})json",
        hooks.camera_lens, true, false);
    register_hook_tool(
        "camera.splash",
        "Phase H-b event: throws water spray or dust at the camera lens; it trickles down and evaporates over "
        "camera.lens evaporation_s (dust about 4x slower, rain washes it off). Needs lens droplets on "
        "(enable = true switches them on). Allowed in sequence events.",
        R"json({"type":"object","properties":{"kind":{"type":"string","enum":["water","dust"],"default":"water"},"intensity":{"type":"number","minimum":0,"maximum":1,"default":1},"uv":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":2,"maxItems":2,"description":"where it hits, 0,0 = top left"},"enable":{"type":"boolean"}}})json",
        hooks.camera_splash, true, false);
    register_hook_tool(
        "interact.input",
        "Item 194 tactile interaction: mouse input of one frame for the scene's Interactor (first-person grab "
        "of Interactable doors, drawers, valves, cable plugs and props). grab_pressed on a hovered Interactable "
        "grabs it; drag_dx / drag_dy (pixels) move the hand on doors / drawers / valves; grab_held false "
        "releases; throw_pressed throws a carried prop. steps > 0 runs that many fixed steps now. Returns "
        "interact.status (events since the last call).",
        R"({"type":"object","properties":{"grab_held":{"type":"boolean","default":false},"grab_pressed":{"type":"boolean","default":false},"throw_pressed":{"type":"boolean","default":false},"drag_dx":{"type":"number","default":0},"drag_dy":{"type":"number","default":0},"steps":{"type":"integer","minimum":0,"maximum":10000,"default":0},"fixed_dt":{"type":"number","default":0.016666668}}})",
        hooks.interact_input, true, false);
    register_hook_tool(
        "interact.status",
        "Item 194: interaction state after the last step: interactor, hovered (and its kind), grabbed, "
        "captures_mouse, mechanisms, hand point, grab separation / force, impact sounds played / rate limited, "
        "interaction and impact-audio CPU ms, render interpolation, and the events (grab_begin, opened, "
        "closed, valve_done, plugged, ...) since the last take.",
        R"({"type":"object","properties":{"take_events":{"type":"boolean","default":true}}})",
        hooks.interact_status, false, false);
    register_hook_tool(
        "physics.stats",
        "Item 194: physics world statistics: bodies (dynamic / awake), constraints, max linear / angular "
        "speed, non-finite bodies, impacts of the last step and dropped, PhysicsWorld::step CPU ms of the "
        "last sim call.",
        R"({"type":"object","properties":{}})",
        hooks.physics_stats, false, false);
    register_hook_tool(
        "level.sightline",
        "Item 194 headless level check: from a viewpoint entity (its eye and view direction, or look_at the "
        "target) reports the target's visible fraction (physics rays to a lattice inside its collider bounds; "
        "only colliders occlude), screen occupancy of its projected bounds, centre position and framing "
        "(centered | thirds | free | edge | off_screen) and pass against min_visible / min_occupancy. pairs[] "
        "checks a route in one call.",
        R"({"type":"object","properties":{"from":{"type":"string"},"target":{"type":"string"},"look_at":{"type":"boolean","default":false},"pairs":{"type":"array","items":{"type":"object","properties":{"label":{"type":"string"},"from":{"type":"string"},"target":{"type":"string"},"look_at":{"type":"boolean"},"min_visible":{"type":"number","default":0.5},"min_occupancy":{"type":"number","default":0.002}},"required":["from","target"]}},"width":{"type":"integer","default":1920},"height":{"type":"integer","default":1080},"fov_deg":{"type":"number","default":0,"description":"0 = the viewpoint Camera.fov_deg, else 60"},"lattice":{"type":"integer","minimum":2,"maximum":8,"default":4}}})",
        hooks.level_sightline, false, false);
    register_hook_tool(
        "scene.checkpoint",
        "Saves a labeled snapshot of the live scene onto the bounded checkpoint stack.",
        R"({"type":"object","properties":{"label":{"type":"string"}}})",
        hooks.checkpoint_scene, false, false);
    register_hook_tool(
        "scene.rollback",
        "Restores the live scene from a checkpoint id (latest when omitted), dropping newer ones.",
        R"({"type":"object","properties":{"id":{"type":"string"}}})",
        hooks.rollback_scene, true, false);
    register_hook_tool(
        "scene.save_delta",
        "Item 195 ECS delta save: diffs the live world against the active scene file (re-loaded and "
        "normalised as the baseline) and writes only changed entities (RFC 7386 merge patch per entity "
        "id), added / removed entities and a settings patch to `path` (yun.scene.delta). Returns bytes "
        "(delta vs full save), counts and ms.",
        R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
        hooks.scene_save_delta, false, true);
    register_hook_tool(
        "scene.load_delta",
        "Item 195: re-activates the active scene file with a yun.scene.delta from `path` applied on top "
        "(baseline + delta). Restores the previous live scene if the merged document fails to load.",
        R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
        hooks.scene_load_delta, true, true);
    register_hook_tool(
        "ai.status",
        "Item 196 AI layer after the last step: director (phase, tension, hints), every stalker (state, "
        "position, target, last heard dB, awareness, heard / catches), NavMesh (tiles, polygons, obstacles, "
        "build ms, tiles rebuilt), acoustic BVH boxes, main-thread cost of the last step split into scene / "
        "nav update / director / brains (hearing, sight) / crowd, step-cost p50 / p95 / p99 / max over the "
        "recent history, and the AI events (phase, state, heard, seen, caught, hint, suppressed) since the "
        "last take. active = false for scenes without AI components.",
        R"({"type":"object","properties":{"take_events":{"type":"boolean","default":true}}})",
        hooks.ai_status, false, false);
    register_hook_tool(
        "ai.noise",
        "Item 196: injects a gameplay noise for the AI (position, level_db at 1 m, kind) heard on the next "
        "fixed step through walls / doors / edges (acoustic BVH). steps > 0 runs that many steps now. "
        "direct_only switches hearing to distance only (comparison). Returns ai.status.",
        R"({"type":"object","properties":{"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"level_db":{"type":"number","default":70},"kind":{"type":"string","default":"inject"},"steps":{"type":"integer","minimum":0,"maximum":10000,"default":0},"fixed_dt":{"type":"number","default":0.016666668},"direct_only":{"type":"boolean"}}})",
        hooks.ai_noise, true, false);
    register_hook_tool(
        "nav.path",
        "Item 196: path query on the live NavMesh between two points (feet positions): found, complete "
        "(false = blocked, e.g. by a closed door; the path ends at the closest reachable point), straight-path "
        "corners and length.",
        R"({"type":"object","properties":{"from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},"required":["from","to"]})",
        hooks.nav_path, false, false);
    register_hook_tool(
        "character.status",
        "Item 202 characters after the last frame: every SkinnedCharacter (state idle / walk / stop / reach, "
        "position, URO interval, skinned this frame, clip time, playback rate, stride scale, orientation lean, "
        "pelvis drop, foot IK error), GPU skinning dispatches / vertices of the frame, VAT crowds / instances, "
        "CPU ms of path + animation + palettes (last / max), VAT bake ms, RT mode, skipped (characters / crowds "
        "skipped last frame for invalid input or a failed load) + skip_error; Item 204 soft tissue per "
        "character (regions: tets, free nodes, embedded vertices, step ms, max offset, relative RMS speed, "
        "volume ratio, activation, sleeping, explosions) and soft_ms. active = false for scenes "
        "without SkinnedCharacter / VatCrowd.",
        R"({"type":"object","properties":{}})",
        hooks.character_status, false, false);
    register_hook_tool(
        "character.drive",
        "Item 202: changes SkinnedCharacter components (one `entity`, or all when omitted): enabled, "
        "speed_mps, path (waypoints), loop, lod (auto | full | half | quarter), ik_solver (two_bone | fabrik), "
        "twist (deform | rigid), foot_ik; rt_mode (refit | rebuild | off) switches how the character BLAS "
        "follow the skinned vertices. Non-finite speed, > 1024 waypoints or a coordinate beyond 1e5 m reject "
        "the whole request (item 207). Item 204: soft_tissue (\"\" | all | face,biceps_l,biceps_r,belly), "
        "soft_activation (0..1, face / belly), soft_substeps, soft_bench (fixed 1/60 s soft step, no sleeping: "
        "cost bench while MCP holds the simulation). Phase I-1b: garments (\"\" = none, or a comma list of "
        ".garment.json paths relative to the scene, innermost first). Phase J-1: hair (\"\" = none, a .hair.json "
        "recipe relative to the scene, or \"auto\" = the character's own recipe). Phase J-3: skin (\"\" = plain material, or a "
        ".skin.json recipe relative to the scene: skin maps, subsurface scattering, eyes). Phase J-4: face (\"\" = the mesh as it is, or a "
        ".face.json preset relative to the scene: proportions, eyes, nose, lips; rebuilt on change). Phase J-2b: pose_correctives (0..1, "
        "strength of the character's .correctives.bin), joint_limits (anatomical ranges), self_collision (arms pushed "
        "out of the body). Returns character.status.",
        R"({"type":"object","properties":{"entity":{"type":"string"},"enabled":{"type":"boolean"},"speed_mps":{"type":"number","minimum":0,"maximum":3},"path":{"type":"array","maxItems":1024,"items":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},"loop":{"type":"boolean"},"lod":{"type":"string","enum":["auto","full","half","quarter"]},"ik_solver":{"type":"string","enum":["two_bone","fabrik"]},"twist":{"type":"string","enum":["deform","rigid"]},"foot_ik":{"type":"boolean"},"rt_mode":{"type":"string","enum":["refit","rebuild","off"]},"soft_tissue":{"type":"string"},"soft_activation":{"type":"number","minimum":0,"maximum":1},"soft_substeps":{"type":"integer","minimum":1,"maximum":16},"soft_bench":{"type":"boolean"},"garments":{"type":"string"},"hair":{"type":"string"},"skin":{"type":"string"},"face":{"type":"string"},"pose_correctives":{"type":"number","minimum":0,"maximum":1},"joint_limits":{"type":"boolean"},"self_collision":{"type":"boolean"}}})",
        hooks.character_drive, true, false);
    register_hook_tool(
        "forensics.status",
        "Item 205 forensics after the last frame: scan (targets, revealed scannables), holograms, overlay "
        "segments / glyphs, ForensicTimeline pose cache (keyframes, tracks, bytes, scrub / record CPU us, "
        "pose state hash), Destructibles (pieces, prefractured, broken, fracture / break CPU ms, volumes) and "
        "debris CPU ms. active = false for scenes without forensic components.",
        R"({"type":"object","properties":{}})",
        hooks.forensics_status, false, false);
    register_hook_tool(
        "forensics.scan",
        "Item 205: changes every ForensicScan: active (starting resets the wave), restart (wave from zero, "
        "scannables hidden again), origin_camera, origin, wave_speed_mps, range_m, outline_px, xray, mask "
        "(id | jittered comparison). Returns forensics.status.",
        R"({"type":"object","properties":{"active":{"type":"boolean"},"restart":{"type":"boolean"},"origin_camera":{"type":"boolean"},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"wave_speed_mps":{"type":"number","minimum":0},"range_m":{"type":"number","minimum":0},"outline_px":{"type":"number","minimum":1,"maximum":8},"xray":{"type":"boolean"},"mask":{"type":"string","enum":["id","jittered"]}}})",
        hooks.forensics_scan, true, false);
    register_hook_tool(
        "forensics.timeline",
        "Item 205: changes the ForensicTimeline: enabled, mode (record | scrub: the simulation holds and the "
        "scene is posed from the keyframe cache at time_s after the first keyframe), time_s, record_hz, "
        "duration_s; hash_times returns the pose state hash at those times. Returns forensics.status.",
        R"({"type":"object","properties":{"enabled":{"type":"boolean"},"mode":{"type":"string","enum":["record","scrub"]},"time_s":{"type":"number","minimum":0},"record_hz":{"type":"number","minimum":1,"maximum":240},"duration_s":{"type":"number","minimum":0.5,"maximum":600},"hash_times":{"type":"array","items":{"type":"number"}}}})",
        hooks.forensics_timeline, true, false);
    register_hook_tool(
        "forensics.break",
        "Item 205: breaks a Destructible (`entity`, or the first): impact (world point), direction (push), "
        "fracture (prefracture | runtime); reset = true makes it whole again; defer = true breaks it inside the "
        "next rendered frame (frame hitch measurement). Returns forensics.status with "
        "last_break_ms (CPU of the break: runtime fracture + uploads + shard bodies).",
        R"({"type":"object","properties":{"entity":{"type":"string"},"impact":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fracture":{"type":"string","enum":["prefracture","runtime"]},"reset":{"type":"boolean"},"defer":{"type":"boolean"}}})",
        hooks.forensics_break, true, false);
    register_hook_tool(
        "voxel.status",
        "Item 213 voxels after the last frame: the first enabled VoxelVolume's shown chunks (per LOD), "
        "triangles, CPU / GPU bytes, set swaps, edits, LOD0 collider bodies and timings (worker: generate, "
        "edit, mesh, collider, per-edit-chunk, edit-to-commit wall time; main thread: update, uploads, body "
        "swaps, total per frame, hitch frames > 0.5 ms). active = false without a VoxelVolume. reset_timings = "
        "true clears the timings and hitch count after reporting them; seam_audit = true welds the shown chunk "
        "meshes and reports open / non-manifold / mismatched edges (seams).",
        R"({"type":"object","properties":{"reset_timings":{"type":"boolean"},"seam_audit":{"type":"boolean"}}})",
        hooks.voxel_status, false, false);
    register_hook_tool(
        "voxel.edit",
        "Item 213: sphere CSG edit of the active VoxelVolume (op remove | add, world center, radius_m). The "
        "touched chunks are re-meshed on the worker threads and swapped in together (seams stay closed); "
        "wait = true blocks until committed (edit_wait_ms); snap_to_surface = true moves center.y onto the "
        "LOD0 collider surface under center.xz (edit_center). Edits are runtime state (not saved). Returns "
        "voxel.status.",
        R"({"type":"object","properties":{"snap_to_surface":{"type":"boolean"},"op":{"type":"string","enum":["remove","add"]},"center":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"radius_m":{"type":"number","exclusiveMinimum":0,"maximum":64},"wait":{"type":"boolean"},"timeout_ms":{"type":"number","minimum":1,"maximum":60000}},"required":["center"]})",
        hooks.voxel_edit, true, false);
    register_hook_tool(
        "narrative.status",
        "Item 208 narrative after the last frame: the NarrativeDirector graph (id, nodes, facts, meters, "
        "fired node ids, ending, state hash), the enabled nodes, the hint blackboard (level 0-3, target node, "
        "hint text, idle seconds / scans, failures, escalations) and the events since the last take (fired, "
        "hint, scan). active = false for scenes without a NarrativeDirector.",
        R"({"type":"object","properties":{"take_events":{"type":"boolean","default":true}}})",
        hooks.narrative_status, false, false);
    register_hook_tool(
        "narrative.act",
        "Item 208: fires a node of the narrative graph (`node` id; rejected when not enabled, which counts as a "
        "failed attempt for the hints unless `quiet`), or reports a failed deduction (`fail` = true) or an idle "
        "scan (`idle_scan` = true); reset = true restarts the graph. Returns narrative.status.",
        R"({"type":"object","properties":{"node":{"type":"string"},"fail":{"type":"boolean"},"idle_scan":{"type":"boolean"},"quiet":{"type":"boolean"},"reset":{"type":"boolean"}}})",
        hooks.narrative_act, true, false);
    register_hook_tool(
        "narrative.hint",
        "Item 208: advances the hint blackboard by `seconds` of idle time (no progress) and returns "
        "narrative.status (level, target, text).",
        R"({"type":"object","properties":{"seconds":{"type":"number","minimum":0,"maximum":100000}}})",
        hooks.narrative_hint, true, false);
    register_hook_tool(
        "narrative.export_ink",
        "Item 208: Ink-compatible export of the active narrative graph (or `graph`, a .yun.narrative.json path "
        "relative to the scene): VAR per fact / meter, a hub of guarded choices, one knot per node. Writes `path` "
        "when given; returns the text and its stats.",
        R"({"type":"object","properties":{"graph":{"type":"string"},"path":{"type":"string"}}})",
        hooks.narrative_export_ink, false, true);
    register_hook_tool(
        "camera.status",
        "Item 208 camera director after the last frame: per CameraDirector (entity, mode stack | fsm, request "
        "stack, active shot, pose, spring arm length) and the stats since the last reset (frames, penetration "
        "frames, arm hits, occluded frames, transitions, cuts, pops, max step m / deg, CPU ms). active = false "
        "without a CameraDirector.",
        R"({"type":"object","properties":{}})",
        hooks.camera_status, false, false);
    register_hook_tool(
        "camera.director",
        "Item 208: drives the CameraDirector (`entity`, or every one): push a shot (explore | scan | dialogue | "
        "cutscene; cutscene takes `shot_entity`, a CameraShot entity, or position + look_at) with an optional "
        "priority, pop a request id (`pop`, or `pop_kind`), clear the stack, set mode (stack | fsm), target / "
        "partner / focus entities, probe_radius, blend_s, enabled; reset_stats zeroes the stats. Returns "
        "camera.status with the pushed request id.",
        R"({"type":"object","properties":{"entity":{"type":"string"},"push":{"type":"string","enum":["explore","scan","dialogue","cutscene"]},"priority":{"type":"integer"},"shot_entity":{"type":"string"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"look_at":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fov_deg":{"type":"number","minimum":5,"maximum":150},"pop":{"type":"integer"},"pop_kind":{"type":"string","enum":["explore","scan","dialogue","cutscene"]},"clear":{"type":"boolean"},"mode":{"type":"string","enum":["stack","fsm"]},"target":{"type":"string"},"partner":{"type":"string"},"focus":{"type":"string"},"probe_radius":{"type":"number","minimum":0,"maximum":2},"blend_s":{"type":"number","minimum":0,"maximum":10},"enabled":{"type":"boolean"},"reset_stats":{"type":"boolean"}}})",
        hooks.camera_director, true, false);
    register_hook_tool(
        "camera.look",
        "Phase G1.5: player look input of the CameraDirector (`entity`, or the first one): turns the explore / "
        "scan orbit by yaw_delta_deg / pitch_delta_deg (+ = left / up); recenter = true hands the camera back to "
        "the automatic follow. accepted = false while a dialogue / cutscene shot or timeline scrubbing owns the "
        "camera (the input is dropped).",
        R"({"type":"object","properties":{"entity":{"type":"string"},"yaw_delta_deg":{"type":"number"},"pitch_delta_deg":{"type":"number"},"recenter":{"type":"boolean"}}})",
        hooks.camera_look, true, false);
    register_hook_tool(
        "camera.telemetry",
        "Item 208 greybox telemetry of the GreyboxTelemetry component: reset = true starts over; returns the "
        "report (grid, duration, samples, route length, dwell / gaze heatmaps in seconds, gaze per entity, time "
        "per location, route samples unless route = false) and writes it to `path` when given.",
        R"({"type":"object","properties":{"reset":{"type":"boolean"},"route":{"type":"boolean","default":true},"path":{"type":"string"}}})",
        hooks.camera_telemetry, false, true);
    register_hook_tool(
        "sim.playtest",
        "Runs a headless replay playtest on the live scene and returns a PlaytestReport.",
        R"({"type":"object","properties":{"max_steps":{"type":"integer","default":600},"fixed_dt":{"type":"number"},"seed":{"type":"integer","default":42},"tracked_entity_id":{"type":"string"},"stuck_window_steps":{"type":"integer"},"stuck_min_distance":{"type":"number"},"goal_log_substring":{"type":"string"},"replay":{"type":"object"},"replay_path":{"type":"string"}}})",
        hooks.run_playtest, false, true);

    register_asset_tools(registry, hooks, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });
    register_polyhaven_tools(registry, hooks, world, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });
    register_mesh_tools(registry, hooks, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });
    register_terrain_tools(registry, hooks, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });
    register_e1_tools(registry, hooks, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });
    register_e4_tools(registry, hooks, [hooks, loaded_dir] {
        return hooks.active_scene_dir ? hooks.active_scene_dir() : *loaded_dir;
    });

    register_anim_tools(registry, hooks, scene_dir_fn);
    register_rig_tools(registry, hooks, scene_dir_fn);
    register_look_tools(registry, hooks, world, scene_dir_fn);
    register_audio_tools(registry, hooks, world, scene_dir_fn);
#ifdef YR_HAS_AUDIO_GEN
    register_audio_gen_tools(registry, hooks, scene_dir_fn); // item 215, YR_ENABLE_AUDIO_GEN only
#endif
    register_frame_qa_tool(registry, hooks, world);

    // 10. render.capture_review_pack
    register_review_pack_tool(registry, world, std::move(hooks));
    register_meta_tools(registry);
    register_batch_tool(registry);
}

} // namespace yr::ai_bridge
