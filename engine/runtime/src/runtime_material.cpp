#include "runtime_internal.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yr::runtime {

namespace material_detail {

struct TextureRef {
    std::string path;
    std::string color_space; // "srgb" | "linear"; empty = slot default
};

struct MaterialDoc {
    std::string shader = "pbr_deferred";
    std::optional<bool> double_sided;
    std::unordered_map<std::string, f32> scalars;
    std::unordered_map<std::string, std::vector<f32>> vectors;
    // Raw so a malformed or shorthand "textures" entry never fails the whole document.
    std::unordered_map<std::string, glz::raw_json> textures;
};

/// Schema form `{ "path": ..., "color_space": ... }` or a bare path string; nullopt otherwise.
std::optional<TextureRef> parse_texture_ref(const glz::raw_json& raw) {
    TextureRef ref{};
    if (!glz::read<glz::opts{.error_on_unknown_keys = false}>(ref, raw.str)) {
        return ref;
    }
    std::string bare;
    if (!glz::read_json(bare, raw.str)) {
        return TextureRef{.path = std::move(bare)};
    }
    return std::nullopt;
}

/// Set only inside a MaterialTextureLoaderScope (the render thread's frame build).
thread_local detail::MaterialTextureLoader t_texture_loader;

enum class TexSlot : u8 { DetailAlbedo, DetailNormal };

/// A material texture resolved once at parse time (no filesystem lookups per frame).
struct ResolvedTexture {
    TexSlot slot = TexSlot::DetailAlbedo;
    std::filesystem::path path;
    bool srgb = true;
};

/// F3 (ECR-G09): parsed `.yun.mat.json` keyed by (scene dir, path). Re-read only when the file's
/// last_write_time changes, checked at most once per frame (advance_material_cache_frame).
struct CacheEntry {
    std::filesystem::path resolved; ///< empty = unresolved (retried once per frame)
    std::filesystem::file_time_type mtime{};
    bool parsed = false;
    MaterialDoc doc;
    std::vector<ResolvedTexture> textures;
    u64 checked_frame = 0;
};

std::mutex g_cache_mutex;
std::unordered_map<std::string, CacheEntry> g_cache;
std::atomic<u64> g_file_reads{0};
std::atomic<u64> g_frame{1};

void reload_entry(CacheEntry& entry, const std::filesystem::path& scene_dir) {
    entry.parsed = false;
    entry.doc = {};
    entry.textures.clear();
    std::ifstream ifs(entry.resolved, std::ios::in | std::ios::binary);
    if (!ifs) {
        return;
    }
    g_file_reads.fetch_add(1, std::memory_order_relaxed);
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(entry.doc, text)) {
        entry.doc = {};
        return;
    }
    entry.parsed = true;
    const std::pair<const char*, TexSlot> slots[] = {
        {"detail_albedo", TexSlot::DetailAlbedo},
        {"detail_normal", TexSlot::DetailNormal},
    };
    for (const auto& [name, slot] : slots) {
        const auto it = entry.doc.textures.find(name);
        if (it == entry.doc.textures.end()) {
            continue;
        }
        const auto ref = parse_texture_ref(it->second);
        if (!ref || ref->path.empty()) {
            continue;
        }
        std::filesystem::path tex_path = detail::resolve_scene_asset_path(scene_dir, ref->path);
        if (tex_path.empty()) {
            continue;
        }
        const bool srgb = ref->color_space.empty() ? slot == TexSlot::DetailAlbedo : ref->color_space == "srgb";
        entry.textures.push_back({.slot = slot, .path = std::move(tex_path), .srgb = srgb});
    }
}

/// The parsed entry of `mat_rel_path` (validated against the file once per frame), or nullptr.
const CacheEntry* lookup(const std::filesystem::path& scene_dir, const std::string& mat_rel_path) {
    const u64 frame = g_frame.load(std::memory_order_relaxed);
    std::string key = detail::path_to_utf8(scene_dir);
    key.push_back('\n');
    key += mat_rel_path;
    CacheEntry& entry = g_cache[key];
    if (entry.checked_frame != frame) {
        entry.checked_frame = frame;
        if (entry.resolved.empty()) {
            entry.resolved = detail::resolve_scene_asset_path(scene_dir, mat_rel_path);
            entry.mtime = {};
            entry.parsed = false;
        }
        std::error_code ec;
        const auto mtime = entry.resolved.empty() ? std::filesystem::file_time_type{}
                                                  : std::filesystem::last_write_time(entry.resolved, ec);
        if (entry.resolved.empty() || ec) {
            entry.resolved.clear(); // deleted or moved: resolve again next frame
            entry.parsed = false;
        } else if (!entry.parsed || mtime != entry.mtime) {
            entry.mtime = mtime;
            reload_entry(entry, scene_dir);
        }
    }
    return entry.parsed ? &entry : nullptr;
}

void apply_doc(const CacheEntry& entry, render::PbrMaterialData& out_mat) {
    const MaterialDoc& doc = entry.doc;
    if (auto it = doc.scalars.find("metallic"); it != doc.scalars.end()) {
        out_mat.metallic_factor = it->second;
    }
    if (auto it = doc.scalars.find("roughness"); it != doc.scalars.end()) {
        out_mat.roughness_factor = it->second;
    }
    // Glass/water: "transparent" (0/1), "transmission", "ior", "absorption_distance" (meters).
    if (auto it = doc.scalars.find("transparent"); it != doc.scalars.end()) {
        out_mat.transparent = it->second != 0.0f;
    }
    if (auto it = doc.scalars.find("use_occlusion"); it != doc.scalars.end()) {
        out_mat.layering.use_occlusion = it->second != 0.0f;
    }
    render::PbrMaterialLayering& layer = out_mat.layering;
    const std::pair<const char*, f32*> extra_scalars[] = {
        {"transmission", &out_mat.transmission},
        {"ior", &out_mat.ior},
        {"absorption_distance", &out_mat.absorption_distance},
        {"translucency", &out_mat.translucency},
        {"detail_strength", &out_mat.detail_strength},
        {"triplanar_slope_threshold", &out_mat.triplanar_slope_threshold},
        {"triplanar_strength", &out_mat.triplanar_strength},
        {"max_refraction_path", &out_mat.max_refraction_path},
        {"water_foam_depth", &out_mat.water_foam_depth},
        {"water_normal_scroll_speed", &out_mat.water_normal_scroll_speed},
        // ECR-G09 material layering.
        {"moss_amount", &layer.moss_amount},
        {"dust_amount", &layer.dust_amount},
        {"wetness", &layer.wetness},
        {"moss_roughness", &layer.moss_roughness},
        {"dust_roughness", &layer.dust_roughness},
        {"up_threshold", &layer.up_threshold},
        {"curvature_strength", &layer.curvature_strength},
    };
    for (const auto& [name, dst] : extra_scalars) {
        if (auto it = doc.scalars.find(name); it != doc.scalars.end()) {
            *dst = it->second;
        }
    }
    if (doc.double_sided.has_value()) {
        out_mat.double_sided = *doc.double_sided;
    }
    if (auto it = doc.vectors.find("detail_tiling"); it != doc.vectors.end() && it->second.size() >= 2) {
        out_mat.detail_tiling = {it->second[0], it->second[1]};
    }
    const std::pair<const char*, std::array<f32, 3>*> colors[] = {
        {"moss_color", &layer.moss_color},
        {"dust_color", &layer.dust_color},
    };
    for (const auto& [name, dst] : colors) {
        if (auto it = doc.vectors.find(name); it != doc.vectors.end() && it->second.size() >= 3) {
            *dst = {it->second[0], it->second[1], it->second[2]};
        }
    }
    if (t_texture_loader) {
        for (const ResolvedTexture& tex : entry.textures) {
            rhi::TextureHandle& dst =
                tex.slot == TexSlot::DetailAlbedo ? out_mat.detail_albedo_tex : out_mat.detail_normal_tex;
            dst = t_texture_loader(tex.path, tex.srgb);
        }
    }
    if (auto it = doc.vectors.find("base_color"); it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.base_color_factor = {
            it->second[0],
            it->second[1],
            it->second[2],
            it->second.size() >= 4 ? it->second[3] : 1.0f,
        };
    }
    if (auto it = doc.vectors.find("emissive"); it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.emissive_factor = {it->second[0], it->second[1], it->second[2]};
    }
}

} // namespace material_detail

namespace detail {

MaterialTextureLoaderScope::MaterialTextureLoaderScope(MaterialTextureLoader loader)
    : previous_(std::exchange(material_detail::t_texture_loader, std::move(loader))) {}

MaterialTextureLoaderScope::~MaterialTextureLoaderScope() {
    material_detail::t_texture_loader = std::move(previous_);
}

void apply_material_file(const std::filesystem::path& scene_dir,
                         const std::string& mat_rel_path,
                         render::PbrMaterialData& out_mat) {
    if (mat_rel_path.empty()) {
        return;
    }
    std::scoped_lock lock(material_detail::g_cache_mutex);
    if (const auto* entry = material_detail::lookup(scene_dir, mat_rel_path)) {
        material_detail::apply_doc(*entry, out_mat);
    }
}

void advance_material_cache_frame() noexcept {
    material_detail::g_frame.fetch_add(1, std::memory_order_relaxed);
}

u64 material_file_read_count() noexcept {
    return material_detail::g_file_reads.load(std::memory_order_relaxed);
}

} // namespace detail

} // namespace yr::runtime
