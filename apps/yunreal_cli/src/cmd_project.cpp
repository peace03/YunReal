#include "cmd_project.hpp"

#include "cmd_project_links.hpp"
#include "cmd_project_templates.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iostream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yr::cli {

// Glaze reflection needs externally named types (not anonymous-namespace).
struct ProjectManifest {
    std::string version = "1.0";
    std::string name;
    std::string engine_root;
    std::string default_scene = "scenes/main.yun.scene.json";
    std::string active_scene = "scenes/main.yun.scene.json"; ///< what Play/Editor open; empty: default_scene
    int width = 1280;
    int height = 720;
    bool rt_gi = false;
    bool rt_gi_half_res = false;
};

struct SyncProjectReport {
    bool ok = true;
    std::string project_dir;
    std::string engine_root;
    std::vector<std::string> updated{};
    std::vector<std::string> skipped{};
};

struct NewProjectReport {
    bool ok = true;
    std::string name;
    std::string project_dir;
    std::string manifest;
    std::string default_scene;
};

namespace {

namespace fs = std::filesystem;

constexpr const char* kSkillDirs[] = {".claude", ".agents"}; ///< <dir>/skills is a junction to the engine
constexpr std::string_view kManifestName = "yunreal.project.json";
constexpr std::string_view kEngineMarker = "shaders/rdg/default_pbr.yun.rdg.json";

[[nodiscard]] std::string to_utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool is_engine_root(const fs::path& dir) {
    std::error_code ec;
    return fs::is_regular_file(dir / std::string(kEngineMarker), ec) && !ec;
}

[[nodiscard]] fs::path find_engine_root() {
    std::vector<fs::path> starts;
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        starts.push_back(fs::path(buf).parent_path());
    }
#endif
    std::error_code ec;
    starts.push_back(fs::current_path(ec));
    for (auto cur : starts) {
        for (int depth = 0; depth < 12 && !cur.empty(); ++depth) {
            if (is_engine_root(cur)) {
                return cur;
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
    }
    return {};
}

[[nodiscard]] bool is_safe_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

[[nodiscard]] bool is_safe_name(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), is_safe_char);
}

[[nodiscard]] std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) {
        s.replace(pos, from.size(), to);
    }
    return s;
}

// Binary mode: no BOM, no CRLF translation.
[[nodiscard]] bool write_file(const fs::path& path, std::string_view content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return ofs.good();
}

int fail(std::string_view msg) {
    std::string esc;
    (void)glz::write_json(msg, esc);
    std::cerr << "Error: " << msg << '\n';
    std::cout << "{\"ok\":false,\"error\":" << esc << "}\n";
    return 1;
}

[[nodiscard]] std::string read_file(const fs::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::string fill(std::string_view text, std::string_view name, std::string_view engine) {
    return replace_all(replace_all(std::string(text), "@NAME@", name), "@ENGINE@", engine);
}

[[nodiscard]] std::string wrapper_bat(std::string_view action, std::string_view ending) {
    return replace_all(std::string(templates::kWrapperBat), "@ACTION@", action) + std::string(ending);
}

struct Bat {
    const char* file;
    const char* action;
    std::string_view ending;
};

constexpr Bat kBats[] = {{"OpenEditor.bat", "editor", templates::kPauseOnError},
                         {"PlayGame.bat", "play", templates::kPauseOnError},
                         {"PackageGame.bat", "package", templates::kPauseAlways}};

/// Files this command wrote: the current wrapper, or the pre-wrapper template with the engine path
/// in `set "ENGINE=..."`. Anything a project wrote itself is left alone.
[[nodiscard]] bool is_generated_bat(const std::string& text) {
    if (text.find(templates::kBatMarker) != std::string::npos) return true;
    return text.find("set \"ENGINE=") != std::string::npos && text.find("-Project \"%PROJ%\"") != std::string::npos &&
           text.find("engine_root") == std::string::npos;
}

/// Adds or replaces mcpServers.yunreal in .mcp.json, keeping other servers. game-assets and
/// opengame-gcd are added only when absent, so a project's own settings survive `project sync`.
[[nodiscard]] bool write_mcp_json(const fs::path& path, const std::string& wrapper_win) {
    glz::generic doc{};
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) {
        const std::string text = read_file(path);
        if (glz::read_json(doc, text) || !doc.is_object()) return false;
    }
    glz::generic server{};
    server["command"] = "cmd";
    server["args"] = glz::generic::array_t{glz::generic("/c"), glz::generic(wrapper_win)};
    doc["mcpServers"]["yunreal"] = server;
    if (!doc["mcpServers"].contains("game-assets")) {
        glz::generic assets{};
        assets["command"] = "uvx";
        assets["args"] = glz::generic::array_t{glz::generic("game-assets==0.65.0")};
        doc["mcpServers"]["game-assets"] = assets;
    }
    if (!doc["mcpServers"].contains("opengame-gcd")) {
        glz::generic gcd{};
        gcd["type"] = "http";
        gcd["url"] = "https://characters.opengame.io/mcp";
        doc["mcpServers"]["opengame-gcd"] = gcd;
    }
    std::string out;
    if (glz::write<glz::opts{.prettify = true}>(doc, out)) return false;
    out.push_back('\n');
    return write_file(path, out);
}

[[nodiscard]] std::string to_windows(std::string path) {
    std::replace(path.begin(), path.end(), '/', '\\');
    return path;
}

/// Points everything that depends on the engine location at `engine_root`: bats, .mcp.json, the
/// .claude/skills and .agents/skills junctions and .gitignore. `report` lists what changed and what was left alone.
[[nodiscard]] bool apply_engine_links(const fs::path& dir, const fs::path& engine_root,
                                      SyncProjectReport& report) {
    std::error_code ec;
    bool ok = true;
    for (const Bat& bat : kBats) {
        const fs::path path = dir / bat.file;
        const std::string wanted = wrapper_bat(bat.action, bat.ending);
        if (fs::exists(path, ec)) {
            const std::string current = read_file(path);
            if (current == wanted) continue;
            if (!is_generated_bat(current)) {
                report.skipped.push_back(std::string(bat.file) + " (not generated by yunreal; left as is)");
                continue;
            }
        }
        ok = write_file(path, wanted) && ok;
        report.updated.emplace_back(bat.file);
    }

    const std::string wrapper = to_windows(to_utf8(engine_root / "scripts" / "yunreal_mcp.bat"));
    if (write_mcp_json(dir / ".mcp.json", wrapper)) {
        report.updated.emplace_back(".mcp.json");
    } else {
        report.skipped.emplace_back(".mcp.json (not a JSON object; left as is)");
    }

    for (const char* agent : kSkillDirs) {
        const fs::path skills = dir / agent / "skills";
        const fs::path target = engine_root / agent / "skills";
        const std::string label = std::string(agent) + "/skills";
        if (is_link(skills)) {
            ok = remove_link(skills) && ok;
        }
        if (fs::exists(skills, ec)) {
            report.skipped.push_back(label + " (a real folder; left as is)");
        } else if (!fs::is_directory(target, ec)) {
            report.skipped.push_back(label + " (the engine has no skills folder)");
        } else {
            fs::create_directories(skills.parent_path(), ec);
            if (create_junction(skills, target)) {
                report.updated.push_back(label);
            } else {
                report.skipped.push_back(label + " (junction could not be created)");
            }
        }
    }

    const fs::path ignore_path = dir / ".gitignore";
    std::string ignore = fs::exists(ignore_path, ec) ? read_file(ignore_path) : std::string{};
    if (ignore.empty()) {
        ok = write_file(ignore_path, templates::kGitignore) && ok;
        report.updated.emplace_back(".gitignore");
    } else {
        bool changed = false;
        for (const char* line : {"dist/", "opengame_gcd/", ".claude/skills", ".agents/skills", ".mcp.json"}) {
            if (("\n" + replace_all(ignore, "\r", "") + "\n").find("\n" + std::string(line) + "\n") ==
                std::string::npos) {
                if (!ignore.ends_with('\n')) ignore.push_back('\n');
                ignore += std::string(line) + "\n";
                changed = true;
            }
        }
        if (changed) {
            ok = write_file(ignore_path, ignore) && ok;
            report.updated.emplace_back(".gitignore");
        }
    }
    return ok;
}

[[nodiscard]] fs::path resolve_engine_root(const std::string& engine_arg) {
    std::error_code ec;
    fs::path root = engine_arg.empty() ? find_engine_root() : fs::path(engine_arg);
    if (root.empty()) return {};
    root = fs::absolute(root, ec).lexically_normal();
    if (!root.has_filename()) root = root.parent_path(); // trailing separator
    return is_engine_root(root) ? root : fs::path{};
}

template <typename T>
int print_report(const T& report) {
    std::string out;
    (void)glz::write_json(report, out);
    std::cout << out << '\n';
    return 0;
}

int new_project(const fs::path& dir, const std::string& name_arg, const std::string& engine_arg) {
    std::error_code ec;
    const fs::path manifest_path = dir / std::string(kManifestName);
    if (fs::exists(manifest_path, ec)) {
        return fail("project already exists (refusing to overwrite): " + to_utf8(manifest_path));
    }
    if (fs::is_directory(dir, ec) && !fs::is_empty(dir, ec)) {
        return fail("target directory is not empty: " + to_utf8(dir));
    }

    std::string name = name_arg;
    if (name_arg.empty()) {
        for (const char c : to_utf8(dir.filename())) {
            if (is_safe_char(c)) {
                name.push_back(c);
            }
        }
        if (name.empty()) {
            name = "YunRealGame";
        }
    } else if (!is_safe_name(name)) {
        return fail("--name must match [A-Za-z0-9_-]+: " + name);
    }

    const fs::path engine_root = resolve_engine_root(engine_arg);
    if (engine_root.empty()) {
        return fail("engine root not found (missing " + std::string(kEngineMarker) +
                    "); pass --engine-root <path>.");
    }
    const std::string engine_utf8 = to_utf8(engine_root);

    ProjectManifest manifest{.name = name, .engine_root = engine_utf8};
    std::string manifest_json;
    if (glz::write<glz::opts{.prettify = true}>(manifest, manifest_json)) {
        return fail("failed to serialize manifest.");
    }
    manifest_json.push_back('\n');

    bool ok = write_file(manifest_path, manifest_json) &&
              write_file(dir / "scenes/main.yun.scene.json", templates::kSceneJson) &&
              write_file(dir / "art/materials/ground.yun.mat.json", templates::kGroundMat) &&
              write_file(dir / "art/materials/hero.yun.mat.json", templates::kHeroMat) &&
              write_file(dir / "scripts/main.ts", templates::kMainTs) &&
              write_file(dir / "scripts/play.luau", fill(templates::kPlayLuau, name, engine_utf8)) &&
              write_file(dir / "scripts/play.strings.json", fill(templates::kPlayStrings, name, engine_utf8)) &&
              write_file(dir / "tsconfig.json", fill(templates::kTsconfig, name, engine_utf8)) &&
              write_file(dir / "AGENTS.md", fill(templates::kAgentsMd, name, engine_utf8)) &&
              write_file(dir / "CLAUDE.md", "@AGENTS.md\n");
    for (const templates::ProjectFile& file : templates::kDocFiles) {
        ok = ok && write_file(dir / file.path, fill(file.text, name, engine_utf8));
    }
    SyncProjectReport links{};
    ok = ok && apply_engine_links(dir, engine_root, links);
    if (!ok) {
        return fail("failed to write project files under " + to_utf8(dir));
    }
    for (const std::string& skipped : links.skipped) std::cerr << "Warning: skipped " << skipped << '\n';
    if (!fs::is_regular_file(engine_root / "sdk/ts/node_modules/@esbuild/win32-x64/esbuild.exe", ec)) {
        std::cerr << "Warning: sdk/ts/node_modules is missing, TypeScript gameplay (scripts/main.ts) will not run. "
                     "Run once: npm ci --prefix \""
                  << to_utf8(engine_root / "sdk/ts") << "\"\n";
    }

    return print_report(NewProjectReport{.name = name,
                                         .project_dir = to_utf8(dir),
                                         .manifest = to_utf8(manifest_path),
                                         .default_scene = manifest.default_scene});
}

/// Reconnects an existing project (moved engine, or made with the older template).
int sync_project(const fs::path& dir, const std::string& engine_arg) {
    std::error_code ec;
    const fs::path manifest_path = dir / std::string(kManifestName);
    std::string manifest = read_file(manifest_path);
    glz::generic doc{};
    if (manifest.empty() || glz::read_json(doc, manifest) || !doc.is_object() || !doc.contains("engine_root") ||
        !doc["engine_root"].is_string()) {
        return fail("no yunreal.project.json with engine_root: " + to_utf8(manifest_path));
    }
    const std::string old_root = doc["engine_root"].get<std::string>();
    if (old_root == ".") {
        return fail("this is a packaged game, not a project: " + to_utf8(dir));
    }
    const fs::path engine_root = resolve_engine_root(engine_arg);
    if (engine_root.empty()) {
        return fail("not a YunReal engine root; pass --engine-root <path>.");
    }
    const std::string new_root = to_utf8(engine_root);
    SyncProjectReport report{.project_dir = to_utf8(dir), .engine_root = new_root};

    bool ok = true;
    if (old_root != new_root && !old_root.empty()) {
        std::string old_json, new_json;
        (void)glz::write_json(old_root, old_json);
        (void)glz::write_json(new_root, new_json);
        // Manifest: only the engine_root string. Other files: both slash styles of the old path.
        manifest = replace_all(manifest, old_json, new_json);
        ok = write_file(manifest_path, manifest);
        report.updated.emplace_back(kManifestName);
        for (const char* rel : {"tsconfig.json", "AGENTS.md"}) {
            const std::string text = read_file(dir / rel);
            const std::string next =
                replace_all(replace_all(text, old_root, new_root), to_windows(old_root), to_windows(new_root));
            if (next != text) {
                ok = write_file(dir / rel, next) && ok;
                report.updated.emplace_back(rel);
            }
        }
    }
    if (!apply_engine_links(dir, engine_root, report) || !ok) {
        return fail("failed to update project files under " + to_utf8(dir));
    }
    return print_report(report);
}

} // namespace

int handle_project(std::span<std::string_view> args) {
    constexpr std::string_view kUsage =
        "usage: yunreal_cli project new <dir> [--name <name>] [--engine-root <path>]\n"
        "       yunreal_cli project sync <dir> [--engine-root <path>]\n"
        "       yunreal_cli project unlink <dir>";
    if (args.empty() || (args[0] != "new" && args[0] != "sync" && args[0] != "unlink")) {
        return fail(kUsage);
    }
    const std::string_view command = args[0];
    std::string dir_arg;
    std::string name_arg;
    std::string engine_arg;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = args[i];
        if ((a == "--name" && command == "new") || (a == "--engine-root" && command != "unlink")) {
            if (i + 1 >= args.size()) {
                return fail(std::string(a) + " requires a value.");
            }
            (a == "--name" ? name_arg : engine_arg) = std::string(args[++i]);
        } else if (!a.starts_with("--") && dir_arg.empty()) {
            dir_arg = std::string(a);
        } else {
            return fail("unknown argument for project " + std::string(command) + ": " + std::string(a));
        }
    }
    if (dir_arg.empty()) {
        return fail(kUsage);
    }

    std::error_code ec;
    // The process code page is UTF-8 (cmake/yr_utf8.manifest), so argv converts with the narrow path constructor.
    fs::path dir = fs::absolute(fs::path(dir_arg), ec).lexically_normal();
    if (ec) {
        return fail("cannot resolve project directory: " + dir_arg);
    }
    if (!dir.has_filename()) dir = dir.parent_path();
    if (command == "new") return new_project(dir, name_arg, engine_arg);
    if (command == "sync") return sync_project(dir, engine_arg);
    for (const char* agent : kSkillDirs) {
        const fs::path skills = dir / agent / "skills";
        if (is_link(skills) && !remove_link(skills)) {
            return fail("cannot remove the link " + to_utf8(skills));
        }
    }
    SyncProjectReport report{.project_dir = to_utf8(dir)};
    return print_report(report);
}

} // namespace yr::cli
