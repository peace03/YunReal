// ECR-G01/G02 runtime terrain: loads the Terrain heightmap (shared by the renderer and the physics
// heightfield provider), builds the layer Texture2DArrays and hands PbrTerrainData to the pipeline.
#include "runtime_internal.hpp"
#include "yunreal/core/profile.hpp"

#include "yunreal/asset/heightmap.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <execution>

namespace yr::runtime {

namespace detail {

std::filesystem::path resolve_terrain_asset(const std::filesystem::path& scene_dir, std::string_view key) {
    std::filesystem::path path = resolve_scene_asset_path(scene_dir, key);
    return path.empty() ? path_from_utf8(key) : path;
}

namespace {

[[nodiscard]] std::string stamp_files(const std::filesystem::path& scene_dir, const std::vector<std::string>& keys) {
    std::string stamp;
    for (const auto& k : keys) {
        if (k.empty()) continue;
        const std::filesystem::path p = resolve_terrain_asset(scene_dir, k);
        std::error_code ec, ec2;
        const auto mtime = std::filesystem::last_write_time(p, ec);
        const auto size = std::filesystem::file_size(p, ec2);
        stamp += (ec || ec2) ? std::string("|-")
                             : '|' + std::to_string(mtime.time_since_epoch().count()) + ':' + std::to_string(size);
    }
    return stamp;
}

} // namespace

const std::string& file_stamp(FileStampCache& cache, const std::filesystem::path& scene_dir,
                              const std::vector<std::string>& keys, bool background) {
    std::string joined = path_to_utf8(scene_dir);
    for (const auto& k : keys) joined += '|' + k;
    const auto now = std::chrono::steady_clock::now();
    if (joined != cache.keys) {
        cache.pending = {}; // a stale check belongs to the old keys (joins it)
        cache.keys = std::move(joined);
        cache.checked = now;
        cache.stamp = stamp_files(scene_dir, keys);
    } else if (cache.pending.valid()) {
        if (cache.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            cache.stamp = cache.pending.get();
        }
    } else if (now - cache.checked >= FileStampCache::kFileStampInterval) {
        cache.checked = now;
        if (background) {
            cache.pending = std::async(std::launch::async, stamp_files, scene_dir, keys);
        } else {
            cache.stamp = stamp_files(scene_dir, keys);
        }
    }
    return cache.stamp;
}

Result<std::vector<f32>> load_terrain_heights(const std::filesystem::path& scene_dir, const ecs::Terrain& terrain) {
    if (terrain.heightmap.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Terrain.heightmap is empty.");
    }
    if (!std::isfinite(terrain.height_scale) || !std::isfinite(terrain.height_offset)) {
        return make_error(ErrorCode::InvalidArgument, "Terrain height scale/offset must be finite.");
    }
    auto map = asset::load_heightmap(resolve_terrain_asset(scene_dir, terrain.heightmap), terrain.heightmap_width,
                                     terrain.heightmap_height);
    if (!map) {
        return std::unexpected(map.error());
    }
    std::vector<f32> heights = std::move(map->values);
    for (f32& h : heights) {
        h = terrain.height_offset + terrain.height_scale * h;
    }
    return heights;
}

bool terrain_use_bc(bool requested, bool supported, bool& warned) {
    if (requested && !supported && !warned) {
        log_warn("Terrain compress_layers ignored: the GPU has no BC texture formats (layers stay RGBA8).");
        warned = true;
    }
    return requested && supported;
}

} // namespace detail

namespace {

constexpr std::array<u8, 4> kDefaultAlbedo{128, 128, 128, 128}; // mid grey, mid height
constexpr std::array<u8, 4> kDefaultNormal{128, 128, 255, 255};
constexpr std::array<u8, 4> kDefaultOrm{255, 230, 0, 255};     // no occlusion, rough, dielectric

[[nodiscard]] bool identity_transform(const ecs::Transform& tr) noexcept {
    for (int i = 0; i < 3; ++i) {
        if (!(std::abs(tr.rotation_euler_deg[i]) < 1e-4f) || !(std::abs(tr.scale[i] - 1.0f) < 1e-4f) ||
            !std::isfinite(tr.position[i])) {
            return false;
        }
    }
    return true;
}

/// GPU assets depend only on these inputs; material scalars are refreshed every frame.
/// No entity id: scene.patch recreates every entity (new ids) without changing any of them.
[[nodiscard]] std::string asset_signature(const std::filesystem::path& scene_dir, const ecs::Terrain& t) { // terrain_signature()
    std::string s = detail::path_to_utf8(scene_dir) + '|' + t.heightmap + '|' +
                    std::to_string(t.heightmap_width) + 'x' + std::to_string(t.heightmap_height) + '|' +
                    std::to_string(t.height_scale) + '|' + std::to_string(t.height_offset) + '|' + t.macro_albedo +
                    '|' + t.virtual_texture_pack + '|' + t.macro_normal + (t.compress_layers ? "|bc" : "");
    if (!t.control_map.empty()) s += "|control:" + t.control_map; // item 213 (absent = signature unchanged)
    for (const auto& m : t.splatmaps) s += '|' + m;
    for (const auto& l : t.layers) s += '|' + l.albedo + ',' + l.normal + ',' + l.orm + ',' + l.height;
    return s;
}

/// Every file the builder reads (the content stamp joins the signature).
[[nodiscard]] std::vector<std::string> asset_files(const ecs::Terrain& t) {
    std::vector<std::string> keys{t.heightmap, t.macro_albedo, t.macro_normal, t.virtual_texture_pack};
    if (!t.control_map.empty()) keys.push_back(t.control_map);
    keys.insert(keys.end(), t.splatmaps.begin(), t.splatmaps.end());
    for (const auto& l : t.layers) keys.insert(keys.end(), {l.albedo, l.normal, l.orm, l.height});
    return keys;
}

class TerrainBuilder {
public:
    TerrainBuilder(TerrainCpu& out, const std::filesystem::path& scene_dir, bool compress_layers)
        : out_(out), scene_dir_(scene_dir), compress_layers_(compress_layers) {}

    rhi::TextureHandle heights(const std::vector<f32>& values, u32 w, u32 d) {
        return single(values, {.width = w, .height = d, .format = rhi::Format::R32_FLOAT, .debug_name = "terrain_heights"});
    }

    /// Item 213 control map: R32_UINT, one texel per height sample, no mips (Load only).
    rhi::TextureHandle control(const std::vector<u32>& texels, u32 w, u32 d) {
        return single(texels, {.width = w, .height = d, .format = rhi::Format::R32_UINT, .debug_name = "terrain_control_map"});
    }

    Result<asset::ImageRgba8> image(std::string_view key) {
        auto img = asset::load_image_rgba8(detail::path_to_utf8(detail::resolve_terrain_asset(scene_dir_, key)));
        if (!img) return std::unexpected(img.error());
        return img;
    }

    /// Single 2D texture with a full mip chain (splat maps: linear, macro albedo: sRGB).
    Result<rhi::TextureHandle> texture(std::string_view key, bool srgb) {
        auto img = image(key);
        if (!img) return std::unexpected(img.error());
        return record_array({asset::generate_mip_chain(*img, srgb)}, srgb, "terrain_texture");
    }

    /// One Texture2DArray slice per layer (>= 2 slices so the view stays an array).
    rhi::TextureHandle layer_array(std::vector<asset::ImageRgba8> slices, bool srgb, const char* name) {
        while (slices.size() < 2u) slices.push_back(slices.back());
        std::vector<std::vector<asset::ImageRgba8>> mips;
        for (const auto& s : slices) mips.push_back(asset::generate_mip_chain(s, srgb));
        const u64 before = out_.bytes;
        const auto tex = record_array(std::move(mips), srgb, name, compress_layers_);
        out_.layer_bytes += out_.bytes - before;
        return tex;
    }

private:
    /// Handle of the texture recorded last: its index in TerrainCpu::textures (remapped after the upload).
    rhi::TextureHandle record(TerrainCpu::Texture tex) {
        for (const auto& u : tex.uploads) out_.bytes += u.bytes.size();
        out_.textures.push_back(std::move(tex));
        return {.index = static_cast<u32>(out_.textures.size() - 1u), .generation = 1u};
    }

    template <class T>
    rhi::TextureHandle single(const std::vector<T>& texels, rhi::TextureDesc desc) {
        const auto* p = reinterpret_cast<const u8*>(texels.data());
        TerrainCpu::Texture tex{.desc = std::move(desc), .uploads = {}};
        tex.uploads.push_back({.bytes = std::vector<u8>(p, p + texels.size() * sizeof(T))});
        return record(std::move(tex));
    }

    /// `compress`: the sRGB array (albedo + height in alpha) as BC3, the linear ones (normal, ORM) as BC1.
    // ponytail: BC1 normals band slightly; BC5 + z reconstruction in the shader if that shows.
    rhi::TextureHandle record_array(std::vector<std::vector<asset::ImageRgba8>> slices, bool srgb, const char* name,
                                    bool compress = false) {
        const auto& base = slices.front().front();
        const rhi::Format format = compress ? (srgb ? rhi::Format::BC3_SRGB : rhi::Format::BC1_UNORM)
                                            : (srgb ? rhi::Format::RGBA8_SRGB : rhi::Format::RGBA8_UNORM);
        TerrainCpu::Texture tex{.desc = {.width = base.width, .height = base.height,
                                         .mip_levels = static_cast<u32>(slices.front().size()),
                                         .format = format,
                                         .debug_name = name,
                                         .array_size = slices.size() > 1u ? static_cast<u32>(slices.size()) : 1u},
                                .uploads = {}};
        std::vector<std::vector<std::vector<u8>>> blocks(compress ? slices.size() : 0u);
        std::for_each(std::execution::par, blocks.begin(), blocks.end(), [&](std::vector<std::vector<u8>>& out) {
            const auto& chain = slices[static_cast<usize>(&out - blocks.data())];
            for (const auto& level : chain) out.push_back(asset::encode_bc(level, srgb));
        });
        for (u32 s = 0; s < slices.size(); ++s) {
            for (u32 level = 0; level < slices[s].size(); ++level) {
                tex.uploads.push_back({.bytes = std::move(compress ? blocks[s][level] : slices[s][level].pixels),
                                       .level = level, .slice = s});
            }
        }
        return record(std::move(tex));
    }

    TerrainCpu& out_;
    const std::filesystem::path& scene_dir_;
    bool compress_layers_ = false;
};

[[nodiscard]] asset::ImageRgba8 solid(u32 res, std::array<u8, 4> c) {
    asset::ImageRgba8 img{.width = res, .height = res};
    img.pixels.resize(static_cast<usize>(res) * res * 4u);
    for (usize i = 0; i < img.pixels.size(); ++i) img.pixels[i] = c[i % 4u];
    return img;
}

/// Square `res` slice of a layer texture: a solid `fallback` when absent (width 0), the image itself
/// when it already is res x res (unchanged bytes), else resampled.
[[nodiscard]] asset::ImageRgba8 fit_layer(asset::ImageRgba8& img, u32 res, std::array<u8, 4> fallback) {
    if (img.width == 0u) return solid(res, fallback);
    if (img.width == res && img.height == res) return std::move(img);
    return asset::resize_rgba8(img, res, res);
}

Result<render::PbrTerrainData> build_terrain(TerrainBuilder& b, const std::filesystem::path& scene_dir,
                                             const ecs::Terrain& t) {
    const bool control = !t.control_map.empty(); // item 213: up to 32 layers, splat maps ignored
    const usize max_layers = control ? render::PbrTerrainData::kMaxControlLayers : render::PbrTerrainData::kMaxLayers;
    if (t.layers.empty() || t.layers.size() > max_layers || t.splatmaps.size() > 2u) {
        return make_error(ErrorCode::InvalidArgument,
                          "Terrain needs 1-8 layers (1-32 with control_map) and at most 2 splat maps.");
    }
    YR_PROFILE_ZONE(zone_heights, "terrain_heights");
    auto values = detail::load_terrain_heights(scene_dir, t);
    if (!values) return std::unexpected(values.error());
    render::PbrTerrainData d{.width = t.heightmap_width, .depth = t.heightmap_height};
    const auto [mn, mx] = std::minmax_element(values->begin(), values->end());
    d.min_height = *mn;
    d.max_height = *mx;
    d.heights = b.heights(*values, d.width, d.depth);
    zone_heights.end();

    // Layer textures may differ in size: every slice of the three Texture2DArrays is resampled to the
    // largest side among them (4 px when all are defaults); same-size square textures upload unchanged.
    YR_PROFILE_ZONE(zone_layers, "terrain_layer_decode");
    std::vector<std::array<asset::ImageRgba8, 4>> src(t.layers.size()); // albedo, normal, orm, height
    u32 res = 0;
    for (usize i = 0; i < t.layers.size(); ++i) {
        const auto& l = t.layers[i];
        const std::array<const std::string*, 4> keys{&l.albedo, &l.normal, &l.orm, &l.height};
        for (usize k = 0; k < keys.size(); ++k) {
            if (keys[k]->empty()) continue;
            auto img = b.image(*keys[k]);
            if (!img) return std::unexpected(img.error());
            res = std::max({res, img->width, img->height});
            src[i][k] = std::move(*img);
        }
    }
    res = res == 0u ? 4u : res;
    std::vector<asset::ImageRgba8> albedo, normal, orm;
    for (auto& s : src) {
        asset::ImageRgba8 a = fit_layer(s[0], res, kDefaultAlbedo);
        if (s[3].width != 0u) {
            const asset::ImageRgba8 h = fit_layer(s[3], res, kDefaultAlbedo);
            for (usize i = 0; i < a.pixels.size(); i += 4u) a.pixels[i + 3u] = h.pixels[i]; // height -> alpha
        }
        albedo.push_back(std::move(a));
        normal.push_back(fit_layer(s[1], res, kDefaultNormal));
        orm.push_back(fit_layer(s[2], res, kDefaultOrm));
    }
    zone_layers.end();
    YR_PROFILE_ZONE(zone_arrays, "terrain_layer_encode");
    d.layer_albedo_height = b.layer_array(std::move(albedo), true, "terrain_layer_albedo_height");
    d.layer_normal = b.layer_array(std::move(normal), false, "terrain_layer_normal");
    d.layer_orm = b.layer_array(std::move(orm), false, "terrain_layer_orm");
    zone_arrays.end();
    YR_PROFILE_ZONE(zone_maps, "terrain_maps");
    if (control) {
        auto map = detail::load_terrain_control(scene_dir, t);
        if (!map) return std::unexpected(map.error());
        if (map->max_layer >= t.layers.size()) {
            log_warn("Terrain control_map references layer " + std::to_string(map->max_layer) + " of " +
                     std::to_string(t.layers.size()) + " (missing layers are skipped).");
        }
        d.control_map = b.control(map->texels, d.width, d.depth);
        d.control_holes = map->has_holes;
    }
    for (usize i = 0; !control && i < t.splatmaps.size(); ++i) {
        auto s = b.texture(t.splatmaps[i], false);
        if (!s) return std::unexpected(s.error());
        d.splatmaps[i] = *s;
    }
    if (!t.macro_albedo.empty()) {
        auto m = b.texture(t.macro_albedo, true);
        if (!m) return std::unexpected(m.error());
        d.macro_albedo = *m;
    }
    if (!t.macro_normal.empty()) {
        // Optional detail: a failed load is warned (once per asset signature) and skipped.
        if (auto m = b.texture(t.macro_normal, false); m) {
            d.macro_normal = *m;
        } else {
            log_warn("Terrain macro_normal skipped (" + describe(m.error()) + ")");
        }
    }
    for (const auto& l : t.layers) {
        const f32 density = render::terrain::detail_texels_per_meter(res, l.tiling_m);
        if (density < 1024.0f) {
            log_warn("Terrain layer detail density " + std::to_string(density) + " px/m is below 1024 px/m.");
            break;
        }
    }
    return d;
}

/// SVT streamer of Terrain.virtual_texture_pack; nullptr (macro_albedo fallback) when it fails.
std::unique_ptr<vt::VtStreamer> open_terrain_vt(rhi::IRhiDevice& device, const std::filesystem::path& scene_dir,
                                                std::string_view key) {
    auto source = vt::VtPageSource::open_file(detail::resolve_terrain_asset(scene_dir, key));
    auto streamer = std::make_unique<vt::VtStreamer>();
    Result<void> started = source ? streamer->init(device, *source) : Result<void>(std::unexpected(source.error()));
    if (started) return streamer;
    log_warn("Terrain virtual texture disabled (" + describe(started.error()) + ")");
    return nullptr;
}

} // namespace

std::string detail::terrain_signature(const std::filesystem::path& scene_dir, const ecs::Terrain& t) {
    return asset_signature(scene_dir, t);
}

Result<TerrainCpu> detail::prepare_terrain_cpu(const std::filesystem::path& scene_dir, const ecs::Terrain& t, bool bc) {
    TerrainCpu out;
    TerrainBuilder builder(out, scene_dir, bc);
    auto data = build_terrain(builder, scene_dir, t);
    if (!data) return std::unexpected(data.error());
    out.data = *data;
    return out;
}

Result<bool> EngineRuntime::Impl::upload_terrain_step(TerrainPrefetch& p) {
    if (p.uploaded) return true;
    if (!p.cpu || !*p.cpu) return make_error(ErrorCode::InvalidArgument, "Terrain is not prepared.");
    TerrainCpu& c = **p.cpu;
    if (c.next_texture < c.textures.size()) {
        TerrainCpu::Texture& tex = c.textures[c.next_texture];
        if (c.next_upload == 0u) {
            auto created = device->create_texture(tex.desc);
            if (!created) return std::unexpected(created.error());
            p.owned.push_back(*created);
        }
        TerrainCpu::Upload& u = tex.uploads[c.next_upload];
        if (auto r = device->upload_texture_slice(p.owned.back(), u.bytes, u.level, u.slice); !r) {
            return std::unexpected(r.error());
        }
        u.bytes = {}; // staged by the device
        if (++c.next_upload == tex.uploads.size()) {
            ++c.next_texture;
            c.next_upload = 0;
        }
        return false;
    }
    render::PbrTerrainData& d = c.data;
    for (rhi::TextureHandle* h : {&d.heights, &d.control_map, &d.splatmaps[0], &d.splatmaps[1], &d.layer_albedo_height,
                                  &d.layer_normal, &d.layer_orm, &d.macro_albedo, &d.macro_normal}) {
        if (h->is_valid()) *h = p.owned[h->index];
    }
    p.uploaded = true;
    return true;
}

void EngineRuntime::Impl::destroy_terrain_gpu() {
    rendered_terrain.reset();
    pbr_pipeline.set_terrain(std::nullopt);
    if (device && (!terrain_gpu.owned.empty() || terrain_gpu.vt)) {
        device->wait_idle(); // textures may still be referenced by frames in flight
        for (const auto t : terrain_gpu.owned) device->destroy_texture(t);
        if (terrain_gpu.vt) terrain_gpu.vt->destroy(*device);
    }
    terrain_gpu = {};
}

void EngineRuntime::Impl::update_terrain_render() {
    const ecs::Transform* tr = nullptr;
    const ecs::Terrain* terrain = nullptr;
    u64 entity = 0;
    std::vector<u64> extras; // ignored this frame; replaces the warned list so it never outgrows the scene
    // ponytail: one rendered terrain (the first); tile multiple heightmaps when worlds need it.
    world.raw().each([&](flecs::entity e, const ecs::Transform& t, const ecs::Terrain& c) {
        if (terrain == nullptr) {
            tr = &t;
            terrain = &c;
            entity = e.id();
            return;
        }
        extras.push_back(e.id());
        if (std::ranges::find(warned_extra_terrains, e.id()) == warned_extra_terrains.end()) {
            log_warn("Terrain on entity '" + std::string(e.name().c_str() ? e.name().c_str() : "") + "' (id " +
                     std::to_string(e.id()) + ") ignored: only one Terrain is rendered (entity id " +
                     std::to_string(entity) + ").");
        }
    });
    warned_extra_terrains = std::move(extras);
    if (terrain == nullptr || !device) {
        if (!terrain_gpu.signature.empty()) destroy_terrain_gpu();
        return;
    }
    const std::string signature = asset_signature(active_scene_dir, *terrain) + '#' +
                                  detail::file_stamp(terrain_files, active_scene_dir, asset_files(*terrain),
                                                     config.background_file_checks);
    if (signature != terrain_gpu.signature) {
        destroy_terrain_gpu();
        terrain_gpu.signature = signature;
        ++terrain_build_count;
        const bool bc = detail::terrain_use_bc(terrain->compress_layers, device->capabilities().bc_compression_supported,
                                               warned_terrain_bc);
        // Item 236: a level transition prepared (and mostly uploaded) this terrain already.
        std::shared_ptr<TerrainPrefetch> pre = std::move(terrain_prefetch);
        terrain_prefetch.reset();
        if (!pre || !pre->cpu || pre->signature != asset_signature(active_scene_dir, *terrain)) {
            if (pre) {
                device->wait_idle();
                for (const auto t : pre->owned) device->destroy_texture(t);
            }
            pre = std::make_shared<TerrainPrefetch>();
            pre->cpu = detail::prepare_terrain_cpu(active_scene_dir, *terrain, bc);
        }
        Result<void> built;
        if (!*pre->cpu) built = std::unexpected(pre->cpu->error());
        while (built && !pre->uploaded) {
            if (auto step = upload_terrain_step(*pre); !step) built = std::unexpected(step.error());
        }
        terrain_gpu.owned = std::move(pre->owned);
        if (built) {
            const TerrainCpu& cpu = **pre->cpu;
            terrain_gpu.data = cpu.data;
            terrain_gpu.texture_bytes = cpu.bytes;
            if (!terrain->virtual_texture_pack.empty()) {
                terrain_gpu.vt = open_terrain_vt(*device, active_scene_dir, terrain->virtual_texture_pack);
            }
            // ponytail: SVT counts its page cache only (the indirection mips are a few hundred KB at most).
            const u64 vt_bytes = terrain_gpu.vt ? u64{terrain_gpu.vt->capacity()} * render::terrain_vt::kPagePayload *
                                                      render::terrain_vt::kPagePayload * 4u
                                                : 0u;
            terrain_gpu.texture_bytes += vt_bytes;
            char line[192];
            std::snprintf(line, sizeof(line), "Terrain GPU textures: %.1f MiB (layer arrays %.1f MiB %s, SVT cache %.1f MiB)",
                          static_cast<f64>(terrain_gpu.texture_bytes) / 1048576.0,
                          static_cast<f64>(cpu.layer_bytes) / 1048576.0,
                          bc ? "BC3/BC1" : "RGBA8", static_cast<f64>(vt_bytes) / 1048576.0);
            log_info(line);
        } else {
            log_warn("Terrain not rendered (" + describe(built.error()) + ")"); // once per signature
            // Free textures created before the failing step; keep the signature so it is not retried.
            std::string failed = std::move(terrain_gpu.signature);
            destroy_terrain_gpu();
            terrain_gpu.signature = std::move(failed);
        }
    }
    if (!terrain_gpu.data || !terrain->visible) {
        rendered_terrain.reset();
        pbr_pipeline.set_terrain(std::nullopt);
        return;
    }
    if (!identity_transform(*tr) || !std::isfinite(terrain->sample_spacing_m) || !(terrain->sample_spacing_m > 0.0f)) {
        if (!terrain_gpu.warned_transform) {
            log_warn("Terrain not rendered: Transform must have a finite position, no rotation and unit scale, "
                     "and sample_spacing_m must be > 0.");
            terrain_gpu.warned_transform = true;
        }
        rendered_terrain.reset();
        pbr_pipeline.set_terrain(std::nullopt);
        return;
    }
    render::PbrTerrainData d = *terrain_gpu.data;
    d.origin = tr->position;
    d.sample_spacing_m = terrain->sample_spacing_m;
    d.layer_count = static_cast<u32>(terrain->layers.size());
    for (usize i = 0; i < std::min(terrain->layers.size(), d.layer_tiling_m.size()); ++i) {
        d.layer_tiling_m[i] = terrain->layers[i].tiling_m;
    }
    for (usize i = 0; i < std::min(terrain->layers.size(), d.control_tiling_m.size()); ++i) {
        d.control_tiling_m[i] = terrain->layers[i].tiling_m; // item 213 (read only with a control map)
    }
    d.cliff_layer = terrain->cliff_layer;
    d.cliff_slope_threshold = terrain->cliff_slope_threshold;
    d.blend_depth = terrain->blend_depth;
    d.detail_fade_start_m = terrain->detail_fade_start_m;
    d.detail_fade_end_m = terrain->detail_fade_end_m;
    d.macro_tint_strength = std::isfinite(terrain->macro_tint_strength) ? terrain->macro_tint_strength : 0.0f;
    d.macro_tint_blur_m = std::isfinite(terrain->macro_tint_blur_m) ? terrain->macro_tint_blur_m : 0.0f;
    d.anti_tiling = terrain->anti_tiling;
    d.macro_normal_strength = terrain->macro_normal_strength;
    d.steep_detail_tiling_m = terrain->steep_detail_tiling_m;
    d.steep_detail_strength = terrain->steep_detail_strength;
    d.hole_count = 0;
    static_assert(render::PbrTerrainData::kMaxHoles == ecs::kMaxTerrainHoles);
    for (const ecs::TerrainHole& h : terrain->holes) {
        if (!ecs::terrain_hole_valid(h) || d.hole_count == render::PbrTerrainData::kMaxHoles) {
            if (!terrain_gpu.warned_holes) {
                log_warn("Terrain hole skipped: needs finite min < max, at most " +
                         std::to_string(render::PbrTerrainData::kMaxHoles) + " holes.");
                terrain_gpu.warned_holes = true;
            }
            continue;
        }
        d.holes[d.hole_count++] = {h.min[0], h.min[1], h.max[0], h.max[1]};
    }
    d.clipmap_cell_m = terrain->clipmap_cell_m;
    d.clipmap_levels = std::clamp(terrain->clipmap_levels, 1u, render::terrain::kMaxLevels);
    d.cast_shadows = terrain->cast_shadows;
    if (terrain_gpu.vt) {
        // Feedback from frames that already finished on the GPU; never waits.
        terrain_gpu.vt->update(*device, pbr_pipeline.take_terrain_vt_feedback(*device));
        terrain_gpu.vt->apply(d);
    }
    rendered_terrain = d;
    pbr_pipeline.set_terrain(d);
}

namespace detail {

Result<scene::TerrainHeightFn> make_terrain_height_fn(ecs::World& world,
                                                      const std::filesystem::path& scene_dir) {
    struct Field {
        std::vector<f32> heights; // entity-local meters
        u32 width = 0;
        u32 depth = 0;
        f32 spacing = 1.0f;
        std::array<f32, 3> origin{};
        std::vector<ecs::TerrainHole> holes;
    };
    auto fields = std::make_shared<std::vector<Field>>();
    std::optional<Error> failure;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Terrain& t) {
        // Same rules as the renderer / collider; a terrain neither shows nor collides is no ground.
        if (failure || (!t.visible && !t.generate_collider) || !identity_transform(tr) ||
            !std::isfinite(t.sample_spacing_m) || !(t.sample_spacing_m > 0.0f)) {
            return;
        }
        auto heights = load_terrain_heights(scene_dir, t);
        if (!heights) {
            failure = heights.error();
            return;
        }
        Field f{.heights = std::move(*heights),
                .width = t.heightmap_width,
                .depth = t.heightmap_height,
                .spacing = t.sample_spacing_m,
                .origin = tr.position};
        for (const ecs::TerrainHole& h : t.holes) {
            if (f.holes.size() < ecs::kMaxTerrainHoles && ecs::terrain_hole_valid(h) &&
                (t.visible || h.cut_collider)) {
                f.holes.push_back(h);
            }
        }
        fields->push_back(std::move(f));
    });
    if (failure) {
        return std::unexpected(*failure);
    }
    if (fields->empty()) {
        return scene::TerrainHeightFn{};
    }
    return scene::TerrainHeightFn([fields](f32 x, f32 z) -> std::optional<f32> {
        std::optional<f32> best;
        for (const Field& f : *fields) {
            const f32 lx = x - f.origin[0];
            const f32 lz = z - f.origin[2];
            if (lx < 0.0f || lz < 0.0f || lx > static_cast<f32>(f.width - 1u) * f.spacing ||
                lz > static_cast<f32>(f.depth - 1u) * f.spacing) {
                continue;
            }
            const bool in_hole = std::ranges::any_of(f.holes, [&](const ecs::TerrainHole& h) {
                return lx > h.min[0] && lx < h.max[0] && lz > h.min[1] && lz < h.max[1];
            });
            if (in_hole) {
                continue;
            }
            // The renderer's / Jolt's triangle interpolation, so objects touch what is drawn.
            const f32 y = f.origin[1] + render::terrain::sample_heightfield(f.heights, f.width,
                                                                            f.depth, f.spacing, lx, lz);
            if (!best || y > *best) {
                best = y;
            }
        }
        return best;
    });
}

} // namespace detail

} // namespace yr::runtime
