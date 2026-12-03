#include "script_internal.hpp"

#include <algorithm>
#include <cctype>
#include <glaze/glaze.hpp>
#include <map>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace yr::script::detail {

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string normalize_path_key(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path norm = std::filesystem::weakly_canonical(path, ec);
    if (ec || norm.empty()) {
        norm = path.lexically_normal();
    }
    std::string key = path_to_utf8(norm);
#ifdef _WIN32
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
        return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
    });
#endif
    return key;
}

// Glaze reflection needs external linkage, so this stays out of the anonymous namespace.
struct EsbuildMetafile {
    std::map<std::string, glz::raw_json> inputs;
};

namespace {

[[nodiscard]] bool is_script_source(std::string_view p) {
    return p.ends_with(".ts") || p.ends_with(".tsx") || p.ends_with(".js");
}

} // namespace

std::optional<std::vector<std::string>> parse_esbuild_metafile_deps(std::string_view metafile_json,
                                                     const std::filesystem::path& working_dir,
                                                     const std::filesystem::path& entry) {
    EsbuildMetafile meta;
    if (metafile_json.empty() ||
        glz::read<glz::opts{.error_on_unknown_keys = false}>(meta, metafile_json)) {
        return std::nullopt;
    }
    const std::string entry_key = normalize_path_key(entry);
    std::vector<std::string> deps;
    for (const auto& [input, _] : meta.inputs) {
        // Non-file namespaces look like "ns:path"; a drive letter ("C:") is a real path.
        const std::size_t colon = input.find(':');
        if (input.starts_with('<') || input.find("node_modules") != std::string::npos ||
            (colon != std::string::npos && colon != 1) || !is_script_source(input)) {
            continue;
        }
        const std::filesystem::path abs = (working_dir / path_from_utf8(input)).lexically_normal();
        if (normalize_path_key(abs) != entry_key) {
            deps.push_back(path_to_utf8(abs));
        }
    }
    return deps;
}

namespace {

[[nodiscard]] bool is_valid_sdk_dir(const std::filesystem::path& dir) {
    if (dir.empty()) {
        return false;
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild.cmd", ec) &&
        !ec) {
        return true;
    }
    if (std::filesystem::is_regular_file(
            dir / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe", ec) &&
        !ec) {
        return true;
    }
    return std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild", ec) && !ec;
}

[[nodiscard]] std::filesystem::path search_sdk_upward(std::filesystem::path start) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(start, ec) && !ec) {
        start = start.parent_path();
    }
    for (int depth = 0; depth < 12 && !start.empty(); ++depth) {
        if (is_valid_sdk_dir(start)) {
            return start;
        }
        const auto candidate = start / "sdk" / "ts";
        if (is_valid_sdk_dir(candidate)) {
            return candidate;
        }
        const auto parent = start.parent_path();
        if (parent == start) {
            break;
        }
        start = parent;
    }
    return {};
}

#ifdef _WIN32
[[nodiscard]] std::filesystem::path get_executable_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    while (len == buf.size()) {
        buf.resize(buf.size() * 2);
        len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    }
    if (len == 0) {
        return {};
    }
    buf.resize(len);
    return std::filesystem::path(buf).parent_path();
}
#endif

[[nodiscard]] bool parse_loc_suffix(std::string_view token,
                                    std::string& out_file,
                                    u32& out_line,
                                    u32& out_col) {
    while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front()))) {
        token.remove_prefix(1);
    }
    while (!token.empty() &&
           (std::isspace(static_cast<unsigned char>(token.back())) || token.back() == ':')) {
        token.remove_suffix(1);
    }
    const std::size_t last_colon = token.rfind(':');
    if (last_colon == std::string_view::npos || last_colon == 0) {
        return false;
    }
    const std::size_t prev_colon = token.rfind(':', last_colon - 1);
    if (prev_colon == std::string_view::npos || prev_colon == 0) {
        return false;
    }
    const std::string_view line_sv = token.substr(prev_colon + 1, last_colon - prev_colon - 1);
    const std::string_view col_sv = token.substr(last_colon + 1);
    auto is_digits = [](std::string_view sv) {
        return !sv.empty() && std::all_of(sv.begin(), sv.end(), [](unsigned char c) {
                   return std::isdigit(c) != 0;
               });
    };
    if (!is_digits(line_sv) || !is_digits(col_sv)) {
        return false;
    }
    out_file = std::string(token.substr(0, prev_colon));
    out_line = static_cast<u32>(std::stoul(std::string(line_sv)));
    out_col = static_cast<u32>(std::stoul(std::string(col_sv)));
    return true;
}

} // namespace

std::filesystem::path resolve_sdk_dir(const std::filesystem::path& configured,
                                      const std::filesystem::path& hint_entry) {
    if (is_valid_sdk_dir(configured)) {
        return configured;
    }
    if (!configured.empty()) {
        if (auto found = search_sdk_upward(configured); !found.empty()) {
            return found;
        }
    }
    if (auto found = search_sdk_upward(std::filesystem::current_path()); !found.empty()) {
        return found;
    }
#ifdef _WIN32
    if (auto found = search_sdk_upward(get_executable_dir()); !found.empty()) {
        return found;
    }
#endif
    if (!hint_entry.empty()) {
        if (auto found = search_sdk_upward(hint_entry); !found.empty()) {
            return found;
        }
    }
    return {};
}

std::vector<ScriptDiagnostic> parse_esbuild_stderr(std::string_view stderr_text,
                                                   std::string_view fallback_file) {
    std::vector<ScriptDiagnostic> diagnostics;
    std::istringstream iss{std::string(stderr_text)};
    std::string line;
    ScriptDiagnostic* current = nullptr;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::size_t err_tag = line.find("[ERROR]");
        if (err_tag != std::string::npos) {
            std::string msg = line.substr(err_tag + 7);
            while (!msg.empty() && msg.front() == ' ') {
                msg.erase(msg.begin());
            }
            diagnostics.push_back(ScriptDiagnostic{
                .file = std::string(fallback_file),
                .line = 0,
                .column = 0,
                .message = std::move(msg),
                .is_error = true,
            });
            current = &diagnostics.back();
            continue;
        }
        const std::size_t warn_tag = line.find("[WARNING]");
        if (warn_tag != std::string::npos) {
            std::string msg = line.substr(warn_tag + 9);
            while (!msg.empty() && msg.front() == ' ') {
                msg.erase(msg.begin());
            }
            diagnostics.push_back(ScriptDiagnostic{
                .file = std::string(fallback_file),
                .line = 0,
                .column = 0,
                .message = std::move(msg),
                .is_error = false,
            });
            current = &diagnostics.back();
            continue;
        }
        if (current != nullptr && current->line == 0) {
            std::string f;
            u32 ln = 0;
            u32 col = 0;
            if (parse_loc_suffix(line, f, ln, col)) {
                current->file = std::move(f);
                current->line = ln;
                current->column = col;
                continue;
            }
        }
        const std::size_t inline_err = line.find(": ERROR:");
        if (inline_err != std::string::npos) {
            std::string f;
            u32 ln = 0;
            u32 col = 0;
            std::string msg = line.substr(inline_err + 8);
            while (!msg.empty() && msg.front() == ' ') {
                msg.erase(msg.begin());
            }
            if (parse_loc_suffix(std::string_view(line).substr(0, inline_err), f, ln, col)) {
                diagnostics.push_back(ScriptDiagnostic{
                    .file = std::move(f),
                    .line = ln,
                    .column = col,
                    .message = std::move(msg),
                    .is_error = true,
                });
                current = &diagnostics.back();
            }
        }
    }

    if (diagnostics.empty() && !stderr_text.empty()) {
        diagnostics.push_back(ScriptDiagnostic{
            .file = std::string(fallback_file),
            .line = 0,
            .column = 0,
            .message = std::string(stderr_text),
            .is_error = true,
        });
    }
    return diagnostics;
}

} // namespace yr::script::detail
