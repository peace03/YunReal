#pragma once

// Phase H-a: Poly Haven (https://polyhaven.com) CC0 asset search and download.
//
// API terms (github.com/Poly-Haven/Public-API ToS.md, read 2026-12-24): free for any use including
// commercial; every call needs a User-Agent that names the software; software that surfaces Poly
// Haven content through the live API must credit Poly Haven (kPolyhavenAttribution). The assets
// themselves are CC0.
//
// Everything downloaded is untrusted: https to two fixed hosts only, size limits, the API's size and
// MD5 checked for every file, relative paths confined to the asset's cache folder. The cache is
// outside the repository (%LOCALAPPDATA%\YunReal\polyhaven-cache, or YR_POLYHAVEN_CACHE).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset::polyhaven {

inline constexpr std::string_view kAttribution = "Powered by Poly Haven (https://polyhaven.com)";
inline constexpr std::string_view kUserAgent = "YunReal-AssetTool/0.1";

inline constexpr u64 kMaxApiBytes = 16u * 1024u * 1024u;
inline constexpr u64 kMaxFileBytes = 256u * 1024u * 1024u;
inline constexpr u64 kMaxAssetBytes = 512u * 1024u * 1024u;

/// GET `url` into the returned bytes; fails past `max_bytes`. Tests replace it (no network).
using HttpGet = std::function<Result<std::string>(const std::string& url, u64 max_bytes)>;

/// WinHTTP, https only, redirects refused, the two Poly Haven hosts only.
[[nodiscard]] Result<std::string> http_get(const std::string& url, u64 max_bytes);
/// True for https://api.polyhaven.com/... and https://dl.polyhaven.org/...
[[nodiscard]] bool url_allowed(std::string_view url) noexcept;

[[nodiscard]] std::filesystem::path default_cache_dir();

struct SearchRequest {
    std::string type = "models"; ///< models | textures | hdris
    std::string query;           ///< keywords (API /search); empty = list
    std::string category;        ///< API category filter, e.g. "rocks"
    u32 limit = 20;
};

struct SearchItem {
    std::string id;
    std::string name;
    std::string category;
    std::vector<std::string> tags;
    std::vector<std::string> authors;
    std::vector<f64> dimensions_mm;
    std::vector<f64> max_resolution;
    u64 polycount = 0;
    u64 downloads = 0;
};

struct SearchResponse {
    std::string type;
    u32 total = 0; ///< matches before `limit`
    std::vector<SearchItem> results;
    std::string attribution{kAttribution};
};

struct FetchRequest {
    std::string id;
    std::string resolution = "2k";   ///< 1k | 2k | 4k
    std::string hdri_format = "hdr"; ///< hdr | exr (HDRIs only)
};

struct FetchResult {
    std::string id;
    std::string type; ///< models | textures | hdris
    std::string name;
    std::vector<std::string> authors;
    std::vector<f64> dimensions_mm;
    std::string source_url;
    std::string license = "CC0-1.0";
    std::string resolution;
    std::string dir; ///< absolute cache folder of this asset (UTF-8, '/')
    /// role -> path relative to `dir`. Roles: model (the .gltf), albedo, normal, roughness, ao,
    /// displacement, arm, hdri. glTF dependencies are "file:<relative path>".
    std::map<std::string, std::string> files;
    u64 bytes = 0;
    u32 downloaded = 0; ///< files fetched now (0 = everything came from the cache)
    std::string attribution{kAttribution};
};

class Client {
public:
    explicit Client(std::filesystem::path cache_dir = default_cache_dir(), HttpGet http = http_get);

    [[nodiscard]] Result<SearchResponse> search(const SearchRequest& request);
    [[nodiscard]] Result<FetchResult> fetch(const FetchRequest& request);
    [[nodiscard]] const std::filesystem::path& cache_dir() const noexcept { return cache_dir_; }

private:
    std::filesystem::path cache_dir_;
    HttpGet http_;
};

struct CleanResult {
    std::string dir;
    u64 files = 0;
    u64 bytes = 0;
};

/// Deletes the cache folder. Refuses a folder this client did not create (marker file missing).
[[nodiscard]] Result<CleanResult> clean_cache(const std::filesystem::path& cache_dir = default_cache_dir());

/// A safe relative path inside an asset folder: forward slashes, [A-Za-z0-9_.-] segments, no "..",
/// no leading '.', not absolute.
[[nodiscard]] bool safe_relative_path(std::string_view path) noexcept;

/// EXR (first part, R/G/B) -> Radiance .hdr, which is what the engine loads. Size limit 8192x4096.
[[nodiscard]] Result<void> convert_exr_to_hdr(const std::filesystem::path& exr,
                                              const std::filesystem::path& hdr);

} // namespace yr::asset::polyhaven
