// Phase H-a: Poly Haven search, verified download into the local cache, and cache cleanup.

#include "yunreal/asset/polyhaven.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <format>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif

namespace yr::asset::polyhaven {

namespace {

namespace fs = std::filesystem;
using Json = glz::generic;

constexpr std::string_view kApi = "https://api.polyhaven.com";
constexpr std::string_view kMarker = ".yunreal-polyhaven-cache";

[[nodiscard]] std::string utf8(const fs::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] fs::path path_of(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string md5_hex(std::string_view bytes) {
#ifdef _WIN32
    u8 digest[16]{};
    if (BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0,
                   reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                   static_cast<ULONG>(bytes.size()), digest, sizeof(digest)) != 0) {
        return {};
    }
    std::string out;
    for (const u8 b : digest) out += std::format("{:02x}", b);
    return out;
#else
    (void)bytes;
    return {};
#endif
}

// ---- untrusted JSON helpers: a missing or mistyped member reads as empty ----------------------

[[nodiscard]] const Json* member(const Json& v, const std::string& key) {
    if (!v.is_object()) return nullptr;
    const auto& object = v.get_object();
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

[[nodiscard]] std::string string_of(const Json& v, const std::string& key) {
    const Json* m = member(v, key);
    return m && m->is_string() ? m->get_string() : std::string{};
}

[[nodiscard]] f64 number_of(const Json& v, const std::string& key) {
    const Json* m = member(v, key);
    return m && m->is_number() ? m->get_number() : 0.0;
}

[[nodiscard]] std::vector<f64> numbers_of(const Json& v, const std::string& key) {
    std::vector<f64> out;
    if (const Json* m = member(v, key); m && m->is_array()) {
        for (const Json& item : m->get_array()) {
            if (item.is_number()) out.push_back(item.get_number());
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::string> strings_of(const Json& v, const std::string& key) {
    std::vector<std::string> out;
    if (const Json* m = member(v, key); m && m->is_array()) {
        for (const Json& item : m->get_array()) {
            if (item.is_string()) out.push_back(item.get_string());
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::string> keys_of(const Json& v, const std::string& key) {
    std::vector<std::string> out;
    if (const Json* m = member(v, key); m && m->is_object()) {
        for (const auto& [name, unused] : m->get_object()) out.push_back(name);
    }
    return out;
}

[[nodiscard]] Result<Json> get_json(const HttpGet& http, const std::string& url) {
    auto body = http(url, kMaxApiBytes);
    if (!body) return std::unexpected(body.error());
    Json doc{};
    if (glz::read_json(doc, *body) || !doc.is_object()) {
        return make_error(ErrorCode::ParseError, "Poly Haven answered with something else than a JSON object: " + url);
    }
    return doc;
}

[[nodiscard]] std::string url_encode(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '-' || c == '_' || c == '.') out += c;
        else out += std::format("%{:02X}", u);
    }
    return out;
}

[[nodiscard]] bool safe_id(std::string_view id) {
    return !id.empty() && id.size() <= 128 && std::ranges::all_of(id, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
    });
}

[[nodiscard]] SearchItem item_of(const std::string& id, const Json& v) {
    return {.id = id,
            .name = string_of(v, "name"),
            .category = string_of(v, "category"),
            .tags = strings_of(v, "tags"),
            .authors = keys_of(v, "authors"),
            .dimensions_mm = numbers_of(v, "dimensions"),
            .max_resolution = numbers_of(v, "max_resolution"),
            .polycount = static_cast<u64>((std::max)(number_of(v, "polycount"), 0.0)),
            .downloads = static_cast<u64>((std::max)(number_of(v, "download_count"), 0.0))};
}

/// One file the API describes: {"url", "size", "md5"}.
struct Remote {
    std::string role;
    std::string relative; ///< inside the asset folder
    std::string url;
    u64 size = 0;
    std::string md5;
};

[[nodiscard]] Result<Remote> remote_of(const Json& v, std::string role, std::string relative) {
    Remote r{.role = std::move(role),
             .relative = std::move(relative),
             .url = string_of(v, "url"),
             .md5 = string_of(v, "md5")};
    const f64 size = number_of(v, "size");
    if (!(size > 0.0 && size <= static_cast<f64>(kMaxFileBytes))) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("Poly Haven file '{}' has no size or is over {} bytes.", r.role, kMaxFileBytes));
    }
    r.size = static_cast<u64>(size);
    if (!url_allowed(r.url)) {
        return make_error(ErrorCode::InvalidArgument, "Poly Haven file URL not allowed: " + r.url);
    }
    if (r.relative.empty()) r.relative = r.url.substr(r.url.rfind('/') + 1);
    if (!safe_relative_path(r.relative)) {
        return make_error(ErrorCode::InvalidArgument, "Unsafe file path from Poly Haven: " + r.relative);
    }
    if (r.md5.size() != 32) {
        return make_error(ErrorCode::InvalidArgument, "Poly Haven file has no MD5: " + r.url);
    }
    return r;
}

[[nodiscard]] std::string extension_of(std::string_view path) {
    const usize dot = path.rfind('.');
    std::string out = dot == std::string_view::npos ? std::string{} : std::string(path.substr(dot));
    std::ranges::transform(out, out.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return out;
}

[[nodiscard]] Result<std::vector<Remote>> plan_files(const Json& files, const std::string& type,
                                                     const FetchRequest& request) {
    std::vector<Remote> plan;
    const auto missing = [&](std::string_view what) {
        return make_error(ErrorCode::NotFound,
                          std::format("Poly Haven '{}' has no {} at {}.", request.id, what, request.resolution));
    };
    const auto at = [&](const std::string& group, const std::string& format) -> const Json* {
        const Json* g = member(files, group);
        const Json* r = g ? member(*g, request.resolution) : nullptr;
        return r ? member(*r, format) : nullptr;
    };
    if (type == "hdris") {
        const Json* f = at("hdri", request.hdri_format);
        if (!f) return missing(request.hdri_format + " HDRI");
        auto r = remote_of(*f, "hdri", "");
        if (!r) return std::unexpected(r.error());
        if (extension_of(r->relative) != "." + request.hdri_format) return missing(request.hdri_format + " HDRI");
        plan.push_back(std::move(*r));
    } else if (type == "models") {
        const Json* f = at("gltf", "gltf");
        if (!f) return missing("glTF");
        auto main = remote_of(*f, "model", "");
        if (!main) return std::unexpected(main.error());
        if (extension_of(main->relative) != ".gltf" && extension_of(main->relative) != ".glb") return missing("glTF");
        plan.push_back(std::move(*main));
        if (const Json* include = member(*f, "include"); include && include->is_object()) {
            for (const auto& [relative, entry] : include->get_object()) {
                const std::string ext = extension_of(relative);
                if (ext != ".bin" && ext != ".jpg" && ext != ".jpeg" && ext != ".png") {
                    return make_error(ErrorCode::InvalidArgument, "Unexpected glTF dependency type: " + relative);
                }
                auto r = remote_of(entry, "file:" + relative, relative);
                if (!r) return std::unexpected(r.error());
                plan.push_back(std::move(*r));
            }
        }
    } else {
        struct Map {
            std::string_view role;
            std::array<std::string_view, 4> keys; ///< the API's map names, first match wins
        };
        constexpr std::array<Map, 6> maps = {{
            {"albedo", {"Diffuse", "diff", "col_1", "Color"}},
            {"normal", {"nor_gl"}}, // OpenGL convention, as glTF
            {"roughness", {"Rough"}},
            {"ao", {"AO"}},
            {"displacement", {"Displacement"}},
            {"arm", {"arm"}}, // AO / roughness / metal packed = glTF ORM
        }};
        for (const Map& map : maps) {
            for (const std::string_view key : map.keys) {
                if (key.empty()) break;
                const Json* f = at(std::string(key), "jpg");
                if (!f) f = at(std::string(key), "png");
                if (!f) continue;
                auto r = remote_of(*f, std::string(map.role), "");
                if (!r) return std::unexpected(r.error());
                const std::string ext = extension_of(r->relative);
                if (ext != ".jpg" && ext != ".png") return missing(map.role);
                plan.push_back(std::move(*r));
                break;
            }
        }
        const auto has = [&plan](std::string_view role) {
            return std::ranges::any_of(plan, [role](const Remote& r) { return r.role == role; });
        };
        if (!has("albedo") || !has("normal")) return missing("albedo + normal maps");
    }
    u64 total = 0;
    for (const Remote& r : plan) total += r.size;
    if (total > kMaxAssetBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("Poly Haven asset is {} bytes, over the {} limit.", total, kMaxAssetBytes));
    }
    return plan;
}

/// The bytes on disk already are what the API describes.
[[nodiscard]] bool cached(const fs::path& path, const Remote& r) {
    std::error_code ec;
    if (fs::file_size(path, ec) != r.size || ec) return false;
    std::ifstream in(path, std::ios::binary);
    std::string bytes(r.size, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return in && md5_hex(bytes) == r.md5;
}

/// `root`/`relative` with no link in between (a planted junction can not redirect a write).
[[nodiscard]] Result<fs::path> target_in(const fs::path& root, const std::string& relative) {
    fs::path target = root;
    for (const fs::path& part : path_of(relative)) {
        target /= part;
        std::error_code ec;
        const fs::file_status status = fs::symlink_status(target, ec);
        if (!ec && status.type() != fs::file_type::regular && status.type() != fs::file_type::directory &&
            status.type() != fs::file_type::not_found) {
            return make_error(ErrorCode::InvalidArgument, "Link inside the Poly Haven cache: " + utf8(target));
        }
    }
    return target;
}

[[nodiscard]] Result<void> write_new(const fs::path& target, std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) return make_error(ErrorCode::IoError, "Can not create: " + utf8(target.parent_path()), ec.message());
    fs::path part = target;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) return make_error(ErrorCode::IoError, "Can not write: " + utf8(part));
    }
    fs::rename(part, target, ec);
    if (ec) {
        fs::remove(part, ec);
        return make_error(ErrorCode::IoError, "Can not move into place: " + utf8(target));
    }
    return {};
}

} // namespace

bool safe_relative_path(std::string_view path) noexcept {
    if (path.empty() || path.size() > 200) return false;
    bool segment_start = true;
    for (const char c : path) {
        if (c == '/') {
            if (segment_start) return false; // leading or double slash
            segment_start = true;
            continue;
        }
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '.') return false;
        if (segment_start && c == '.') return false; // "..", "." and hidden names
        segment_start = false;
    }
    return !segment_start;
}

fs::path default_cache_dir() {
    const auto env = [](const char* name) -> fs::path {
#ifdef _WIN32
        wchar_t buffer[1024];
        const std::wstring wide(name, name + std::char_traits<char>::length(name));
        const DWORD n = GetEnvironmentVariableW(wide.c_str(), buffer, 1024);
        return n > 0 && n < 1024 ? fs::path(std::wstring(buffer, n)) : fs::path{};
#else
        const char* v = std::getenv(name);
        return v ? fs::path(v) : fs::path{};
#endif
    };
    if (fs::path p = env("YR_POLYHAVEN_CACHE"); !p.empty()) return p;
    fs::path base = env("LOCALAPPDATA");
    if (base.empty()) base = fs::temp_directory_path();
    return base / "YunReal" / "polyhaven-cache";
}

Client::Client(fs::path cache_dir, HttpGet http)
    : cache_dir_(fs::absolute(cache_dir).lexically_normal()), http_(std::move(http)) {}

Result<SearchResponse> Client::search(const SearchRequest& request) {
    if (request.type != "models" && request.type != "textures" && request.type != "hdris") {
        return make_error(ErrorCode::InvalidArgument, "type must be models, textures or hdris.");
    }
    if (request.query.size() > 200 || request.category.size() > 100) {
        return make_error(ErrorCode::InvalidArgument, "query / category too long.");
    }
    const u32 limit = std::clamp(request.limit, 1u, 100u);

    std::string url = std::format("{}/assets?type={}", kApi, request.type);
    if (!request.category.empty()) url += "&categories=" + url_encode(request.category);
    auto assets = get_json(http_, url);
    if (!assets) return std::unexpected(assets.error());

    SearchResponse out{.type = request.type};
    if (request.query.empty()) {
        for (const auto& [id, value] : assets->get_object()) {
            if (safe_id(id)) out.results.push_back(item_of(id, value));
        }
        std::ranges::stable_sort(out.results, std::greater{}, &SearchItem::downloads);
    } else {
        auto found = get_json(http_, std::format("{}/search?q={}&type={}&limit=100", kApi,
                                                 url_encode(request.query), request.type));
        if (!found) return std::unexpected(found.error());
        std::vector<std::pair<f64, std::string>> ranked;
        if (const Json* results = member(*found, "results"); results && results->is_array()) {
            for (const Json& r : results->get_array()) {
                ranked.emplace_back(number_of(r, "score"), string_of(r, "slug"));
            }
        }
        std::ranges::stable_sort(ranked, std::greater{}, &std::pair<f64, std::string>::first);
        for (const auto& [score, id] : ranked) {
            // Only what the /assets listing (with its category filter) also knows.
            if (const Json* v = member(*assets, id); v && safe_id(id)) out.results.push_back(item_of(id, *v));
        }
    }
    out.total = static_cast<u32>(out.results.size());
    if (out.results.size() > limit) out.results.resize(limit);
    return out;
}

Result<FetchResult> Client::fetch(const FetchRequest& request) {
    if (!safe_id(request.id)) {
        return make_error(ErrorCode::InvalidArgument, "Not a Poly Haven asset id: " + request.id);
    }
    if (request.resolution != "1k" && request.resolution != "2k" && request.resolution != "4k") {
        return make_error(ErrorCode::InvalidArgument, "resolution must be 1k, 2k or 4k.");
    }
    if (request.hdri_format != "hdr" && request.hdri_format != "exr") {
        return make_error(ErrorCode::InvalidArgument, "hdri_format must be hdr or exr.");
    }
    auto info = get_json(http_, std::format("{}/info/{}", kApi, request.id));
    if (!info) return std::unexpected(info.error());
    const Json* type_value = member(*info, "type");
    if (!type_value || !type_value->is_number()) {
        return make_error(ErrorCode::NotFound, "Poly Haven does not know this asset: " + request.id);
    }
    const f64 type_number = type_value->get_number();
    if (type_number != 0.0 && type_number != 1.0 && type_number != 2.0) {
        return make_error(ErrorCode::UnsupportedFeature, "Unknown Poly Haven asset type.");
    }
    const std::string type = type_number == 0.0 ? "hdris" : (type_number == 1.0 ? "textures" : "models");

    auto files = get_json(http_, std::format("{}/files/{}", kApi, request.id));
    if (!files) return std::unexpected(files.error());
    auto plan = plan_files(*files, type, request);
    if (!plan) return std::unexpected(plan.error());

    std::error_code ec;
    const bool existed = fs::exists(cache_dir_, ec);
    if (existed && !fs::is_empty(cache_dir_, ec) && !fs::exists(cache_dir_ / kMarker, ec)) {
        return make_error(ErrorCode::InvalidArgument,
                          "The cache folder has other content in it, not using it: " + utf8(cache_dir_));
    }
    fs::create_directories(cache_dir_, ec);
    if (ec) return make_error(ErrorCode::IoError, "Can not create the cache: " + utf8(cache_dir_), ec.message());
    if (!fs::exists(cache_dir_ / kMarker, ec)) {
        std::ofstream(cache_dir_ / kMarker) << "YunReal Poly Haven download cache. Safe to delete.\n";
    }

    const std::string folder = request.id + "/" + request.resolution;
    auto dir = target_in(cache_dir_, folder);
    if (!dir) return std::unexpected(dir.error());

    FetchResult out{.id = request.id,
                    .type = type,
                    .name = string_of(*info, "name"),
                    .authors = keys_of(*info, "authors"),
                    .dimensions_mm = numbers_of(*info, "dimensions"),
                    .source_url = "https://polyhaven.com/a/" + request.id,
                    .resolution = request.resolution,
                    .dir = utf8(*dir)};
    for (const Remote& r : *plan) {
        auto target = target_in(*dir, r.relative);
        if (!target) return std::unexpected(target.error());
        if (!cached(*target, r)) {
            auto body = http_(r.url, r.size);
            if (!body) return std::unexpected(body.error());
            if (body->size() != r.size || md5_hex(*body) != r.md5) {
                return make_error(ErrorCode::IoError,
                                  std::format("Size or MD5 mismatch (got {} bytes, expected {}): {}",
                                              body->size(), r.size, r.url));
            }
            if (auto w = write_new(*target, *body); !w) return std::unexpected(w.error());
            ++out.downloaded;
        }
        out.files[r.role] = r.relative;
        out.bytes += r.size;
    }
    return out;
}

Result<CleanResult> clean_cache(const fs::path& cache_dir) {
    const fs::path dir = fs::absolute(cache_dir).lexically_normal();
    CleanResult out{.dir = utf8(dir)};
    std::error_code ec;
    if (!fs::exists(dir, ec)) return out;
    if (fs::symlink_status(dir, ec).type() != fs::file_type::directory || !fs::exists(dir / kMarker, ec)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Not a Poly Haven cache (no marker file), nothing deleted: " + out.dir);
    }
    // Neither the walk nor remove_all follows links, so nothing outside the folder is touched.
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code size_ec;
        if (it->symlink_status(size_ec).type() == fs::file_type::regular && it->path().filename() != kMarker) {
            ++out.files;
            out.bytes += it->file_size(size_ec);
        }
    }
    fs::remove_all(dir, ec);
    if (ec) return make_error(ErrorCode::IoError, "Can not delete the cache: " + out.dir, ec.message());
    return out;
}

} // namespace yr::asset::polyhaven
