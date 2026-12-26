#include "yunreal/core/log.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/platform/window.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace {

struct CliOptions {
    bool show_help = false;
    bool headless = false;
    yr::u32 frames = 3;
    yr::u32 width = 1280;
    yr::u32 height = 720;
    std::string scene_path = "samples/03_vertical_slice/scenes/arena.yun.scene.json";
    std::string out_dir;
    bool bg_input = false;
    bool update_check = false; // headless only: windowed runs check unless no_update_check
    bool no_update_check = false;
    std::string update_result;
    yr::runtime::DebugView split = yr::runtime::DebugView::Off;
    yr::u32 split_percent = 50;
    std::string split_html;
};

void print_usage() {
    std::cout << "yunreal_editor - YunReal Engine Collaborative Live-Sync Editor (Phase 4)\n\n"
              << "Usage: yunreal_editor [options]\n\n"
              << "Options:\n"
              << "  --scene <path>     Open a .yun.scene.json file on startup\n"
              << "                     (default: samples/03_vertical_slice/scenes/arena.yun.scene.json)\n"
              << "  --headless         Run without opening a window (offscreen Vulkan)\n"
              << "  --frames <N>       Number of frames to render in headless mode (default: 3)\n"
              << "  --width <W>        Viewport/window width in pixels (default: 1280)\n"
              << "  --height <H>       Viewport/window height in pixels (default: 720)\n"
              << "  --out <dir>        Output directory for headless editor_frame.png capture\n"
              << "  --split <clay|wireframe>  Start with the split view on (left side of the viewport)\n"
              << "  --split-pos <0..100>      Divider position in percent (default: 50)\n"
              << "  --split-html <file>       Headless: write the comparison page (needs --split)\n"
              << "  --bg-input         Accept input posted by scripts/bg_input.ps1\n"
              << "  --no-update-check  Do not look for engine updates (same as YUNREAL_NO_UPDATE_CHECK=1)\n"
              << "  --update-check     Look for engine updates in headless mode too\n"
              << "  --update-result <file>  Show the result written by scripts/update_engine.ps1\n"
              << "  --help, -h         Show this help message\n";
}

[[nodiscard]] bool parse_u32(std::string_view text, yr::u32& out) {
    if (text.empty()) {
        return false;
    }
    // from_chars rejects signs ("-1" would wrap with strtoul) and reports u32 overflow.
    yr::u32 val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    if (ec != std::errc{} || ptr != text.data() + text.size() || val == 0u) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] bool parse_cli(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            opts.show_help = true;
            return true;
        }
        if (arg == "--bg-input") {
            opts.bg_input = true;
            continue;
        }
        if (arg == "--no-update-check") {
            opts.no_update_check = true;
            continue;
        }
        if (arg == "--update-check") {
            opts.update_check = true;
            continue;
        }
        if (arg == "--headless") {
            opts.headless = true;
            continue;
        }
        auto next_val = [&](std::string_view flag) -> std::string_view {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << flag << "\n";
                return {};
            }
            return argv[++i];
        };
        if (arg == "--scene") {
            const auto v = next_val(arg);
            if (v.empty()) return false;
            opts.scene_path = std::string(v);
        } else if (arg == "--frames") {
            const auto v = next_val(arg);
            if (!parse_u32(v, opts.frames)) {
                std::cerr << "Invalid --frames value: " << v << "\n";
                return false;
            }
        } else if (arg == "--width") {
            const auto v = next_val(arg);
            if (!parse_u32(v, opts.width)) {
                std::cerr << "Invalid --width value: " << v << "\n";
                return false;
            }
        } else if (arg == "--height") {
            const auto v = next_val(arg);
            if (!parse_u32(v, opts.height)) {
                std::cerr << "Invalid --height value: " << v << "\n";
                return false;
            }
        } else if (arg == "--out") {
            const auto v = next_val(arg);
            if (v.empty()) return false;
            opts.out_dir = std::string(v);
        } else if (arg == "--split") {
            const auto v = next_val(arg);
            if (v != "clay" && v != "wireframe") {
                std::cerr << "Invalid --split value: " << v << "\n";
                return false;
            }
            opts.split = v == "clay" ? yr::runtime::DebugView::Clay : yr::runtime::DebugView::Wireframe;
        } else if (arg == "--split-pos") {
            const auto v = next_val(arg);
            const bool zero = v == "0";
            if ((!zero && !parse_u32(v, opts.split_percent)) || opts.split_percent > 100u) {
                std::cerr << "Invalid --split-pos value: " << v << "\n";
                return false;
            }
            if (zero) opts.split_percent = 0;
        } else if (arg == "--split-html") {
            const auto v = next_val(arg);
            if (v.empty()) return false;
            opts.split_html = std::string(v);
        } else if (arg == "--update-result") {
            const auto v = next_val(arg);
            if (v.empty()) return false;
            opts.update_result = std::string(v);
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool update_check_disabled(const CliOptions& opts) {
    const char* env = std::getenv("YUNREAL_NO_UPDATE_CHECK");
    return opts.no_update_check || (env != nullptr && std::string_view(env) == "1");
}

int run_headless(const CliOptions& opts) {
    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = true;
    cfg.width = opts.width;
    cfg.height = opts.height;
    cfg.initial_scene = std::filesystem::path(opts.scene_path);
    cfg.check_updates = opts.update_check && !update_check_disabled(opts);
    cfg.update_report = std::filesystem::path(opts.update_result);

    if (auto init_res = editor.initialize(cfg); !init_res) {
        yr::log_error("Failed to initialize headless editor: " + init_res.error().message);
        return 1;
    }

    editor.runtime().set_debug_view(opts.split);
    editor.set_split_position(static_cast<yr::f32>(opts.split_percent) / 100.0f);

    while (editor.update_check_running()) { // bounded by the fetch timeout
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (yr::u32 f = 0; f < opts.frames; ++f) {
        auto frame_res = editor.tick_and_render_frame();
        if (!frame_res) {
            yr::log_error("Headless frame failed: " + frame_res.error().message);
            editor.shutdown();
            return 1;
        }
    }

    if (!opts.out_dir.empty()) {
        const auto png_path = std::filesystem::path(opts.out_dir) / "editor_frame.png";
        if (auto exp = editor.export_composite_png(png_path); !exp) {
            yr::log_error("Failed to write editor_frame.png: " + exp.error().message);
            editor.shutdown();
            return 1;
        }
        yr::log_info("Exported headless editor frame: " + png_path.string());
    }

    if (!opts.split_html.empty()) {
        if (auto page = editor.export_split_compare(std::filesystem::path(opts.split_html)); !page) {
            yr::log_error("Failed to write the comparison page: " + page.error().message);
            editor.shutdown();
            return 1;
        }
        yr::log_info("Exported comparison page: " + opts.split_html);
    }

    const auto& m = editor.last_metrics();
    yr::log_info("Headless editor completed " + std::to_string(m.frame_index) +
                 " frames (ImGui verts=" + std::to_string(m.imgui_vertices) +
                 ", draws=" + std::to_string(m.imgui_draw_calls) +
                 ", validation_errors=" + std::to_string(m.validation_errors) + ").");

    editor.shutdown();
    return 0;
}

int run_windowed(const CliOptions& opts) {
    auto win_res = yr::platform::create_window({
        .title = "YunReal Engine Editor (Phase 4)",
        .width = opts.width,
        .height = opts.height,
        .headless = false,
        .resizable = true,
        .hidpi = true,
        .accept_injected_input = opts.bg_input,
    });
    if (!win_res) {
        yr::log_error("Failed to create SDL3 window: " + win_res.error().message);
        return 1;
    }
    auto window = std::move(*win_res);
    const auto fb0 = window->framebuffer_size();

    yr::editor::EditorApp editor;
    yr::editor::EditorConfig cfg{};
    cfg.headless = false;
    cfg.width = fb0.x > 0 ? fb0.x : opts.width;
    cfg.height = fb0.y > 0 ? fb0.y : opts.height;
    cfg.initial_scene = std::filesystem::path(opts.scene_path);
    cfg.window = window.get();
    cfg.check_updates = !update_check_disabled(opts);
    cfg.update_report = std::filesystem::path(opts.update_result);

    if (auto init_res = editor.initialize(cfg); !init_res) {
        yr::log_error("Failed to initialize windowed editor: " + init_res.error().message);
        return 1;
    }

    editor.runtime().set_debug_view(opts.split);
    editor.set_split_position(static_cast<yr::f32>(opts.split_percent) / 100.0f);

    auto* sdl_win = static_cast<SDL_Window*>(window->native_handle());
    const SDL_WindowID my_win_id = sdl_win ? SDL_GetWindowID(sdl_win) : 0;
    bool running = true;
    int exit_code = 0; // a failed frame must not look like the user closing the window
    auto last_time = std::chrono::steady_clock::now();

    while (running) {
        SDL_Event ev{};
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                       ev.window.windowID == my_win_id) {
                running = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE &&
                       !ImGui::GetIO().WantCaptureKeyboard) {
                running = false;
            }
        }
        if (!running) {
            break;
        }
        yr::platform::InjectedInput injected;
        window->poll_injected_input(injected);
        editor.set_injected_input(std::move(injected));

        const auto fb = window->framebuffer_size();
        if (fb.x == 0 || fb.y == 0) {
            SDL_Delay(16);
            last_time = std::chrono::steady_clock::now(); // restore must not see the minimized time as dt
            continue;
        }
        if (fb.x != editor.config().width || fb.y != editor.config().height) {
            if (auto r = editor.resize(fb.x, fb.y); !r) {
                yr::log_warn("Editor resize warning: " + r.error().message);
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const yr::f32 dt = std::chrono::duration<yr::f32>(now - last_time).count();
        last_time = now;

        yr::rhi::IRhiDevice* device = editor.runtime().rhi_device();
        if (!device) {
            exit_code = 1;
            break;
        }
        auto swap_tex = device->begin_swapchain_frame();
        if (!swap_tex) {
            yr::log_warn("Swapchain acquire skipped: " + swap_tex.error().message);
            continue;
        }

        if (auto frame_res = editor.tick_and_render_frame(
                *swap_tex, device->swapchain_format(), dt);
            !frame_res) {
            yr::log_error("Windowed editor frame failed: " + frame_res.error().message);
            (void)device->present_swapchain();
            exit_code = 1;
            break;
        }

        if (auto pres = device->present_swapchain(); !pres) {
            yr::log_warn("Swapchain present warning: " + pres.error().message);
        }
        if (editor.exit_requested()) { // scripts/update_engine.ps1 waits for this process
            running = false;
        }
    }

    // Destroy RHI/swapchain before SDL3 window is torn down.
    editor.shutdown();
    window.reset();
    return exit_code;
}

} // namespace

int main(int argc, char** argv) {
    yr::init_logging("yunreal_editor", yr::LogLevel::Info);

    CliOptions opts{};
    if (!parse_cli(argc, argv, opts)) {
        print_usage();
        return 1;
    }
    if (opts.show_help) {
        print_usage();
        return 0;
    }

    return opts.headless ? run_headless(opts) : run_windowed(opts);
}
