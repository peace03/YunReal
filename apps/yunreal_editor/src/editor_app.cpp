#include "yunreal/editor/editor_app.hpp"

#include "editor_math.hpp"
#include "editor_panels.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <ImGuizmo.h>

#include <string>
#include <system_error>

namespace yr::editor {

EditorApp::EditorApp()
    : mcp_input_buffer_(
          R"({"jsonrpc":"2.0","id":100,"method":"tools/call","params":{"name":"scene.inspect","arguments":{}}})") {}

EditorApp::~EditorApp() {
    shutdown();
}

Result<void> EditorApp::initialize(const EditorConfig& config) {
    if (initialized_) {
        shutdown();
    }
    if (config.width == 0 || config.height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Editor dimensions must be non-zero.");
    }

    config_ = config;
    const std::filesystem::path resolved_sdk = detail::detect_ts_sdk_dir(config.ts_sdk_dir);

    runtime::RuntimeConfig rt_cfg{};
    rt_cfg.headless = config.headless;
    rt_cfg.enable_validation = config.enable_validation;
    rt_cfg.enable_gpu_timestamps = config.enable_gpu_timestamps;
    rt_cfg.enable_rhi = true;
    rt_cfg.enable_physics = config.enable_physics;
    rt_cfg.enable_audio = config.enable_audio;
    rt_cfg.enable_animation = config.enable_animation;
    rt_cfg.enable_scripts = config.enable_scripts && !resolved_sdk.empty();
    rt_cfg.enable_meshlets = config.enable_meshlets;
    rt_cfg.enable_rt_gi = config.enable_rt_gi;
    rt_cfg.enable_particles = config.enable_particles;
    rt_cfg.enable_hot_reload = config.enable_hot_reload;
    rt_cfg.width = config.width;
    rt_cfg.height = config.height;
    rt_cfg.fixed_dt = config.fixed_dt;
    rt_cfg.seed = config.seed;
    rt_cfg.ts_sdk_dir = resolved_sdk;
    rt_cfg.shader_root = config.shader_root;
    rt_cfg.window = config.window;

    if (auto r = runtime_.initialize(rt_cfg); !r) {
        shutdown();
        return r;
    }

    runtime_.set_live_sync_callback(
        [this](std::string_view event_name, std::string_view payload_json) {
            handle_live_sync_event(event_name, payload_json);
        });

    IMGUI_CHECKVERSION();
    imgui_context_ = ImGui::CreateContext();
    if (!imgui_context_) {
        shutdown();
        return make_error(ErrorCode::Unknown, "Failed to create Dear ImGui context.");
    }
    ImGui::SetCurrentContext(imgui_context_);
    ImGuizmo::SetImGuiContext(imgui_context_);
    ImGuizmo::Enable(true);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.DisplaySize = ImVec2(static_cast<f32>(config.width), static_cast<f32>(config.height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    if (config.headless) {
        io.IniFilename = nullptr;
    }
    ImGui::StyleColorsDark();

    if (!config.headless && config.window && config.window->native_handle()) {
        if (!ImGui_ImplSDL3_InitForVulkan(
                static_cast<SDL_Window*>(config.window->native_handle()))) {
            shutdown();
            return make_error(ErrorCode::IoError, "ImGui_ImplSDL3_InitForVulkan failed.");
        }
        sdl3_backend_initialized_ = true;
    }

    rhi::IRhiDevice* device = runtime_.rhi_device();
    if (!device) {
        shutdown();
        return make_error(ErrorCode::RhiError, "EngineRuntime RHI device is null.");
    }

    if (auto r = renderer_.initialize(*device, config.shader_root); !r) {
        shutdown();
        return r;
    }

    if (config.headless) {
        if (auto r = recreate_composite_target(config.width, config.height); !r) {
            shutdown();
            return r;
        }
    }

    dock_layout_initialized_ = false;
    frame_counter_ = 0;
    live_sync_count_ = 0;
    last_physics_state_hash_ = 0;
    mcp_console_log_.clear();
    initialized_ = true;

    if (!config.initial_scene.empty()) {
        if (auto loaded = load_scene(config.initial_scene); !loaded) {
            shutdown();
            return std::unexpected(loaded.error());
        }
    }

    status_message_ = "Editor Initialized";
    return {};
}

void EditorApp::shutdown() {
    if (rhi::IRhiDevice* device = runtime_.rhi_device()) {
        device->wait_idle();
        if (composite_target_.is_valid()) {
            device->destroy_texture(composite_target_);
            composite_target_ = rhi::TextureHandle{};
            composite_width_ = 0;
            composite_height_ = 0;
        }
        if (renderer_.is_initialized()) {
            renderer_.destroy(*device);
        }
    }

    if (imgui_context_) {
        ImGui::SetCurrentContext(imgui_context_);
        if (sdl3_backend_initialized_) {
            ImGui_ImplSDL3_Shutdown();
            sdl3_backend_initialized_ = false;
        }
        ImGui::DestroyContext(imgui_context_);
        imgui_context_ = nullptr;
    }

    runtime_.shutdown();
    initialized_ = false;
    dock_layout_initialized_ = false;
}

Result<void> EditorApp::recreate_composite_target(u32 width, u32 height) {
    rhi::IRhiDevice* device = runtime_.rhi_device();
    if (!device) {
        return make_error(ErrorCode::RhiError, "RHI device unavailable.");
    }
    if (composite_target_.is_valid() && composite_width_ == width && composite_height_ == height) {
        return {};
    }
    device->wait_idle();
    if (composite_target_.is_valid()) {
        device->destroy_texture(composite_target_);
        composite_target_ = rhi::TextureHandle{};
    }
    auto tex = device->create_texture({
        .width = width,
        .height = height,
        .format = rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "editor_composite_rgba8",
    });
    if (!tex) {
        return std::unexpected(tex.error());
    }
    composite_target_ = *tex;
    composite_width_ = width;
    composite_height_ = height;
    return {};
}

Result<ecs::SceneDocument> EditorApp::load_scene(const std::filesystem::path& scene_path) {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    std::filesystem::path resolved = scene_path;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(resolved, ec) || ec) {
        auto repo_hit = detail::find_repo_file(scene_path);
        if (!repo_hit.empty()) {
            resolved = std::move(repo_hit);
        }
    }
    auto doc = runtime_.load_scene_file(resolved);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    if (doc->settings) {
        scene_settings_ = *doc->settings;
    } else {
        scene_settings_ = ecs::SceneSettings{};
        scene_settings_.fixed_dt = config_.fixed_dt;
        scene_settings_.seed = config_.seed;
    }
    selected_entity_id_.clear();
    ensure_valid_selection();
    status_message_ = "Loaded scene: " + detail::path_to_utf8(resolved.filename());
    return doc;
}

Result<void> EditorApp::save_active_scene(const std::filesystem::path& override_path) {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    const std::filesystem::path target =
        override_path.empty() ? runtime_.active_scene_path() : override_path;
    if (target.empty()) {
        return make_error(ErrorCode::InvalidArgument, "No active scene path to save.");
    }
    // Preserve the loaded scene's settings (render_graph, environment_hdri, gravity, ...).
    if (auto r = ecs::save_scene_file(runtime_.world(), target, scene_settings_); !r) {
        return r;
    }
    status_message_ = "Saved scene: " + detail::path_to_utf8(target.filename());
    return {};
}

Result<void> EditorApp::resize(u32 width, u32 height) {
    if (!initialized_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Resize dimensions must be non-zero.");
    }
    config_.width = width;
    config_.height = height;
    if (auto r = runtime_.resize(width, height); !r) {
        return r;
    }
    if (config_.headless) {
        if (auto r = recreate_composite_target(width, height); !r) {
            return r;
        }
    }
    return {};
}

Result<EditorFrameMetrics> EditorApp::tick_and_render_frame(rhi::TextureHandle external_target,
                                                            rhi::Format target_format,
                                                            f32 delta_seconds) {
    if (!initialized_ || !imgui_context_) {
        return make_error(ErrorCode::InvalidArgument, "EditorApp is not initialized.");
    }

    if (config_.enable_hot_reload) {
        (void)runtime_.poll_hot_reload();
    }

    if (playing_) {
        if (auto step = runtime_.step_simulation(1, config_.fixed_dt, config_.seed)) {
            last_physics_state_hash_ = step->physics_state_hash;
        } else {
            playing_ = false; // surface the failure instead of silently retrying every frame
            status_message_ = "Simulation stopped: " + step.error().message;
        }
    }

    auto rt_stats_res = runtime_.render_frame();
    if (!rt_stats_res) {
        return std::unexpected(rt_stats_res.error());
    }
    sync_frame_report_from_stats(*rt_stats_res);
    ensure_valid_selection();

    ImGui::SetCurrentContext(imgui_context_);
    ImGuizmo::SetImGuiContext(imgui_context_);
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = (delta_seconds > 0.0f) ? delta_seconds : (1.0f / 60.0f);
    if (sdl3_backend_initialized_) {
        ImGui_ImplSDL3_NewFrame();
    } else {
        io.DisplaySize = ImVec2(static_cast<f32>(config_.width), static_cast<f32>(config_.height));
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    }

    frame_gizmo_drawn_ = false;
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    draw_editor_ui(*this);

    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();

    rhi::TextureHandle render_target = external_target;
    rhi::Format fmt = target_format;
    if (!render_target.is_valid()) {
        if (auto r = recreate_composite_target(config_.width, config_.height); !r) {
            return std::unexpected(r.error());
        }
        render_target = composite_target_;
        fmt = rhi::Format::RGBA8_UNORM;
    }

    rhi::IRhiDevice* device = runtime_.rhi_device();
    if (!device) {
        return make_error(ErrorCode::RhiError, "RHI device unavailable.");
    }

    auto ui_stats_res = renderer_.render_frame(
        *device, render_target, fmt, config_.width, config_.height, draw_data);
    auto deferred = std::move(deferred_ui_actions_);
    deferred_ui_actions_.clear();
    for (auto& action : deferred) {
        action();
    }
    if (!ui_stats_res) {
        return std::unexpected(ui_stats_res.error());
    }

    ++frame_counter_;
    last_metrics_ = EditorFrameMetrics{
        .frame_index = frame_counter_,
        .width = config_.width,
        .height = config_.height,
        .imgui_vertices = ui_stats_res->vertex_count,
        .imgui_indices = ui_stats_res->index_count,
        .imgui_draw_calls = ui_stats_res->draw_calls,
        .validation_errors = device->validation_error_count(),
        .gizmo_drawn = frame_gizmo_drawn_,
        .runtime_stats = *rt_stats_res,
    };
    return last_metrics_;
}

Result<std::vector<u8>> EditorApp::readback_composite_rgba8() const {
    if (!initialized_ || !composite_target_.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Headless composite target is not available for readback.");
    }
    const rhi::IRhiDevice* dev = runtime_.rhi_device();
    if (!dev) {
        return make_error(ErrorCode::RhiError, "RHI device unavailable.");
    }
    return const_cast<rhi::IRhiDevice*>(dev)->readback_texture(composite_target_);
}

Result<void> EditorApp::export_composite_png(const std::filesystem::path& output_png) const {
    auto rgba = readback_composite_rgba8();
    if (!rgba) {
        return std::unexpected(rgba.error());
    }
    if (output_png.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(output_png.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError, "Failed to create output directory.",
                              ec.message());
        }
    }
    return asset::write_png_rgba8(
        detail::path_to_utf8(output_png),
        asset::ImageRgba8{
            .width = composite_width_,
            .height = composite_height_,
            .pixels = std::move(*rgba),
        });
}

} // namespace yr::editor
