// Item 211 (Phase E1): opt-in processed-model cache. With YR_MESH_CACHE_DIR set, a glTF model's
// loaded SceneAsset (geometry after the loader's optimization, meshlets, materials, instances,
// embedded images) is stored once as a lossless .yrscene (meshoptimizer codecs) and decoded on
// later loads instead of re-parsing / re-optimizing the glTF. Lossless = the same bytes reach the
// GPU, so rendering is identical. Unset (default) = asset::load_gltf_scene as before.
// YR_MESH_CACHE_QUANTIZE=1 stores quantized geometry instead (smaller, not bit identical).
#include "runtime_internal.hpp"

#include "yunreal/asset/mesh_codec.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace yr::runtime::detail {

Result<asset::SceneAsset> load_gltf_scene_cached(const std::filesystem::path& model_path) {
    const std::string utf8 = path_to_utf8(model_path);
    const char* dir = std::getenv("YR_MESH_CACHE_DIR");
    if (dir == nullptr || dir[0] == '\0') return asset::load_gltf_scene(utf8);
    const char* q = std::getenv("YR_MESH_CACHE_QUANTIZE");
    const bool quantize = q != nullptr && q[0] == '1';
    std::error_code ec;
    const auto size = std::filesystem::file_size(model_path, ec);
    const auto stamp = std::filesystem::last_write_time(model_path, ec).time_since_epoch().count();
    if (ec) return asset::load_gltf_scene(utf8);
    const std::string id = path_to_utf8(model_path.lexically_normal()) + "|" + std::to_string(size) + "|" +
                           std::to_string(stamp) + (quantize ? "|yrscene1q" : "|yrscene1");
    u64 h = 0xcbf29ce484222325ull;
    for (const char c : id) {
        h ^= static_cast<u8>(c);
        h *= 0x100000001b3ull;
    }
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.yrscene", static_cast<unsigned long long>(h));
    const std::filesystem::path cache = path_from_utf8(dir) / name;
    if (std::filesystem::is_regular_file(cache, ec)) {
        if (auto hit = asset::read_scene_cache(path_to_utf8(cache))) return hit;
        log_warn("Mesh cache entry unreadable, reloading the glTF: " + path_to_utf8(cache));
    }
    auto scene = asset::load_gltf_scene(utf8);
    // The .yrscene format has no authored LODs (MSFT_lod): such a model is read from its glTF every time.
    if (scene && std::ranges::all_of(scene->meshes, [](const auto& m) { return m.lods.parts.empty(); })) {
        std::filesystem::create_directories(cache.parent_path(), ec);
        if (auto w = asset::write_scene_cache(path_to_utf8(cache), *scene, {.quantize = quantize}); !w) {
            log_warn("Mesh cache write failed: " + describe(w.error()));
        }
    }
    return scene;
}

} // namespace yr::runtime::detail
