#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::player {

struct PlayerOptions {
    bool show_help = false;
    bool headless = false;
    bool mcp_mode = false;
    bool enable_validation = true;
    bool enable_rt_gi = false; ///< hardware RT shadows/reflections/GI composited into the frame
    bool force_no_rt = false;       ///< Phase G4-c: run as on a GPU without the RT extensions
    bool allow_emulated_rt = false; ///< use ray query even where the driver emulates it
    /// --quality: auto (default) = the saved setting, else the adapter's tier when windowed and High
    /// when headless / MCP.
    std::string quality;
    f32 render_scale = 0.0f; ///< --render-scale, 0 = the preset's
    f32 dynamic_res_ms = 0.0f; ///< --dynamic-res, 0 = automatic, < 0 = off
    bool rt_gi_half_res = false; ///< trace RT-GI at half resolution (implies enable_rt_gi)
    std::string play_script;    ///< item 234: --play <.luau>, empty = off (no change to the run)
    std::string input_bindings; ///< --input-bindings <.json> user rebinding over the script defaults
    std::string virtual_pad;    ///< --virtual-pad <.txt> QA driver over an SDL virtual gamepad
    u32 hot_reload_ms = 0; ///< --hot-reload <debounce ms>: live reload of assets, 0 = off
    bool bg_input = false; ///< accept PostMessage-injected input (scripts/bg_input.ps1)
    /// Phase B2: render the scene off-screen at the end of the loading screen (lazy builds and
    /// pipelines before the first gameplay frame). --no-prewarm restores the old first frame.
    bool prewarm = true;
    bool compute_prewarm = false; ///< item 236: compute / RT pipeline journal, replayed while a level loads
    bool interpolate = false; ///< item 194: render dynamic bodies / characters between fixed steps
    bool frontend_ui = false; ///< item 235 (G1-b): enable RmlUi 6.3 GameFlow frontend (default off)
    bool edit_overlay = false; ///< Phase G2-a: start with the in-game edit/debug overlay enabled (F1 toggles; default off)
    std::string scene_path = "samples/03_vertical_slice/scenes/arena.yun.scene.json";
    std::string out_dir;
    std::string project_dir;  ///< --project / auto-detected yunreal.project.json folder (UTF-8)
    std::string engine_root;  ///< manifest engine_root resolved against project_dir (UTF-8)
    std::string project_name; ///< manifest name (validated); keys the per-user save/settings dir
    std::vector<std::string> aovs = {"lit"};
    u32 frames = 10;
    u32 width = 1280;
    u32 height = 720;
    bool width_from_cli = false;  ///< --width given: beats the video.width setting
    bool height_from_cli = false; ///< --height given: beats the video.height setting
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
};

void print_player_usage();

[[nodiscard]] Result<PlayerOptions> parse_player_options(int argc, char** argv);

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8);
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);

[[nodiscard]] std::filesystem::path resolve_repo_or_existing_path(std::string_view raw_path);
[[nodiscard]] std::filesystem::path discover_ts_sdk_dir();

} // namespace yr::player
