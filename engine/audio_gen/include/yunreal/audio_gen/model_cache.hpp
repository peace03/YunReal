#pragma once

// Item 215 (Phase E5): on-demand model cache. Model files are never in the repository: each one is
// pinned by URL + SHA-256 and downloaded on first use into
//   %YR_MODEL_CACHE% or %LOCALAPPDATA%\YunReal\models\<model id>\<relative path>
// (".part" first, renamed after the hash matches). A verified file leaves a "<file>.sha256ok" stamp
// (hash, size, write time) so later runs do not re-hash 100 MB.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

struct ModelFile {
    std::string relative_path; ///< under the model id folder, '/' separated
    std::string url;
    std::string sha256;        ///< lowercase hex
    u64 size = 0;
};

struct ModelSpec {
    std::string id;       ///< folder name, e.g. "kokoro-82m-v1.0-onnx"
    std::string license;  ///< SPDX of the weights / data, checked before the first download
    std::string source;   ///< repository + revision for the notice
    std::vector<ModelFile> files;
};

struct CacheReport {
    std::vector<std::string> downloaded;
    std::vector<std::string> verified;
    u64 bytes_downloaded = 0;
    f64 ms = 0.0;
};

[[nodiscard]] std::filesystem::path model_cache_root();
/// Generated audio cache: %YR_AUDIO_GEN_CACHE% or %LOCALAPPDATA%\YunReal\audio_gen_cache.
[[nodiscard]] std::filesystem::path audio_cache_root();

[[nodiscard]] Result<std::string> sha256_file(const std::filesystem::path& path);
[[nodiscard]] std::string sha256_hex(std::span<const u8> bytes);

/// Path of the model folder once every file is present and matches its hash. Missing files are
/// downloaded when `allow_download`, else NotFound. A hash mismatch is an IoError (the bad file
/// is left as "<file>.bad" for inspection).
[[nodiscard]] Result<std::filesystem::path> ensure_model(const ModelSpec& spec, bool allow_download,
                                                         CacheReport* report = nullptr);
/// True when every file is present (stamp or size match), without hashing or downloading.
[[nodiscard]] bool model_present(const ModelSpec& spec);

/// Kokoro-82M v1.0 ONNX (int8 "model_quantized") + the listed voices + Kokoro vocabulary config +
/// misaki US dictionaries. All Apache-2.0.
[[nodiscard]] ModelSpec kokoro_model_spec(const std::vector<std::string>& voices = {"af_heart", "am_michael"});
[[nodiscard]] const std::vector<std::string>& kokoro_known_voices();

} // namespace yr::audio_gen
