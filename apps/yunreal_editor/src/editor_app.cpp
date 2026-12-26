#include "yunreal/editor/editor_app.hpp"

#include "editor_math.hpp"
#include "editor_panels.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_sdl3.h>
#include <imgui_freetype.h>
#include <ImGuizmo.h>

#include <string>
#include <system_error>

namespace yr::editor {

bool load_korean_font(ImGuiIO& io, const std::filesystem::path& font_path, f32 pixel_size) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(font_path, ec)) {
        return false;
    }
    // GetGlyphRangesKorean of ImGui 1.91.9 (Latin, jamo, the 11172 syllables) plus the dashes, arrows and
    // circled digits of commit subjects. U+2026 stays out: ImGui draws its own "..." for cut labels.
    static const ImWchar kRanges[] = {0x0020, 0x00FF, 0x2010, 0x2025, 0x2190, 0x2199, 0x2460, 0x2473,
                                      0x3131, 0x3163, 0xAC00, 0xD7A3, 0xFFFD, 0xFFFD, 0};
    ImFontConfig cfg{};
    cfg.OversampleH = 1; // keeps the ~11k-glyph atlas small
    cfg.OversampleV = 1;
    const std::string utf8_path = font_path.generic_string();
    return io.Fonts->AddFontFromFileTTF(utf8_path.c_str(), pixel_size, &cfg, kRanges) != nullptr;
}

bool merge_emoji_font(ImGuiIO& io, const std::filesystem::path& font_path, f32 pixel_size) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(font_path, ec) || io.Fonts->Fonts.Size == 0) {
        return false;
    }
    // Only emoji blocks are baked, keeping the extra atlas area small. The builder's static range
    // storage must outlive the atlas build, so it is function-local static (ranges are constant).
    static const ImWchar kEmojiRanges[] = {
        0x2600, 0x27BF,   // Misc symbols + dingbats
        0x1F300, 0x1FAFF, // Pictographs, emoticons, transport, supplemental symbols
        0,
    };
    ImFontConfig cfg{};
    cfg.MergeMode = true;
    cfg.OversampleH = 1;
    cfg.OversampleV = 1;
    cfg.FontLoaderFlags |= ImGuiFreeTypeBuilderFlags_LoadColor;
    const std::string utf8_path = font_path.generic_string();
    return io.Fonts->AddFontFromFileTTF(utf8_path.c_str(), pixel_size, &cfg, kEmojiRanges) !=
           nullptr;
}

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
    namespace tool_style = editor_overlay::tool_style;
    tool_style::apply();
    // Hangul needs a real font (ProggyClean has none): the bundled Noto Sans KR, else the system's
    // Malgun Gothic, else ImGui's built-in font (Hangul then renders as '?').
    {
        // ponytail: fixed system path; use SHGetKnownFolderPath(FOLDERID_Fonts) if Windows lives elsewhere.
        const std::filesystem::path malgun = "C:/Windows/Fonts/malgun.ttf";
        if (!load_korean_font(io, tool_style::korean_font_path(), tool_style::kFontPx) &&
            !load_korean_font(io, malgun, tool_style::kFontPx)) {
            io.Fonts->AddFontDefault();
        }
        // Color emoji (COLRv0) merged on top; silently skipped when the font file is absent.
        merge_emoji_font(io, "C:/Windows/Fonts/seguiemj.ttf", tool_style::kFontPx);
        // Symbols the emoji font lacks (e.g. U+2605); earlier merges keep priority.
        merge_emoji_font(io, "C:/Windows/Fonts/seguisym.ttf", tool_style::kFontPx);
    }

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
    if (!config.update_report.empty()) {
        update_report_ = read_update_report(config.update_report);
    }
    if (config.check_updates) {
        check_for_updates(false);
    }
    return {};
}

void EditorApp::shutdown() {
    update_checker_.stop();
    update_status_ = {};
    update_report_.reset();
    update_check_manual_ = update_dismissed_ = update_unsaved_ = exit_requested_ = false;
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
    if (auto r = ecs::save_scene_file(runtime_.world(), target, runtime_.active_scene_settings()); !r) {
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

namespace {

[[nodiscard]] ImGuiKey imgui_key_from_vk(yr::i32 vk) {
    if (vk >= 'A' && vk <= 'Z') return static_cast<ImGuiKey>(ImGuiKey_A + (vk - 'A'));
    if (vk >= '0' && vk <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + (vk - '0'));
    switch (vk) {
    case 0x25: return ImGuiKey_LeftArrow;
    case 0x26: return ImGuiKey_UpArrow;
    case 0x27: return ImGuiKey_RightArrow;
    case 0x28: return ImGuiKey_DownArrow;
    case 0x20: return ImGuiKey_Space;
    case 0x1B: return ImGuiKey_Escape;
    case 0x0D: return ImGuiKey_Enter;
    case 0x09: return ImGuiKey_Tab;
    case 0x08: return ImGuiKey_Backspace;
    case 0x2E: return ImGuiKey_Delete;
    case 0x2D: return ImGuiKey_Insert;
    case 0x24: return ImGuiKey_Home;
    case 0x23: return ImGuiKey_End;
    case 0x21: return ImGuiKey_PageUp;
    case 0x22: return ImGuiKey_PageDown;
    case 0x10: case 0xA0: return ImGuiKey_LeftShift;
    case 0xA1: return ImGuiKey_RightShift;
    case 0x11: case 0xA2: return ImGuiKey_LeftCtrl;
    case 0xA3: return ImGuiKey_RightCtrl;
    case 0x12: case 0xA4: return ImGuiKey_LeftAlt;
    case 0xA5: return ImGuiKey_RightAlt;
    default:
        if (vk >= 0x70 && vk <= 0x7B) return static_cast<ImGuiKey>(ImGuiKey_F1 + (vk - 0x70));
        return ImGuiKey_None;
    }
}

} // namespace

void EditorApp::apply_injected_input() {
    ImGuiIO& io = ImGui::GetIO();
    // One ordered stream: keys/text/mouse are replayed in arrival order, at most one mouse state
    // change per frame (InjectedReplayer), so "Ctrl down, click, Ctrl up" keeps its order even
    // when the whole sequence arrives in a single poll.
    injected_replayer_.step(injected_frame_events_);
    const bool mouse_driven = injected_replayer_.mouse_driven();
    const platform::InjectedMouseSample& cur = injected_replayer_.mouse();
    // Added after the SDL backend's NewFrame, so these events win over the real cursor position
    // the backend polls each frame while it believes the window is focused.
    if (mouse_driven) {
        // The backend already queued the real cursor position this frame; rewrite every pending
        // position event so no frame (and no trickled event) ever sees the real cursor.
        for (ImGuiInputEvent& e : ImGui::GetCurrentContext()->InputEventsQueue) {
            if (e.Type == ImGuiInputEventType_MousePos) {
                e.MousePos.PosX = cur.x;
                e.MousePos.PosY = cur.y;
            }
        }
        io.AddMousePosEvent(cur.x, cur.y);
    } else if (injected_prev_active_) {
        // Gesture ended: release anything still held so ImGui is never left mid-drag.
        for (int b = 0; b < 3; ++b) {
            if ((injected_prev_buttons_ >> b) & 1u) io.AddMouseButtonEvent(b, false);
        }
        injected_prev_buttons_ = 0;
    }
    injected_prev_active_ = mouse_driven;

    for (const platform::InjectedEvent& ev : injected_frame_events_) {
        if (ev.kind == platform::InjectedEvent::Kind::Mouse) {
            for (int b = 0; b < 3; ++b) { // left, right, middle
                const bool now_down = (ev.mouse.buttons >> b) & 1u;
                const bool was_down = (injected_prev_buttons_ >> b) & 1u;
                if (now_down != was_down) io.AddMouseButtonEvent(b, now_down);
            }
            injected_prev_buttons_ = ev.mouse.buttons;
            if (ev.mouse.wheel_x != 0.0f || ev.mouse.wheel_y != 0.0f) {
                io.AddMouseWheelEvent(ev.mouse.wheel_x, ev.mouse.wheel_y);
            }
        } else if (ev.kind == platform::InjectedEvent::Kind::Text) {
            // Confirmed text (kInjectedTextMessage): one queue entry per code point, in order.
            io.AddInputCharacter(static_cast<unsigned int>(ev.codepoint));
        } else {
            apply_injected_key(ev.key);
        }
    }
}

void EditorApp::apply_injected_key(const platform::InjectedKey& key) {
    ImGuiIO& io = ImGui::GetIO();
    // Running modifier state in event order (a Ctrl tap inside one poll still counts).
    u32 mod_bit = 0;
    if (key.vk == 0x10 || key.vk == 0xA0 || key.vk == 0xA1) mod_bit = platform::kInjectedModShift;
    if (key.vk == 0x11 || key.vk == 0xA2 || key.vk == 0xA3) mod_bit = platform::kInjectedModCtrl;
    if (key.vk == 0x12 || key.vk == 0xA4 || key.vk == 0xA5) mod_bit = platform::kInjectedModAlt;
    if (key.down) injected_applied_mods_ |= mod_bit; else injected_applied_mods_ &= ~mod_bit;
    // io.KeyCtrl etc. derive from the ImGuiMod_* pseudo keys (the SDL backend sends both).
    if (mod_bit == platform::kInjectedModShift) io.AddKeyEvent(ImGuiMod_Shift, (injected_applied_mods_ & mod_bit) != 0);
    if (mod_bit == platform::kInjectedModCtrl) io.AddKeyEvent(ImGuiMod_Ctrl, (injected_applied_mods_ & mod_bit) != 0);
    if (mod_bit == platform::kInjectedModAlt) io.AddKeyEvent(ImGuiMod_Alt, (injected_applied_mods_ & mod_bit) != 0);
    if (const ImGuiKey ik = imgui_key_from_vk(key.vk); ik != ImGuiKey_None) {
        io.AddKeyEvent(ik, key.down);
    }
    // Printable keys also produce text so injected typing works in input fields. Not with
    // Ctrl/Alt held: that is a shortcut (Ctrl+A), not typing.
    const bool printable = (key.vk >= 'A' && key.vk <= 'Z') || (key.vk >= '0' && key.vk <= '9') ||
                           key.vk == 0x20;
    if (key.down && printable && (injected_applied_mods_ & (platform::kInjectedModCtrl | platform::kInjectedModAlt)) == 0) {
        const bool upper = (injected_applied_mods_ & platform::kInjectedModShift) != 0;
        const yr::u32 ch = (key.vk >= 'A' && key.vk <= 'Z')
                               ? static_cast<yr::u32>(key.vk - 'A' + (upper ? 'A' : 'a'))
                               : static_cast<yr::u32>(key.vk);
        io.AddInputCharacter(ch);
    }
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
    apply_injected_input(); // also in headless mode, so it is testable without a window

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
