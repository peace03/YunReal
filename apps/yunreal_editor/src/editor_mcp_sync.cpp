#include "yunreal/editor/editor_app.hpp"

#include "editor_math.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ecs/components.hpp"

#include <format>
#include <algorithm>
#include <glaze/glaze.hpp>
#include <string>

namespace yr::editor {

namespace {

constexpr usize kMaxConsoleEntries = 128;

} // namespace

void EditorApp::select_entity(std::string_view entity_id) {
    selected_entity_id_ = std::string(entity_id);
}

Result<std::string> EditorApp::patch_entity_transform(std::string_view entity_id,
                                                      const ecs::Transform& transform) {
    std::string encoded;
    if (glz::write_json(transform, encoded)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize Transform component.");
    }
    return patch_entity_component_json(entity_id, "Transform", encoded);
}

Result<std::string> EditorApp::patch_entity_component_json(std::string_view entity_id,
                                                           std::string_view component_key,
                                                           std::string_view component_value_json) {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    auto patch_array_res = detail::build_component_patch_json(
        runtime_.world(), entity_id, component_key, component_value_json);
    if (!patch_array_res) {
        return std::unexpected(patch_array_res.error());
    }

    const std::string params_json =
        std::string(R"({"atomic":true,"patch":)") + *patch_array_res + "}";
    auto invoke_res = runtime_.mcp_registry().invoke("scene.patch", params_json);
    if (!invoke_res) {
        append_console_entry(McpConsoleEntry{
            .label =
                "scene.patch (" + std::string(entity_id) + "." + std::string(component_key) + ")",
            .request_json = params_json,
            .response_json = invoke_res.error().message,
            .is_error = true,
            .is_live_sync = false,
        });
        return std::unexpected(invoke_res.error());
    }
    status_message_ = "Patched " + std::string(entity_id) + "." + std::string(component_key);
    return invoke_res;
}

std::string EditorApp::execute_mcp_json_rpc(std::string_view json_rpc_request) {
    const std::string resp =
        ai_bridge::handle_json_rpc_message(runtime_.mcp_registry(), json_rpc_request);
    const bool is_err = (resp.find(R"("error":)") != std::string::npos) ||
                        (resp.find(R"("isError":true)") != std::string::npos);
    append_console_entry(McpConsoleEntry{
        .label = "JSON-RPC",
        .request_json = std::string(json_rpc_request),
        .response_json = resp,
        .is_error = is_err,
        .is_live_sync = false,
    });
    ensure_valid_selection();
    return resp;
}

Result<ai_bridge::FrameReport> EditorApp::refresh_profiler(u32 frames) {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    const std::string args = R"({"frames":)" + std::to_string((std::max)(1u, frames)) + "}";
    auto res = runtime_.mcp_registry().invoke("render.profile_frame", args);
    if (!res) {
        append_console_entry(McpConsoleEntry{
            .label = "render.profile_frame",
            .request_json = args,
            .response_json = res.error().message,
            .is_error = true,
            .is_live_sync = false,
        });
        return std::unexpected(res.error());
    }
    ai_bridge::FrameReport report{};
    if (glz::read_json(report, *res)) {
        return make_error(ErrorCode::ParseError, "Failed to parse render.profile_frame response.");
    }
    last_frame_report_ = report;
    append_console_entry(McpConsoleEntry{
        .label = "render.profile_frame",
        .request_json = args,
        .response_json = *res,
        .is_error = false,
        .is_live_sync = false,
    });
    return report;
}

Result<runtime::SimStepResult> EditorApp::step_simulation_once() {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    // std::format emits the shortest round-trip, locale-independent float (exact 1/60, no
    // 6-digit truncation), so Step matches Play's dt bit-for-bit.
    const std::string args =
        std::format(R"({{"steps":1,"fixed_dt":{},"seed":{}}})", config_.fixed_dt, config_.seed);
    auto res = runtime_.mcp_registry().invoke("sim.step", args);
    if (!res) {
        append_console_entry(McpConsoleEntry{
            .label = "sim.step",
            .request_json = args,
            .response_json = res.error().message,
            .is_error = true,
            .is_live_sync = false,
        });
        return std::unexpected(res.error());
    }
    runtime::SimStepResult step{};
    if (glz::read_json(step, *res)) {
        return make_error(ErrorCode::ParseError, "Failed to parse sim.step response.");
    }
    last_physics_state_hash_ = step.physics_state_hash;
    status_message_ = "Stepped sim #" + std::to_string(step.total_sim_steps);
    return step;
}

Result<runtime::ScriptReloadSummary> EditorApp::reload_scripts() {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    const std::string args = R"({"module_path":"all"})";
    auto res = runtime_.mcp_registry().invoke("script.reload", args);
    if (!res) {
        append_console_entry(McpConsoleEntry{
            .label = "script.reload",
            .request_json = args,
            .response_json = res.error().message,
            .is_error = true,
            .is_live_sync = false,
        });
        return std::unexpected(res.error());
    }
    runtime::ScriptReloadSummary summary{};
    if (glz::read_json(summary, *res)) {
        return make_error(ErrorCode::ParseError, "Failed to parse script.reload response.");
    }
    status_message_ = "Reloaded " + std::to_string(summary.reloaded_count) + " script(s)";
    return summary;
}

void EditorApp::set_status_message(std::string msg) {
    status_message_ = std::move(msg);
}

void EditorApp::ensure_valid_selection() {
    bool found_current = false;
    std::string fallback_with_transform;
    std::string fallback_any;

    runtime_.world().raw().each([&](flecs::entity e) {
        if (!detail::is_user_scene_entity(e)) {
            return;
        }
        const char* cname = e.name().c_str();
        if (!cname || cname[0] == '\0') {
            return;
        }
        const std::string id(cname);
        if (!selected_entity_id_.empty() && id == selected_entity_id_) {
            found_current = true;
        }
        if (fallback_any.empty()) {
            fallback_any = id;
        }
        if (fallback_with_transform.empty() && e.has<ecs::Transform>() && !e.has<ecs::Camera>()) {
            fallback_with_transform = id;
        }
    });

    if (!found_current) {
        selected_entity_id_ =
            !fallback_with_transform.empty() ? fallback_with_transform : fallback_any;
    }
}

void EditorApp::handle_live_sync_event(std::string_view event_name,
                                       std::string_view payload_json) {
    ++live_sync_count_;
    ensure_valid_selection();
    append_console_entry(McpConsoleEntry{
        .label = std::string(event_name),
        .request_json = {},
        .response_json = std::string(payload_json),
        .is_error = false,
        .is_live_sync = true,
    });
    status_message_ = "Live Sync: " + std::string(event_name);
}

void EditorApp::append_console_entry(McpConsoleEntry entry) {
    if (mcp_console_log_.size() >= kMaxConsoleEntries) {
        mcp_console_log_.erase(mcp_console_log_.begin());
    }
    mcp_console_log_.push_back(std::move(entry));
}

void EditorApp::sync_frame_report_from_stats(const runtime::RuntimeFrameStats& stats) {
    last_frame_report_.frame_index = stats.frame_index;
    last_frame_report_.width = stats.width;
    last_frame_report_.height = stats.height;
    last_frame_report_.total_cpu_ms = stats.cpu_ms;
    last_frame_report_.total_gpu_ms = stats.gpu_ms;
    last_frame_report_.validation_errors = stats.validation_errors;
    if (const rhi::IRhiDevice* dev = runtime_.rhi_device()) {
        last_frame_report_.vram_used_mb =
            static_cast<f64>(dev->capabilities().dedicated_vram_bytes) / (1024.0 * 1024.0);
        last_frame_report_.passes.clear();
        for (const auto& t : dev->last_pass_timings()) {
            last_frame_report_.passes.push_back(ai_bridge::PassTimingReport{
                .pass_name = t.pass_name,
                .gpu_time_ms = t.gpu_time_ms,
                .draw_calls = t.draw_calls,
                .triangles = t.triangles,
                .meshlets = stats.meshlets_visible,
            });
        }
    }
}

} // namespace yr::editor
