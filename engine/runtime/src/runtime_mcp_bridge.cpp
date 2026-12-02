#include "runtime_internal.hpp"

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/asset/shader_compiler.hpp"

#include <chrono>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>

namespace yr::runtime {

namespace mcp_bridge_detail {

struct SceneLoadResponse {
    bool ok = true;
    std::string scene_path;
    u64 entity_count = 0;
    f64 load_ms = 0.0;
};

struct ShaderRecompileResponse {
    bool ok = true;
    std::string shader_path;
    u64 bindings = 0;
    std::string diagnostics;
};

} // namespace mcp_bridge_detail

void EngineRuntime::Impl::bind_mcp_tools(EngineRuntime& runtime) {
    ai_bridge::McpEngineHooks hooks{};

    // 1. scene.load
    hooks.load_scene = [&runtime](std::string_view scene_path) -> Result<std::string> {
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
        };
        std::string out;
        if (glz::write_json(resp, out)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize scene.load response.");
        }
        return out;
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
    hooks.profile_frame = [&runtime](u32 frames) -> Result<ai_bridge::FrameReport> {
        return runtime.profile_frame(frames);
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

    // Live-editor synchronization notification hook
    hooks.on_live_sync = [this](std::string_view event_name, std::string_view payload_json) {
        if (live_sync_cb) {
            live_sync_cb(event_name, payload_json);
        }
    };

    hooks.allowed_path_roots = config.allowed_path_roots;

    ai_bridge::register_default_tools(*mcp_registry, world, std::move(hooks));
}

} // namespace yr::runtime
