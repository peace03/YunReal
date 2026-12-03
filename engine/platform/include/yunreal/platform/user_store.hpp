#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace yr::platform {

/// Trust-boundary check for project names and save slots: ^[A-Za-z0-9_-]{1,64}$ and not a
/// Windows reserved device name (CON, PRN, AUX, NUL, COM1..9, LPT1..9; case-insensitive).
[[nodiscard]] bool is_safe_user_name(std::string_view name) noexcept;

/// CRC-32 (IEEE 802.3, reflected 0xEDB88320). Corruption detection only, not tamper-proofing.
[[nodiscard]] u32 crc32(std::string_view data) noexcept;

/// Validator for an existing destination file; the file is backed up to `<dst>.bak` only when
/// this returns true (so a corrupt file never overwrites a good backup).
using FileValidator = bool (*)(std::string_view contents);

/// Crash-safe replace: `<dst>.<pid>.<seq>.tmp` (write + flush) -> optional `.bak` copy of a valid
/// `dst` -> MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH). On failure `dst` is untouched.
[[nodiscard]] Result<void> atomic_write_file(const std::filesystem::path& dst,
                                             std::string_view contents,
                                             FileValidator backup_if_valid = nullptr);

/// `YR_USER_DATA_DIR/<project>` when the env var is set, else `%LOCALAPPDATA%/<project>`.
[[nodiscard]] Result<std::filesystem::path> resolve_user_data_dir(std::string_view project_name);

/// Photo-mode screenshot folder: `YR_USER_DATA_DIR/<project>/screenshots` when the env var is
/// set (tests never touch the real Pictures folder), else `FOLDERID_Pictures/<project>`.
/// The directory is not created here.
[[nodiscard]] Result<std::filesystem::path> resolve_screenshot_dir(std::string_view project_name);

struct SaveData {
    u32 data_version = 0;
    std::string payload; ///< JSON text written by the game
};

/// Max payload size of one save slot.
inline constexpr std::size_t kMaxSavePayloadBytes = 1u << 20; // ponytail: 1 MiB cap, raise with a streaming format

/// Per-project save slots and settings under the user data dir:
///   settings.json             {"version":1,"values":{...}} (hand-editable, no checksum)
///   saves/<slot>.sav.json     {"format":"yunreal.save","envelope":1,"data_version":N,
///                              "crc32":"<8hex>","payload":"<JSON string>"}
class UserStore {
public:
    /// Resolves the directory and loads settings (a corrupt settings file falls back to `.bak`,
    /// then to empty values; the corrupt file is kept as `.corrupt`).
    [[nodiscard]] static Result<UserStore> open(std::string_view project_name);

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

    /// `payload_json` must be valid JSON and at most kMaxSavePayloadBytes.
    [[nodiscard]] Result<void> write_save(std::string_view slot, u32 data_version,
                                          std::string_view payload_json);
    /// NotFound when the slot was never written. A corrupt or checksum-mismatched file falls
    /// back to `.bak`; when both fail the main file is copied to `.corrupt` and ParseError
    /// returned. A file newer than `max_version` is rejected (SchemaValidationError) untouched;
    /// an older one is returned as-is for the caller to migrate.
    [[nodiscard]] Result<SaveData> read_save(std::string_view slot, u32 max_version) const;

    /// Raw JSON text of a setting, if present.
    [[nodiscard]] std::optional<std::string> get_setting(std::string_view key) const;
    /// Sets (valid JSON required) and persists settings.json atomically.
    [[nodiscard]] Result<void> set_setting(std::string_view key, std::string_view value_json);

private:
    [[nodiscard]] std::filesystem::path slot_path(std::string_view slot) const;

    std::filesystem::path root_;
    std::map<std::string, std::string, std::less<>> settings_;
};

} // namespace yr::platform
