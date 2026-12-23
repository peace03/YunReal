#pragma once

// Phase G4-b: flight recorder, minidumps (Crashpad, out of process) and local report bundles.
// Nothing here runs until initialize() is called; nothing is ever uploaded.
#include "yunreal/core/result.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace yr::crash {

/// YR_CRASH_DIR, else %LOCALAPPDATA%\YunReal\crash.
[[nodiscard]] std::filesystem::path default_root();

/// Starts the flight recorder and the crash handler process. Bundles go to <root>/bundles.
/// Safe to call again (the first root wins).
[[nodiscard]] Result<void> initialize(const std::filesystem::path& root);
[[nodiscard]] bool initialized() noexcept;

/// Adds one line to the ring buffer (kept in every minidump and every bundle).
void record(std::string_view line) noexcept;
/// The ring buffer, oldest line first.
[[nodiscard]] std::string flight_snapshot();

struct ReportFile {
    std::string name; ///< file name inside the bundle
    std::string data; ///< text or binary
};

/// Writes one bundle: `files`, the flight recorder, the files of `extra_dir` (if it exists; they
/// move into the bundle's "layer" folder) and a minidump of this process as it is now. Everything is scrubbed of the user and machine name.
[[nodiscard]] Result<std::filesystem::path> write_bundle(std::string_view reason, std::span<const ReportFile> files,
                                                         const std::filesystem::path& extra_dir = {});

/// Moves finished minidumps of <root>/db into scrubbed bundles (the handler does this after a crash).
void collect_minidumps(const std::filesystem::path& root) noexcept;

/// Overwrites the user name and computer name (UTF-8 and UTF-16LE, any case) with '_' in place,
/// so binary formats keep their layout.
void scrub(std::string& data);

} // namespace yr::crash
