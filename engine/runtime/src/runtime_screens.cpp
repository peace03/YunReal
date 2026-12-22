// Item 195 (Phase C2): runtime glue of diegetic RTT screens (render::DiegeticScreens). Every frame
// the DiegeticScreen components are formatted into cell grids (live {Entity.field} templates at
// refresh_hz, a blinking cursor); only screens whose grid changed are redrawn on the GPU. Materials
// reach the screen texture through the texture path "rtt://<name>". Scenes without a
// DiegeticScreen create nothing (no atlas, texture or pass).

#include "runtime_internal.hpp"

#include "yunreal/asset/msdf_font.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/physics_interact/machine_world.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <mutex>

namespace yr::runtime {

namespace {

[[nodiscard]] std::vector<u8> read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<u8>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

[[nodiscard]] u64 fnv(u64 h, const void* data, usize n) {
    const auto* b = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

[[nodiscard]] std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

/// "{Entity.field[:arg]}" -> text. Fields: value, done, state, open (percent), bar (progress bar of
/// arg cells: valve turns / target, door / drawer open fraction).
[[nodiscard]] std::string expand_field(const flecs::world& w, std::string_view expr) {
    const auto dot = expr.rfind('.');
    if (dot == std::string_view::npos) return std::string("{") + std::string(expr) + "}";
    std::string_view field = expr.substr(dot + 1);
    std::string_view arg;
    if (const auto colon = field.find(':'); colon != std::string_view::npos) {
        arg = field.substr(colon + 1);
        field = field.substr(0, colon);
    }
    const flecs::entity e = physics_interact::find_scene_entity(w, expr.substr(0, dot));
    if (!e.is_valid()) return "??";
    f32 fraction = 0.0f;
    if (const auto* it = e.try_get<ecs::Interactable>()) {
        if (field == "value") return std::format("{:.2f}", it->value);
        if (field == "done") return it->done ? "OK" : "--";
        fraction = it->kind == "valve" ? it->value / (std::max)(it->target_turns, 1e-3f)
                   : it->kind == "door" ? it->value / (std::max)(it->limit_max, 1e-3f)
                   : it->kind == "drawer" ? it->value / (std::max)(it->limit_max, 1e-3f)
                                          : (it->done ? 1.0f : 0.0f);
    }
    if (const auto* pd = e.try_get<ecs::PressureDoor>()) {
        if (field == "state") return upper(pd->state);
        fraction = pd->open_fraction;
    }
    // Item 196: stalker state / awareness and director phase / tension on in-world screens.
    if (const auto* sk = e.try_get<ecs::AiStalker>()) {
        if (field == "state") return upper(sk->state);
        fraction = sk->awareness;
    }
    if (const auto* dir = e.try_get<ecs::AiDirector>()) {
        if (field == "state") return upper(dir->phase);
        fraction = dir->tension;
    }
    fraction = std::clamp(std::abs(fraction), 0.0f, 1.0f);
    if (field == "open") return std::format("{:3d}%", static_cast<int>(std::lround(fraction * 100.0f)));
    if (field == "bar") {
        int n = 10;
        if (!arg.empty()) n = std::clamp(std::atoi(std::string(arg).c_str()), 1, 64);
        const int lit = static_cast<int>(std::lround(fraction * static_cast<f32>(n)));
        std::string s;
        for (int i = 0; i < n; ++i) s += i < lit ? "\xE2\x96\x88" : "\xE2\x96\x91"; // U+2588 / U+2591
        return s;
    }
    return "??";
}

[[nodiscard]] std::string expand_line(const flecs::world& w, const std::string& line) {
    std::string out;
    for (usize i = 0; i < line.size();) {
        if (line[i] == '{') {
            if (const auto close = line.find('}', i); close != std::string::npos) {
                out += expand_field(w, std::string_view(line).substr(i + 1, close - i - 1));
                i = close + 1;
                continue;
            }
        }
        out += line[i++];
    }
    return out;
}

} // namespace

/// ~2 s of CPU work per font, so one build serves every screen / forensic overlay of the process and a
/// level transition can do it on its worker (item 236). Keyed by file and write time.
Result<std::shared_ptr<const asset::MsdfAtlas>> detail::terminal_font_atlas(const std::filesystem::path& custom) {
    std::vector<u8> ttf;
    std::filesystem::path file = custom;
    if (!custom.empty()) ttf = read_file(custom);
    // System monospace fonts are read at runtime only (never redistributed).
    for (const char* f : {"C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/cour.ttf", "C:/Windows/Fonts/lucon.ttf",
                          "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"}) {
        if (!ttf.empty()) break;
        file = f;
        ttf = read_file(file);
    }
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec).time_since_epoch().count();
    static std::mutex mutex; // held while building: a second caller waits for the same atlas
    static std::map<std::filesystem::path, std::pair<i64, std::shared_ptr<const asset::MsdfAtlas>>> cache;
    const std::scoped_lock lock(mutex);
    if (const auto it = cache.find(file); it != cache.end() && it->second.first == static_cast<i64>(stamp)) {
        return it->second.second;
    }
    auto atlas = asset::build_msdf_atlas(ttf, asset::msdf_terminal_charset(), {});
    if (!atlas) return std::unexpected(atlas.error());
    auto shared = std::make_shared<const asset::MsdfAtlas>(std::move(*atlas));
    cache.insert_or_assign(file, std::pair{static_cast<i64>(stamp), shared});
    return shared;
}

std::filesystem::path detail::screen_font_file(const std::filesystem::path& scene_dir, const std::string& font) {
    if (font.empty()) return {};
    auto p = resolve_scene_asset_path(scene_dir, font);
    return p.empty() ? path_from_utf8(font) : p;
}

rhi::TextureHandle EngineRuntime::Impl::rtt_texture(std::string_view name) const {
    return screens.texture(std::string(name));
}

void EngineRuntime::Impl::update_diegetic_screens() {
    screen_frames.clear();
    const flecs::world& w = world.raw();
    if (w.count<ecs::DiegeticScreen>() == 0) {
        if (screens.initialized() && device) {
            screens.destroy(*device);
            screen_states.clear();
        }
        return;
    }
    if (!device || screens_failed) return;
    if (!screens.initialized()) {
        std::string font_path;
        w.each([&](const ecs::DiegeticScreen& s) {
            if (font_path.empty() && !s.font.empty()) font_path = s.font;
        });
        auto atlas = detail::terminal_font_atlas(detail::screen_font_file(active_scene_dir, font_path));
        if (!atlas) {
            log_warn("DiegeticScreen: no usable monospace font (" + atlas.error().message + "); screens disabled");
            screens_failed = true;
            return;
        }
        if (auto r = screens.initialize(*device, **atlas); !r) {
            log_warn("DiegeticScreen: " + r.error().message + "; screens disabled");
            screens_failed = true;
            return;
        }
    }
    const asset::MsdfAtlas& atlas = screens.atlas();
    std::vector<std::string> alive;
    const f32 now = sim_time_seconds;
    w.each([&](flecs::entity e, const ecs::DiegeticScreen& s) {
        if (!s.enabled) return;
        const std::string name = !s.name.empty() ? s.name : std::string(e.name().c_str());
        if (name.empty()) return;
        alive.push_back(name);
        auto tex = screens.ensure_screen(*device, name, s.width, s.height);
        if (!tex) return;
        ScreenState& st = screen_states[name];
        const u32 cols = std::clamp(s.columns, 1u, 128u);
        const u32 rows = std::clamp(s.rows, 1u, 64u);
        const f32 period = s.refresh_hz > 0.0f ? 1.0f / s.refresh_hz : 0.0f;
        if (st.cells.size() != usize{cols} * rows || now - st.last_eval >= period || now < st.last_eval) {
            st.last_eval = now;
            st.cells.assign(usize{cols} * rows, 0u);
            st.cursor_cell = -1;
            for (usize r = 0; r < s.lines.size() && r < rows; ++r) {
                std::string line = s.lines[r];
                u32 style = 0;
                if (!line.empty() && (line[0] == '#' || line[0] == '!' || line[0] == '=')) {
                    style = line[0] == '#' ? 1u : (line[0] == '!' ? 2u : 3u);
                    line.erase(0, 1);
                }
                const auto cps = asset::utf8_to_codepoints(expand_line(w, line));
                usize c = 0;
                for (; c < cps.size() && c < cols; ++c) {
                    const i32 g = asset::msdf_glyph_index(atlas, cps[c]);
                    st.cells[r * cols + c] = (g >= 0 && cps[c] != U' ' ? static_cast<u32>(g + 1) : 0u) | (style << 16);
                }
                if (style == 3u) { // inverse bar spans the whole row
                    for (; c < cols; ++c) st.cells[r * cols + c] = 3u << 16;
                }
                if (s.cursor) st.cursor_cell = static_cast<i32>(r * cols + (std::min)(c, usize{cols - 1}));
            }
        }
        const bool blink_on = s.cursor && std::fmod(now, 1.0f) < 0.5f;
        render::DiegeticScreenFrame f{.name = name, .width = s.width, .height = s.height, .columns = cols, .rows = rows,
                                      .cells = st.cells, .text_color = s.text_color, .accent_color = s.accent_color,
                                      .alert_color = s.alert_color, .background = s.background,
                                      .brightness = s.brightness, .scanlines = s.scanlines, .vignette = s.vignette,
                                      .cursor_cell = blink_on ? st.cursor_cell : -1,
                                      .time_seconds = std::floor(now * 4.0f) / 4.0f};
        u64 h = 0xcbf29ce484222325ull;
        h = fnv(h, f.cells.data(), f.cells.size() * sizeof(u32));
        for (const auto* c : {&f.text_color, &f.accent_color, &f.alert_color, &f.background}) h = fnv(h, c->data(), 12);
        for (const f32 v : {f.brightness, f.scanlines, f.vignette, f.time_seconds}) h = fnv(h, &v, 4);
        h = fnv(h, &f.cursor_cell, 4);
        h = fnv(h, &tex->index, sizeof(tex->index));
        if (h != st.hash) {
            st.hash = h;
            screen_frames.push_back(std::move(f));
        }
    });
    screens.retain(*device, alive);
    std::erase_if(screen_states, [&](const auto& kv) { return std::ranges::find(alive, kv.first) == alive.end(); });
}

} // namespace yr::runtime
