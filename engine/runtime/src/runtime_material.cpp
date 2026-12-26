#include "runtime_internal.hpp"

#include "yunreal/asset/dds.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <cmath>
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

/// glTF KHR_texture_transform fields (rotation in radians, counter-clockwise like glTF).
struct UvTransformDoc {
    std::array<f32, 2> offset{0.0f, 0.0f};
    std::array<f32, 2> scale{1.0f, 1.0f};
    f32 rotation = 0.0f;
};

struct MaterialDoc {
    std::string shader = "pbr_deferred";
    std::optional<bool> double_sided;
    /// glTF alphaMode: "OPAQUE" | "MASK" | "BLEND"; absent = the mesh's own mode.
    std::optional<std::string> alpha_mode;
    /// glTF alphaCutoff of MASK, in (0, 1]; absent = the mesh's cutoff, else 0.5.
    std::optional<f32> alpha_cutoff;
    /// Runtime UV transform of every texture slot but the detail layer, on top of TEXCOORD_0.
    std::optional<UvTransformDoc> uv_transform;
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

struct SlotInfo {
    const char* name;
    rhi::TextureHandle render::PbrMaterialData::* target;
    bool srgb; ///< default colour space
};

constexpr SlotInfo kSlots[] = {
    {"albedo", &render::PbrMaterialData::albedo_tex, true},
    {"normal", &render::PbrMaterialData::normal_tex, false},
    {"metallic_roughness", &render::PbrMaterialData::metallic_roughness_tex, false},
    {"emissive", &render::PbrMaterialData::emissive_tex, true},
    {"occlusion", &render::PbrMaterialData::occlusion_tex, false},
    {"detail_albedo", &render::PbrMaterialData::detail_albedo_tex, true},
    {"detail_normal", &render::PbrMaterialData::detail_normal_tex, false},
    {"height", &render::PbrMaterialData::height_tex, false},
};

/// A material texture resolved once at parse time (no filesystem lookups per frame).
struct ResolvedTexture {
    const SlotInfo* slot = nullptr;
    std::filesystem::path path;
    bool srgb = true;
    std::string authored; ///< path as written in the material
    mutable bool failure_reported = false; ///< under g_cache_mutex
};

/// F3 (ECR-G09): parsed `.yun.mat.json` keyed by (scene dir, path). Re-read only when the file's
/// last_write_time changes, checked at most once per frame (advance_material_cache_frame).
enum class AlphaMode : u8 { Opaque, Mask, Blend };

struct CacheEntry {
    std::filesystem::path resolved; ///< empty = unresolved (retried once per frame)
    std::filesystem::file_time_type mtime{};
    bool parsed = false;
    MaterialDoc doc;
    std::optional<AlphaMode> alpha_mode;          ///< validated doc.alpha_mode
    std::optional<f32> alpha_cutoff;              ///< validated doc.alpha_cutoff
    std::optional<std::array<f32, 6>> uv_matrix;  ///< doc.uv_transform as PbrMaterialData::uv_transform
    std::vector<ResolvedTexture> textures;
    std::vector<ai_bridge::AssetWarning> issues; ///< of this file version (slot / path)
    bool missing_reported = false;
    u64 checked_frame = 0;
};

std::mutex g_cache_mutex;
std::unordered_map<std::string, CacheEntry> g_cache;
std::atomic<u64> g_file_reads{0};
std::atomic<u64> g_frame{1};
std::vector<std::string> g_diagnostics; ///< newest kMaxDiagnostics warnings, under g_cache_mutex
constexpr usize kMaxDiagnostics = 64;

void warn_texture(const std::filesystem::path& material, const std::string& what) {
    std::string message = "Material '" + detail::path_to_utf8(material.filename()) + "': " + what;
    log_warn(message);
    if (g_diagnostics.size() >= kMaxDiagnostics) {
        g_diagnostics.erase(g_diagnostics.begin());
    }
    g_diagnostics.push_back(std::move(message));
}

/// Header-level check of a resolved texture: {warning code, reason}, empty = usable by `slot`.
std::pair<std::string, std::string> probe_texture(const std::filesystem::path& path, const SlotInfo& slot,
                                                  bool srgb) {
    std::string extension = detail::path_to_utf8(path.extension());
    std::ranges::transform(extension, extension.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    if (extension != ".dds") {
        return {};
    }
    const auto info = asset::probe_dds(path);
    if (!info) {
        return {"texture_invalid", info.error().message};
    }
    if (info->format == asset::BcFormat::BC5Unorm &&
        (srgb || slot.target == &render::PbrMaterialData::metallic_roughness_tex)) {
        return {"texture_format_mismatch", "BC5 holds only two channels; this slot needs colour"};
    }
    return {};
}

/// glTF T * R * S of a KHR_texture_transform-style UV transform (mesh_loader's bake uses the same).
std::array<f32, 6> uv_matrix_of(const UvTransformDoc& t) {
    const f32 cs = std::cos(t.rotation);
    const f32 sn = std::sin(t.rotation);
    return {cs * t.scale[0], sn * t.scale[1], -sn * t.scale[0], cs * t.scale[1], t.offset[0], t.offset[1]};
}

void reload_entry(CacheEntry& entry, const std::filesystem::path& scene_dir) {
    // A half-written or broken file keeps the last good version on screen.
    std::optional<CacheEntry> previous;
    if (entry.parsed) previous = entry;
    entry.issues.clear();
    entry.parsed = false;
    entry.doc = {};
    entry.alpha_mode.reset();
    entry.alpha_cutoff.reset();
    entry.uv_matrix.reset();
    entry.textures.clear();
    std::ifstream ifs(entry.resolved, std::ios::in | std::ios::binary);
    if (!ifs) {
        entry.mtime = {}; // transiently locked: try again next frame
        return;
    }
    g_file_reads.fetch_add(1, std::memory_order_relaxed);
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(entry.doc, text)) {
        entry.doc = {};
        warn_texture(entry.resolved, previous ? "is not valid material JSON; the last good version stays"
                                              : "is not valid material JSON; mesh defaults are used");
        if (previous) {
            const auto mtime = entry.mtime;
            entry = std::move(*previous);
            entry.mtime = mtime;
        }
        return;
    }
    const auto issue = [&](const std::string& code, const std::string& slot, const std::string& path,
                           const std::string& what) {
        warn_texture(entry.resolved, what);
        entry.issues.push_back({.code = code, .message = what, .material = {}, .slot = slot, .path = path,
                                .entities = {}});
    };
    entry.parsed = true;
    if (const auto& raw_mode = entry.doc.alpha_mode) {
        std::string mode = *raw_mode; // glTF spelling; the material schema's lower case works too
        std::ranges::transform(mode, mode.begin(), [](char c) {
            return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        });
        if (mode == "OPAQUE") {
            entry.alpha_mode = AlphaMode::Opaque;
        } else if (mode == "MASK") {
            entry.alpha_mode = AlphaMode::Mask;
        } else if (mode == "BLEND") {
            entry.alpha_mode = AlphaMode::Blend;
        } else {
            issue("invalid_alpha_mode", {}, {}, "alpha_mode '" + *raw_mode + "' ignored (OPAQUE, MASK or BLEND)");
        }
    }
    if (const auto& cutoff = entry.doc.alpha_cutoff) {
        if (std::isfinite(*cutoff) && *cutoff > 0.0f && *cutoff <= 1.0f) {
            entry.alpha_cutoff = *cutoff;
        } else {
            issue("invalid_alpha_cutoff", {}, {}, "alpha_cutoff must be in (0, 1]; ignored");
        }
    }
    if (const auto& t = entry.doc.uv_transform) {
        const bool finite = std::isfinite(t->offset[0]) && std::isfinite(t->offset[1]) && std::isfinite(t->scale[0]) &&
                            std::isfinite(t->scale[1]) && std::isfinite(t->rotation);
        if (finite && t->scale[0] != 0.0f && t->scale[1] != 0.0f) {
            entry.uv_matrix = uv_matrix_of(*t);
        } else {
            issue("invalid_uv_transform", {}, {}, "uv_transform needs finite values and non-zero scale; ignored");
        }
    }
    for (const auto& [name, raw] : entry.doc.textures) {
        if (std::ranges::none_of(kSlots, [&](const SlotInfo& s) { return name == s.name; })) {
            issue("unknown_texture_slot", name, {}, "unknown texture slot '" + name + "' ignored");
        }
    }
    // Table order, so loads are deterministic.
    for (const SlotInfo& slot : kSlots) {
        const auto it = entry.doc.textures.find(slot.name);
        if (it == entry.doc.textures.end()) {
            continue;
        }
        const auto ref = parse_texture_ref(it->second);
        if (!ref || ref->path.empty()) {
            issue("invalid_texture_ref", slot.name, {}, std::string("texture '") + slot.name + "' has no usable path");
            continue;
        }
        if (ref->path.starts_with("rtt://")) { // item 195: diegetic screen texture, resolved per frame
            entry.textures.push_back({.slot = &slot, .path = detail::path_from_utf8(ref->path), .srgb = false,
                                      .authored = ref->path});
            continue;
        }
        std::filesystem::path tex_path = detail::resolve_scene_asset_path(scene_dir, ref->path);
        if (tex_path.empty()) {
            // Self-contained asset folders (the generated-asset bridge) name files next to the material.
            std::error_code sibling_ec;
            const auto sibling = entry.resolved.parent_path() / detail::path_from_utf8(ref->path);
            if (std::filesystem::is_regular_file(sibling, sibling_ec)) {
                tex_path = sibling.lexically_normal();
            }
        }
        if (tex_path.empty()) {
            issue("texture_not_found", slot.name, ref->path,
                  std::string("texture '") + slot.name + "' not found: " + ref->path);
            continue;
        }
        const bool srgb = ref->color_space.empty() ? slot.srgb : ref->color_space == "srgb";
        if (const auto [code, why] = probe_texture(tex_path, slot, srgb); !code.empty()) {
            issue(code, slot.name, ref->path,
                  std::string("texture '") + slot.name + "' rejected (" + why + "): " + ref->path);
            continue;
        }
        entry.textures.push_back({.slot = &slot, .path = std::move(tex_path), .srgb = srgb,
                                  .authored = ref->path});
    }
}

/// The cache entry of `mat_rel_path`, validated against the file once per frame.
const CacheEntry& lookup(const std::filesystem::path& scene_dir, const std::string& mat_rel_path) {
    const u64 frame = g_frame.load(std::memory_order_relaxed);
    // Called for every drawn part every frame (g_cache_mutex held): the key is rebuilt in a reused
    // buffer and the scene directory converted to UTF-8 only when it changes, so a hit allocates nothing.
    thread_local std::filesystem::path::string_type t_dir_native;
    thread_local std::string t_dir_utf8;
    thread_local std::string t_key;
    if (scene_dir.native() != t_dir_native) {
        t_dir_native = scene_dir.native();
        t_dir_utf8 = detail::path_to_utf8(scene_dir);
    }
    t_key.assign(t_dir_utf8);
    t_key.push_back('\n');
    t_key += mat_rel_path;
    CacheEntry& entry = g_cache[t_key];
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
            if (!entry.missing_reported) {
                entry.missing_reported = true;
                warn_texture(detail::path_from_utf8(mat_rel_path), "file not found; mesh defaults are used");
            }
            entry.resolved.clear(); // deleted or moved: resolve again next frame
            entry.mtime = {};
            entry.parsed = false;
        } else if (mtime != entry.mtime) {
            // A broken file is parsed (and warned about) once per version, not every frame.
            entry.mtime = mtime;
            reload_entry(entry, scene_dir);
        }
    }
    return entry;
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
    if (auto it = doc.scalars.find("pixel_depth_offset"); it != doc.scalars.end()) {
        out_mat.pixel_depth_offset = it->second != 0.0f;
    }
    if (auto it = doc.scalars.find("height_puddles"); it != doc.scalars.end()) {
        out_mat.height_puddles = it->second != 0.0f;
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
        {"ssr_reflection", &out_mat.ssr_reflection},
        {"env_reflection", &out_mat.env_reflection},
        {"per_instance_variation", &out_mat.per_instance_variation},
        // ECR-G09 material layering.
        {"moss_amount", &layer.moss_amount},
        {"dust_amount", &layer.dust_amount},
        {"wetness", &layer.wetness},
        {"moss_roughness", &layer.moss_roughness},
        {"dust_roughness", &layer.dust_roughness},
        {"up_threshold", &layer.up_threshold},
        {"curvature_strength", &layer.curvature_strength},
        // 2.5-B2 extended surface: parallax occlusion over the height map, terrain blend.
        {"parallax_depth_m", &out_mat.parallax_depth_m},
        {"parallax_steps", &out_mat.parallax_steps},
        {"terrain_blend_height_m", &out_mat.terrain_blend_height_m},
        {"terrain_blend_depth", &out_mat.terrain_blend_depth},
        {"terrain_blend_normal", &out_mat.terrain_blend_normal},
        {"terrain_blend_up_bias", &out_mat.terrain_blend_up_bias},
        // Item 176: share of the scene surface finish; interior mapping of window glass.
        {"surface_detail", &out_mat.surface_detail},
        {"interior_depth", &out_mat.interior_depth},
        {"interior_seed", &out_mat.interior_seed},
        {"interior_light", &out_mat.interior_light},
        {"interior_curtains", &out_mat.interior_curtains},
        {"interior_brightness", &out_mat.interior_brightness},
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
    const std::pair<const char*, std::array<f32, 2>*> pairs[] = {
        {"interior_room_size", &out_mat.interior_room_size},
        {"interior_room_offset", &out_mat.interior_room_offset},
    };
    for (const auto& [name, dst] : pairs) {
        if (auto it = doc.vectors.find(name); it != doc.vectors.end() && it->second.size() >= 2) {
            *dst = {it->second[0], it->second[1]};
        }
    }
    const std::pair<const char*, std::array<f32, 3>*> colors[] = {
        {"moss_color", &layer.moss_color},
        {"dust_color", &layer.dust_color},
        {"interior_light_color", &out_mat.interior_light_color},
    };
    for (const auto& [name, dst] : colors) {
        if (auto it = doc.vectors.find(name); it != doc.vectors.end() && it->second.size() >= 3) {
            *dst = {it->second[0], it->second[1], it->second[2]};
        }
    }
    if (t_texture_loader) {
        // Item 191: the base colour of an alpha-tested material (as resolved below) gets cutout mips.
        const bool cutout = entry.alpha_mode ? *entry.alpha_mode != AlphaMode::Opaque
                                             : detail::is_cutout_material(out_mat.alpha_cutoff, out_mat.transparent);
        for (const ResolvedTexture& tex : entry.textures) {
            const bool albedo = tex.slot->target == &render::PbrMaterialData::albedo_tex;
            const rhi::TextureHandle handle = t_texture_loader(tex.path, tex.srgb, cutout && albedo);
            if (!handle.is_valid()) { // keep the mesh's own texture
                if (!tex.failure_reported) {
                    tex.failure_reported = true;
                    warn_texture(entry.resolved, std::string("texture '") + tex.slot->name +
                                                     "' failed to load: " + detail::path_to_utf8(tex.path));
                }
                continue;
            }
            out_mat.*(tex.slot->target) = handle;
            // An emissive map needs a factor to show; vectors.emissive below still wins.
            if (tex.slot->target == &render::PbrMaterialData::emissive_tex &&
                out_mat.emissive_factor == std::array<f32, 3>{0.0f, 0.0f, 0.0f}) {
                out_mat.emissive_factor = {1.0f, 1.0f, 1.0f};
            }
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
    if (entry.uv_matrix) {
        out_mat.uv_transform = *entry.uv_matrix;
    }
    // glTF alphaMode last: it wins over scalars.transparent and decides what base_color alpha means.
    if (entry.alpha_mode == AlphaMode::Opaque) {
        out_mat.alpha_cutoff = 0.0f;
        out_mat.transparent = false;
        out_mat.base_color_factor[3] = 1.0f; // OPAQUE ignores alpha
    } else if (entry.alpha_mode == AlphaMode::Mask) {
        out_mat.alpha_cutoff = entry.alpha_cutoff.value_or(out_mat.alpha_cutoff > 0.0f ? out_mat.alpha_cutoff : 0.5f);
        out_mat.transparent = false;
    } else if (entry.alpha_mode == AlphaMode::Blend) {
        out_mat.alpha_cutoff = 0.0f;
        out_mat.transparent = true;
    } else if (entry.alpha_cutoff && out_mat.alpha_cutoff > 0.0f) {
        out_mat.alpha_cutoff = *entry.alpha_cutoff; // retunes the mesh's own MASK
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
    if (const auto& entry = material_detail::lookup(scene_dir, mat_rel_path); entry.parsed) {
        material_detail::apply_doc(entry, out_mat);
    }
}

std::vector<MaterialTextureUse> material_texture_uses(const std::filesystem::path& scene_dir,
                                                      const std::string& mat_rel_path) {
    std::vector<MaterialTextureUse> out;
    if (mat_rel_path.empty()) return out;
    std::scoped_lock lock(material_detail::g_cache_mutex);
    const material_detail::CacheEntry& entry = material_detail::lookup(scene_dir, mat_rel_path);
    if (!entry.parsed) return out;
    // A cutout mode inherited from the mesh is unknown here: such a base colour loads on first use.
    const auto transparent = entry.doc.scalars.find("transparent");
    const bool cutout = entry.alpha_mode ? *entry.alpha_mode != material_detail::AlphaMode::Opaque
                                         : transparent != entry.doc.scalars.end() && transparent->second != 0.0f;
    for (const material_detail::ResolvedTexture& tex : entry.textures) {
        if (path_to_utf8(tex.path).starts_with("rtt:")) continue; // diegetic screen, not a file
        out.push_back({.path = tex.path, .srgb = tex.srgb,
                       .cutout = cutout && tex.slot->target == &render::PbrMaterialData::albedo_tex});
    }
    return out;
}

std::vector<ai_bridge::AssetWarning> material_warnings(
    const std::filesystem::path& scene_dir, const std::string& mat_rel_path,
    const std::function<bool(const std::filesystem::path&, bool)>& load_failed) {
    std::scoped_lock lock(material_detail::g_cache_mutex);
    const material_detail::CacheEntry& entry = material_detail::lookup(scene_dir, mat_rel_path);
    std::vector<ai_bridge::AssetWarning> out;
    if (entry.resolved.empty()) {
        out.push_back({.code = "material_not_found", .message = "material file not found: " + mat_rel_path,
                       .material = {}, .slot = {}, .path = mat_rel_path, .entities = {}});
    } else if (!entry.parsed) {
        out.push_back({.code = "material_parse_error", .message = "material is not valid JSON: " + mat_rel_path,
                       .material = {}, .slot = {}, .path = mat_rel_path, .entities = {}});
    } else {
        out = entry.issues;
        for (const auto& tex : entry.textures) {
            if (load_failed(tex.path, tex.srgb)) {
                out.push_back({.code = "texture_load_failed",
                               .message = std::string("texture '") + tex.slot->name + "' failed to load: " + tex.authored,
                               .material = {}, .slot = tex.slot->name, .path = tex.authored, .entities = {}});
            }
        }
    }
    for (auto& warning : out) warning.material = mat_rel_path;
    return out;
}

void advance_material_cache_frame() noexcept {
    material_detail::g_frame.fetch_add(1, std::memory_order_relaxed);
}

std::vector<std::string> material_diagnostics() {
    std::scoped_lock lock(material_detail::g_cache_mutex);
    return material_detail::g_diagnostics;
}

std::vector<std::filesystem::path> material_files() {
    std::scoped_lock lock(material_detail::g_cache_mutex);
    std::vector<std::filesystem::path> out;
    for (const auto& [key, entry] : material_detail::g_cache) {
        if (!entry.resolved.empty()) out.push_back(entry.resolved);
    }
    return out;
}

std::string check_material_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return "cannot read the file";
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    material_detail::MaterialDoc doc;
    if (const auto error = glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, text)) {
        return glz::format_error(error, text);
    }
    return {};
}

void invalidate_material_cache() {
    std::scoped_lock lock(material_detail::g_cache_mutex);
    material_detail::g_cache.clear();
}

u64 material_file_read_count() noexcept {
    return material_detail::g_file_reads.load(std::memory_order_relaxed);
}

} // namespace detail

} // namespace yr::runtime
