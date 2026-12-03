#include "yunreal/platform/user_store.hpp"

#include "yunreal/core/log.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>
#include <system_error>

namespace yr::platform {

namespace fs = std::filesystem;

// Glaze reflection cannot see types in an anonymous namespace.
namespace user_store_detail {

struct SaveEnvelope {
    std::string format;
    u32 envelope = 0;
    u32 data_version = 0;
    std::string crc32;
    std::string payload;
};

struct SettingsFile {
    u32 version = 1;
    std::map<std::string, glz::raw_json> values;
};

} // namespace user_store_detail

namespace {

using user_store_detail::SaveEnvelope;
using user_store_detail::SettingsFile;

constexpr std::string_view kSaveFormat = "yunreal.save";
constexpr u32 kEnvelopeVersion = 1;
constexpr std::uintmax_t kMaxFileBytes = 8u << 20; // escaped payload + envelope headroom

[[nodiscard]] std::string crc_hex(u32 data_version, std::string_view payload) {
    const std::string covered = std::to_string(data_version) + '\n' + std::string(payload);
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", crc32(covered));
    return buf;
}

[[nodiscard]] std::optional<std::string> read_file(const fs::path& p) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size > kMaxFileBytes) return std::nullopt;
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    if (static_cast<std::uintmax_t>(in.gcount()) != size) return std::nullopt;
    return text;
}

// Glaze parses null-terminated buffers, so decoders take std::string.
[[nodiscard]] std::optional<SaveData> decode_save(const std::string& text) {
    SaveEnvelope env;
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(env, text)) return std::nullopt;
    if (env.format != kSaveFormat || env.envelope != kEnvelopeVersion) return std::nullopt;
    if (env.payload.size() > kMaxSavePayloadBytes) return std::nullopt;
    if (env.crc32 != crc_hex(env.data_version, env.payload)) return std::nullopt;
    return SaveData{.data_version = env.data_version, .payload = std::move(env.payload)};
}

[[nodiscard]] bool save_is_valid(std::string_view text) {
    return decode_save(std::string(text)).has_value();
}

[[nodiscard]] std::optional<SettingsFile> decode_settings(const std::string& text) {
    SettingsFile file;
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(file, text)) return std::nullopt;
    if (file.version != 1) return std::nullopt;
    return file;
}

[[nodiscard]] bool settings_is_valid(std::string_view text) {
    return decode_settings(std::string(text)).has_value();
}

[[nodiscard]] bool is_valid_json(std::string_view text) {
    return !text.empty() && !glz::validate_json(std::string(text));
}

[[nodiscard]] fs::path with_suffix(const fs::path& p, std::string_view suffix) {
    fs::path out = p;
    out += fs::path(suffix);
    return out;
}

/// Leftover `<name>.<pid>[.<seq>].tmp` files from killed writers. Our own pid is skipped so a
/// concurrent write in this process never loses its in-flight temp file.
void remove_stale_tmp(const fs::path& dst) {
    std::error_code ec;
    const std::wstring prefix = dst.filename().wstring() + L".";
    const std::wstring own = prefix + std::to_wstring(GetCurrentProcessId()) + L".";
    for (const auto& entry : fs::directory_iterator(dst.parent_path(), ec)) {
        const std::wstring name = entry.path().filename().wstring();
        if (name.starts_with(prefix) && name.ends_with(L".tmp") && !name.starts_with(own)) {
            fs::remove(entry.path(), ec);
        }
    }
}

[[nodiscard]] std::string last_error_text(std::string_view what) {
    return std::string(what) + " (Win32 error " + std::to_string(GetLastError()) + ")";
}

} // namespace

bool is_safe_user_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64) return false;
    for (const char c : name) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    std::string upper(name);
    for (char& c : upper) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL") return false;
    if (upper.size() == 4 && (upper.starts_with("COM") || upper.starts_with("LPT")) &&
        upper[3] >= '1' && upper[3] <= '9') {
        return false;
    }
    return true;
}

u32 crc32(std::string_view data) noexcept {
    static constexpr auto table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    u32 crc = 0xFFFFFFFFu;
    for (const char ch : data) crc = table[(crc ^ static_cast<u8>(ch)) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

Result<void> atomic_write_file(const fs::path& dst, std::string_view contents,
                               FileValidator backup_if_valid) {
    // pid + per-process sequence: unique across processes and concurrent writes in this one.
    static std::atomic<u64> tmp_seq{0};
    const fs::path tmp = with_suffix(dst, "." + std::to_string(GetCurrentProcessId()) + "." +
                                              std::to_string(tmp_seq.fetch_add(1, std::memory_order_relaxed)) + ".tmp");
    remove_stale_tmp(dst);

    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return make_error(ErrorCode::IoError, "Cannot create temp file", last_error_text(tmp.string()));
    }
    std::size_t written = 0;
    bool ok = true;
    while (ok && written < contents.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(contents.size() - written, 1u << 20));
        DWORD n = 0;
        ok = WriteFile(h, contents.data() + written, chunk, &n, nullptr) != 0 && n > 0;
        written += n;
    }
    ok = ok && FlushFileBuffers(h) != 0;
    const std::string write_err = ok ? std::string{} : last_error_text(tmp.string());
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return make_error(ErrorCode::IoError, "Cannot write temp file", write_err);
    }

    if (backup_if_valid != nullptr) {
        if (const auto existing = read_file(dst); existing && backup_if_valid(*existing)) {
            if (!CopyFileW(dst.c_str(), with_suffix(dst, ".bak").c_str(), FALSE)) {
                log_warn("UserStore: backup copy failed: " + last_error_text(dst.string()));
            }
        }
    }

    // Antivirus / indexers briefly hold the destination open: retry a few times.
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return {};
        }
        const DWORD err = GetLastError();
        const bool transient = err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED ||
                               err == ERROR_LOCK_VIOLATION;
        if (!transient || attempt >= 10) {
            DeleteFileW(tmp.c_str());
            return make_error(ErrorCode::IoError, "Cannot replace file",
                              dst.string() + " (Win32 error " + std::to_string(err) + ")");
        }
        Sleep(20);
    }
}

Result<fs::path> resolve_user_data_dir(std::string_view project_name) {
    if (!is_safe_user_name(project_name)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid project name", std::string(project_name));
    }
    fs::path base;
    if (const DWORD len = GetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr, 0); len > 1) {
        std::wstring value(len, L'\0');
        value.resize(GetEnvironmentVariableW(L"YR_USER_DATA_DIR", value.data(), len));
        base = value;
    } else {
        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder))) {
            CoTaskMemFree(folder);
            return make_error(ErrorCode::IoError, "SHGetKnownFolderPath(LocalAppData) failed");
        }
        base = folder;
        CoTaskMemFree(folder);
    }
    return base / fs::path(std::string(project_name));
}

Result<fs::path> resolve_screenshot_dir(std::string_view project_name) {
    if (!is_safe_user_name(project_name)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid project name", std::string(project_name));
    }
    if (const DWORD len = GetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr, 0); len > 1) {
        auto root = resolve_user_data_dir(project_name);
        if (!root) return std::unexpected(root.error());
        return *root / "screenshots";
    }
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &folder))) {
        CoTaskMemFree(folder);
        return make_error(ErrorCode::IoError, "SHGetKnownFolderPath(Pictures) failed");
    }
    fs::path base = folder;
    CoTaskMemFree(folder);
    return base / fs::path(std::string(project_name));
}

Result<UserStore> UserStore::open(std::string_view project_name) {
    auto root = resolve_user_data_dir(project_name);
    if (!root) return std::unexpected(root.error());
    UserStore store;
    store.root_ = std::move(*root);

    const fs::path path = store.root_ / "settings.json";
    const fs::path bak = with_suffix(path, ".bak");
    std::optional<SettingsFile> file;
    if (const auto text = read_file(path)) file = decode_settings(*text);
    if (!file) {
        if (const auto text = read_file(bak)) file = decode_settings(*text);
        std::error_code ec;
        if (fs::exists(path, ec)) { // keep the unreadable file for the user instead of overwriting it
            log_warn("UserStore: settings.json is invalid; kept as settings.json.corrupt");
            fs::copy_file(path, with_suffix(path, ".corrupt"), fs::copy_options::overwrite_existing, ec);
        }
    }
    if (file) {
        for (auto& [key, value] : file->values) { // raw_json keeps the pretty-print whitespace
            std::string& v = value.str;
            v.erase(v.find_last_not_of(" \t\r\n") + 1);
            v.erase(0, v.find_first_not_of(" \t\r\n"));
            store.settings_.emplace(key, std::move(v));
        }
    }
    return store;
}

fs::path UserStore::slot_path(std::string_view slot) const {
    return root_ / "saves" / fs::path(std::string(slot) + ".sav.json");
}

Result<void> UserStore::write_save(std::string_view slot, u32 data_version, std::string_view payload_json) {
    if (!is_safe_user_name(slot)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid save slot", std::string(slot));
    }
    if (payload_json.size() > kMaxSavePayloadBytes) {
        return make_error(ErrorCode::InvalidArgument, "Save payload exceeds 1 MiB");
    }
    if (!is_valid_json(payload_json)) {
        return make_error(ErrorCode::InvalidArgument, "Save payload is not valid JSON");
    }
    const SaveEnvelope env{
        .format = std::string(kSaveFormat),
        .envelope = kEnvelopeVersion,
        .data_version = data_version,
        .crc32 = crc_hex(data_version, payload_json),
        .payload = std::string(payload_json),
    };
    std::string text;
    if (glz::write_json(env, text)) return make_error(ErrorCode::ParseError, "Save encode failed");
    std::error_code ec;
    fs::create_directories(root_ / "saves", ec);
    if (ec) return make_error(ErrorCode::IoError, "Cannot create saves directory", ec.message());
    return atomic_write_file(slot_path(slot), text, &save_is_valid);
}

Result<SaveData> UserStore::read_save(std::string_view slot, u32 max_version) const {
    if (!is_safe_user_name(slot)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid save slot", std::string(slot));
    }
    const fs::path path = slot_path(slot);
    const fs::path bak = with_suffix(path, ".bak");
    std::error_code ec;
    const bool main_exists = fs::exists(path, ec);
    if (!main_exists && !fs::exists(bak, ec)) {
        return make_error(ErrorCode::NotFound, "Save slot not found", std::string(slot));
    }
    std::optional<SaveData> data;
    if (const auto text = read_file(path)) data = decode_save(*text);
    if (!data) {
        if (const auto text = read_file(bak)) data = decode_save(*text);
        if (data && main_exists) log_warn("UserStore: save '" + std::string(slot) + "' corrupt, using .bak");
    }
    if (!data) {
        if (main_exists) fs::copy_file(path, with_suffix(path, ".corrupt"), fs::copy_options::overwrite_existing, ec);
        return make_error(ErrorCode::ParseError, "Save slot is corrupt (kept as .corrupt)", std::string(slot));
    }
    if (data->data_version > max_version) {
        return make_error(ErrorCode::SchemaValidationError, "Save is newer than this build",
                          std::to_string(data->data_version) + " > " + std::to_string(max_version));
    }
    return std::move(*data);
}

std::optional<std::string> UserStore::get_setting(std::string_view key) const {
    const auto it = settings_.find(key);
    if (it == settings_.end()) return std::nullopt;
    return it->second;
}

Result<void> UserStore::set_setting(std::string_view key, std::string_view value_json) {
    if (key.empty() || !is_valid_json(value_json)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid setting", std::string(key));
    }
    SettingsFile file;
    for (const auto& [k, v] : settings_) file.values.emplace(k, glz::raw_json{v});
    file.values[std::string(key)] = glz::raw_json{std::string(value_json)};
    std::string text;
    if (glz::write<glz::opts{.prettify = true}>(file, text)) {
        return make_error(ErrorCode::ParseError, "Settings encode failed");
    }
    std::error_code ec;
    fs::create_directories(root_, ec);
    if (ec) return make_error(ErrorCode::IoError, "Cannot create user data directory", ec.message());
    if (auto r = atomic_write_file(root_ / "settings.json", text, &settings_is_valid); !r) return r;
    settings_.insert_or_assign(std::string(key), std::string(value_json));
    return {};
}

} // namespace yr::platform
