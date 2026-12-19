#include "runtime_internal.hpp"

#include "yunreal/asset/dds.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <future>
#include <string_view>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace yr::runtime {

namespace {

/// Capture/profile requests render synchronously on the caller thread; bound the work.
constexpr u32 kMaxFramesPerCall = 600u;

[[nodiscard]] f32 half_to_float(u16 h) noexcept {
    const u32 sign = (static_cast<u32>(h) & 0x8000u) << 16u;
    const u32 exp = (static_cast<u32>(h) >> 10u) & 0x1Fu;
    const u32 mant = static_cast<u32>(h) & 0x03FFu;
    u32 bits = 0;
    if (exp == 0) {
        bits = (mant == 0) ? sign : (sign | ((127u - 14u) << 23u) | (mant << 13u));
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + (127u - 15u)) << 23u) | (mant << 13u);
    }
    f32 out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

[[nodiscard]] std::vector<u8> convert_rgba16f_to_rgba8(std::span<const u8> src,
                                                       u32 width,
                                                       u32 height,
                                                       bool remap_signed_normal) {
    const usize pixel_count = static_cast<usize>(width) * height;
    std::vector<u8> dst(pixel_count * 4u, 255u);
    if (src.size() < pixel_count * 8u) {
        return dst;
    }
    for (usize i = 0; i < pixel_count; ++i) {
        for (usize c = 0; c < 4u; ++c) {
            u16 raw = 0;
            std::memcpy(&raw, src.data() + (i * 4u + c) * 2u, 2u);
            f32 v = half_to_float(raw);
            if (!std::isfinite(v)) {
                v = 0.0f;
            }
            if (remap_signed_normal && c < 3u) {
                v = v * 0.5f + 0.5f;
            } else if (!remap_signed_normal && c < 3u) {
                v = v / (1.0f + std::max(0.0f, v));
            }
            dst[i * 4u + c] = static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
    return dst;
}

} // namespace

struct LoadedModel {
    std::vector<asset::MeshAsset> meshes;
    std::vector<asset::MeshInstance> instances;
    std::vector<asset::MaterialAsset> materials; // glTF materials referenced by mesh submeshes
    std::filesystem::path asset_dir;             // base for relative texture URIs
    std::vector<asset::EmbeddedImage> embedded_images; // GLB/data-URI images ("glb://" keys)
    /// `<cells_dir>/hlod/hlod_*.glb` (yunreal_cli hlod bake): its own `.mips<N>.png` textures carry a
    /// baked mip strip. Any other model's textures never do, whatever their name.
    bool hlod_proxy = false;
    bool fallback = false; ///< the mesh file did not load: placeholder sphere
};

/// CPU half of a model load (see prepare_model): parsed meshes and decoded texture mip chains.
struct PreparedModel {
    std::string key;
    std::string stamp; ///< detail::model_source_stamp, taken before the file is read
    LoadedModel loaded;
    std::unordered_map<std::string, TextureData> predecoded;
    std::vector<asset::MeshLods> lods; ///< parallel to loaded.meshes
};

const std::string& prepared_model_key(const PreparedModel& prepared) noexcept {
    return prepared.key;
}

namespace {

[[nodiscard]] LoadedModel single_mesh_model(asset::MeshAsset mesh) {
    LoadedModel model;
    model.meshes.push_back(std::move(mesh));
    model.instances.push_back(asset::MeshInstance{.mesh_index = 0u});
    return model;
}

[[nodiscard]] std::filesystem::path model_file_path(const std::filesystem::path& scene_dir, const std::string& key) {
    std::filesystem::path mp = detail::resolve_scene_asset_path(scene_dir, key);
    return mp.empty() ? detail::path_from_utf8(key) : mp;
}

[[nodiscard]] LoadedModel load_model(const std::filesystem::path& scene_dir, const std::string& key) {
    if (key.empty() || key == "procedural://uv_sphere") {
        return single_mesh_model(asset::create_procedural_uv_sphere(0.55f, 20u, 28u));
    }
    if (key == "procedural://cube") {
        return single_mesh_model(asset::create_procedural_cube(1.0f));
    }
    const std::filesystem::path mp = model_file_path(scene_dir, key);
    auto gltf = asset::load_gltf_scene(detail::path_to_utf8(mp));
    if (gltf && !gltf->meshes.empty() && !gltf->instances.empty()) {
        return LoadedModel{.meshes = std::move(gltf->meshes),
                           .instances = std::move(gltf->instances),
                           .materials = std::move(gltf->materials),
                           .asset_dir = mp.parent_path(),
                           .embedded_images = std::move(gltf->embedded_images),
                           .hlod_proxy = mp.parent_path().filename() == "hlod" &&
                                         mp.extension() == ".glb" &&
                                         detail::path_to_utf8(mp.filename()).starts_with("hlod_")};
    }
    log_warn("Mesh failed to load, drawing a placeholder sphere: " + key);
    LoadedModel placeholder = single_mesh_model(asset::create_procedural_uv_sphere(0.55f, 20u, 28u));
    placeholder.fallback = true;
    return placeholder;
}

} // namespace

EngineRuntime::SceneModel EngineRuntime::load_scene_model(const std::string& mesh_key) const {
    LoadedModel loaded =
        load_model(impl_ ? impl_->active_scene_dir : std::filesystem::path{}, mesh_key);
    SceneModel model;
    model.meshes = std::move(loaded.meshes);
    for (const auto& inst : loaded.instances) {
        model.instances.push_back(SceneModelInstance{.mesh_index = inst.mesh_index, .world = inst.world});
    }
    return model;
}

namespace {

[[nodiscard]] TextureData rgba8_texture(std::vector<asset::ImageRgba8> chain, bool srgb) {
    TextureData data{.format = srgb ? rhi::Format::RGBA8_SRGB : rhi::Format::RGBA8_UNORM};
    if (!chain.empty()) {
        data.width = chain.front().width;
        data.height = chain.front().height;
        for (auto& level : chain) data.mips.push_back(std::move(level.pixels));
    }
    return data;
}

/// DDS BC5 / BC7 blocks go to the GPU as stored. As with PNG, the material slot decides the colour
/// space (the BC7 UNORM and SRGB blocks are identical); BC5 has no sRGB form.
[[nodiscard]] TextureData load_compressed(const std::filesystem::path& path, bool srgb) {
    auto image = asset::load_dds(path);
    if (!image) {
        log_warn("Material texture skipped (" + describe(image.error()) + ")");
        return {};
    }
    rhi::Format format = srgb ? rhi::Format::BC7_SRGB : rhi::Format::BC7_UNORM;
    if (image->format == asset::BcFormat::BC5Unorm) {
        if (srgb) {
            log_warn("Material texture skipped (BC5 cannot hold colour): " + detail::path_to_utf8(path));
            return {};
        }
        format = rhi::Format::BC5_UNORM;
    }
    return TextureData{.format = format, .width = image->width, .height = image->height,
                       .mips = std::move(image->mips)};
}

/// CPU half of a texture load (decode + mip chain): independent per image, so a mesh's textures
/// are prepared on worker threads while GPU uploads stay on the render thread.
/// `mip_strip_levels` > 0 (HLOD proxy atlases only, see LoadedModel::hlod_proxy): the image holds
/// its own tile-aware chain, cut where a tile is one texel (max LOD).
[[nodiscard]] TextureData decode_texture_mips(const std::filesystem::path& path,
                                              bool srgb, u32 mip_strip_levels = 0) {
    std::string extension = detail::path_to_utf8(path.extension());
    std::ranges::transform(extension, extension.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    if (extension == ".dds") {
        return load_compressed(path, srgb);
    }
    auto image = asset::load_image_rgba8(detail::path_to_utf8(path));
    if (!image) {
        log_warn("Material texture skipped (" + describe(image.error()) + ")");
        return {};
    }
    if (mip_strip_levels > 0) {
        if (auto chain = asset::unpack_mip_strip(*image, mip_strip_levels); !chain.empty()) {
            return rgba8_texture(std::move(chain), srgb);
        }
        log_warn("Malformed HLOD mip strip, uploaded as a plain texture: " + detail::path_to_utf8(path));
    }
    return rgba8_texture(asset::generate_mip_chain(*image, srgb), srgb);
}

/// Baked mip strip levels of `uri` in `model` (0 = generate mips as usual).
[[nodiscard]] u32 baked_mip_levels(const LoadedModel& model, const std::string& uri) {
    if (!model.hlod_proxy || uri.find_first_of("/\\") != std::string::npos) return 0;
    return asset::mip_strip_levels(uri);
}

[[nodiscard]] TextureData decode_embedded_mips(std::span<const u8> bytes, bool srgb) {
    auto image = asset::load_image_rgba8_from_memory(bytes);
    if (!image) {
        log_warn("Embedded material texture skipped (" + describe(image.error()) + ")");
        return {};
    }
    return rgba8_texture(asset::generate_mip_chain(*image, srgb), srgb);
}

constexpr std::string_view kEmbeddedImagePrefix = "glb://";

[[nodiscard]] bool is_embedded_uri(std::string_view uri) noexcept {
    return uri.starts_with(kEmbeddedImagePrefix);
}

/// Embedded keys are already unique virtual paths; never join or normalize them.
[[nodiscard]] std::filesystem::path texture_path(const std::filesystem::path& asset_dir,
                                                 const std::string& uri) {
    return is_embedded_uri(uri) ? detail::path_from_utf8(uri)
                                : asset_dir / detail::path_from_utf8(uri);
}

} // namespace

std::string detail::model_source_stamp(const std::filesystem::path& scene_dir, const std::string& key) {
    if (key.empty() || key.starts_with("procedural://")) {
        return key;
    }
    const std::filesystem::path mp = model_file_path(scene_dir, key);
    std::error_code ec, ec2;
    const auto mtime = std::filesystem::last_write_time(mp, ec);
    const auto size = std::filesystem::file_size(mp, ec2);
    // ponytail: mtime + size of the main file only; a glTF whose .bin or textures change alone
    // keeps its stamp. Hash the dependencies if assets get rewritten in place that way.
    return detail::path_to_utf8(mp.lexically_normal()) +
           ((ec || ec2) ? std::string("|-")
                        : '|' + std::to_string(mtime.time_since_epoch().count()) + ':' + std::to_string(size));
}

std::string detail::texture_cache_key(const std::filesystem::path& path, bool srgb) {
    const std::string utf8 = detail::path_to_utf8(path);
    return (is_embedded_uri(utf8) ? utf8 : detail::path_to_utf8(path.lexically_normal())) +
           (srgb ? "|srgb" : "|linear");
}

std::shared_ptr<PreparedModel> prepare_model(std::filesystem::path scene_dir,
                                             std::string key,
                                             std::unordered_set<std::string> cached_textures) {
    auto prepared = std::make_shared<PreparedModel>();
    prepared->key = key;
    prepared->stamp = detail::model_source_stamp(scene_dir, key);
    prepared->loaded = load_model(scene_dir, key);
    LoadedModel& loaded = prepared->loaded;

    // Decode every new texture of this model in parallel (JPEG decode + mip generation dominate
    // load time: ~2.2 s serial for Sponza's 69 textures); GPU uploads happen later, sequentially.
    for (const auto& mesh : loaded.meshes) {
        prepared->lods.push_back(asset::generate_mesh_lods(mesh));
    }
    std::unordered_map<std::string, TextureData>& predecoded = prepared->predecoded;
    {
        struct Request {
            std::string key;
            std::filesystem::path path;
            bool srgb = false;
            const asset::EmbeddedImage* embedded = nullptr;
            u32 strip_levels = 0;
        };
        std::vector<Request> requests;
        auto want = [&](const std::string& uri, bool srgb) {
            if (uri.empty()) return;
            const auto path = texture_path(loaded.asset_dir, uri);
            std::string tex_key = detail::texture_cache_key(path, srgb);
            if (cached_textures.contains(tex_key) ||
                std::ranges::any_of(requests, [&](const Request& r) { return r.key == tex_key; })) {
                return;
            }
            const asset::EmbeddedImage* embedded = nullptr;
            if (is_embedded_uri(uri)) {
                const auto it = std::ranges::find(loaded.embedded_images, uri,
                                                  &asset::EmbeddedImage::name);
                if (it == loaded.embedded_images.end()) return;
                embedded = &*it;
            }
            requests.push_back({std::move(tex_key), path, srgb, embedded, baked_mip_levels(loaded, uri)});
        };
        for (const auto& mesh : loaded.meshes) {
            for (const auto& sub : mesh.submeshes) {
                if (sub.material_index < 0 ||
                    static_cast<usize>(sub.material_index) >= loaded.materials.size()) {
                    continue;
                }
                const auto& m = loaded.materials[static_cast<usize>(sub.material_index)];
                want(m.base_color_texture, true);
                want(m.normal_texture, false);
                want(m.metallic_roughness_texture, false);
                want(m.emissive_texture, true);
            }
        }
        // Bounded concurrency: each in-flight image holds its full mip chain (~22 MB at 2K).
        const usize max_parallel =
            std::clamp<usize>(std::thread::hardware_concurrency(), 2u, 8u);
        for (usize first = 0; first < requests.size(); first += max_parallel) {
            const usize last = std::min(requests.size(), first + max_parallel);
            std::vector<std::future<TextureData>> jobs;
            for (usize i = first; i < last; ++i) {
                const Request& req = requests[i];
                jobs.push_back(std::async(std::launch::async, [&req] {
                    return req.embedded != nullptr ? decode_embedded_mips(req.embedded->bytes, req.srgb)
                                                   : decode_texture_mips(req.path, req.srgb, req.strip_levels);
                }));
            }
            for (usize i = first; i < last; ++i) {
                predecoded.emplace(requests[i].key, jobs[i - first].get());
            }
        }
        loaded.embedded_images = {}; // encoded bytes are no longer needed once decoded
    }
    return prepared;
}

Result<CachedGpuModel*> EngineRuntime::Impl::get_or_upload_model(const std::string& mesh_key) {
    const std::string key = mesh_key.empty() ? "procedural://uv_sphere" : mesh_key;
    if (auto it = mesh_cache.find(key); it != mesh_cache.end()) {
        return &it->second;
    }
    std::unordered_set<std::string> cached;
    for (const auto& [tex_key, handle] : texture_cache) {
        cached.insert(tex_key);
    }
    const auto prepared = prepare_model(active_scene_dir, key, std::move(cached));
    return upload_prepared_model(*prepared);
}

Result<CachedGpuModel*> EngineRuntime::Impl::upload_prepared_model(PreparedModel& prepared) {
    const std::string& key = prepared.key;
    if (auto it = mesh_cache.find(key); it != mesh_cache.end()) {
        return &it->second; // a render frame got there first
    }
    LoadedModel& loaded = prepared.loaded;
    auto& predecoded = prepared.predecoded;
    ++model_upload_count;

    CachedGpuModel model;
    model.fallback = loaded.fallback;
    model.source_stamp = std::move(prepared.stamp);
    auto destroy_partial = [&] {
        for (auto& m : model.meshes) {
            if (m.ib.is_valid()) device->destroy_buffer(m.ib);
            if (m.vb.is_valid()) device->destroy_buffer(m.vb);
        }
    };
    const bool rt_input = device->capabilities().ray_query_supported;

    for (usize mesh_i = 0; mesh_i < loaded.meshes.size(); ++mesh_i) {
        asset::MeshAsset& mesh = loaded.meshes[mesh_i];
        const std::string buf_name = key + "#" + std::to_string(mesh_i);

        // Resolve each glTF primitive's material (factors + textures) once, at upload time.
        std::vector<CachedMeshPart> parts;
        for (const auto& sub : mesh.submeshes) {
            CachedMeshPart part{.first_index = sub.first_index, .index_count = sub.index_count};
            if (sub.material_index >= 0 &&
                static_cast<usize>(sub.material_index) < loaded.materials.size()) {
                const auto& m = loaded.materials[static_cast<usize>(sub.material_index)];
                part.material_name = m.name;
                auto tex = [&](const std::string& uri, bool srgb) {
                    if (uri.empty()) return rhi::TextureHandle{};
                    const auto path = texture_path(loaded.asset_dir, uri);
                    const auto it = predecoded.find(detail::texture_cache_key(path, srgb));
                    rhi::TextureHandle handle = get_or_upload_texture(
                        path, srgb, it != predecoded.end() ? &it->second : nullptr, baked_mip_levels(loaded, uri));
                    if (it != predecoded.end()) {
                        it->second = {}; // free the CPU copy as soon as it is on the GPU
                    }
                    return handle;
                };
                part.material.base_color_factor = m.base_color_factor;
                part.material.metallic_factor = m.metallic_factor;
                part.material.roughness_factor = m.roughness_factor;
                part.material.emissive_factor = m.emissive_factor;
                part.material.alpha_cutoff = m.alpha_cutoff;
                part.material.transparent = m.transparent;
                part.material.transmission = m.transmission;
                part.material.ior = m.ior;
                part.material.absorption_distance = m.absorption_distance;
                part.material.double_sided = m.double_sided;
                part.material.albedo_tex = tex(m.base_color_texture, true);
                part.material.normal_tex = tex(m.normal_texture, false);
                part.material.metallic_roughness_tex = tex(m.metallic_roughness_texture, false);
                part.material.emissive_tex = tex(m.emissive_texture, true);
            }
            part.material.trust_winding = sub.normals_match_winding;
            parts.push_back(part);
        }

        if (mesh.vertices.empty() || mesh.indices.empty()) {
            // Keep indices stable for instances; an empty mesh simply draws nothing.
            model.meshes.push_back(CachedGpuMesh{.cpu_mesh = std::move(mesh)});
            continue;
        }

        const auto vb_bytes = std::span<const u8>(
            reinterpret_cast<const u8*>(mesh.vertices.data()),
            mesh.vertices.size() * sizeof(asset::Vertex));
        asset::MeshLods lods = mesh_i < prepared.lods.size() ? std::move(prepared.lods[mesh_i]) : asset::MeshLods{};
        std::vector<u32> with_lods;
        if (!lods.parts.empty()) {
            with_lods = mesh.indices;
            with_lods.insert(with_lods.end(), lods.indices.begin(), lods.indices.end());
        }
        const std::vector<u32>& ib_indices = lods.parts.empty() ? mesh.indices : with_lods;
        const auto ib_bytes = std::span<const u8>(
            reinterpret_cast<const u8*>(ib_indices.data()), ib_indices.size() * sizeof(u32));
        auto vb = device->create_buffer({
            .size_bytes = vb_bytes.size(),
            .vertex_buffer = true,
            .accel_struct_build_input = rt_input,
            .debug_name = "runtime_vb_" + buf_name,
        });
        auto ib = device->create_buffer({
            .size_bytes = ib_bytes.size(),
            .index_buffer = true,
            .accel_struct_build_input = rt_input,
            .debug_name = "runtime_ib_" + buf_name,
        });
        if (!vb || !ib) {
            if (vb) device->destroy_buffer(*vb);
            if (ib) device->destroy_buffer(*ib);
            destroy_partial();
            return make_error(ErrorCode::RhiError, "Failed to allocate GPU mesh buffers for: " + key);
        }
        auto up_v = device->upload_buffer(*vb, vb_bytes);
        auto up_i = up_v ? device->upload_buffer(*ib, ib_bytes) : up_v;
        if (!up_v || !up_i) {
            device->destroy_buffer(*ib);
            device->destroy_buffer(*vb);
            destroy_partial();
            return std::unexpected(!up_v ? up_v.error() : up_i.error());
        }
        std::array<f32, 6> bounds{};
        for (usize a = 0; a < 3; ++a) {
            const auto [lo, hi] = std::ranges::minmax(mesh.vertices, {}, [a](const asset::Vertex& v) { return v.position[a]; });
            bounds[a] = lo.position[a];
            bounds[a + 3] = hi.position[a];
        }
        model.meshes.push_back(CachedGpuMesh{.cpu_mesh = std::move(mesh),
                                             .vb = *vb,
                                             .ib = *ib,
                                             .parts = std::move(parts),
                                             .local_bounds = bounds,
                                             .lods = std::move(lods.parts)});
    }

    for (const auto& inst : loaded.instances) {
        if (inst.mesh_index < model.meshes.size()) {
            model.instances.push_back(
                CachedModelInstance{.mesh_index = inst.mesh_index, .world = inst.world});
        }
    }

    auto [it, inserted] = mesh_cache.emplace(key, std::move(model));
    (void)inserted;
    return &it->second;
}

rhi::TextureHandle EngineRuntime::Impl::get_or_upload_texture(
    const std::filesystem::path& path,
    bool srgb,
    TextureData* predecoded,
    u32 mip_strip_levels) {
    const std::string key = detail::texture_cache_key(path, srgb);
    if (const auto it = texture_cache.find(key); it != texture_cache.end()) {
        return it->second;
    }
    TextureData decoded;
    if (predecoded == nullptr) {
        decoded = decode_texture_mips(path, srgb, mip_strip_levels);
        predecoded = &decoded;
    }
    return upload_texture_mips(key, detail::path_to_utf8(path.filename()), *predecoded);
}

rhi::TextureHandle EngineRuntime::Impl::upload_texture_mips(const std::string& key,
                                                            const std::string& debug_name,
                                                            const TextureData& data) {
    const rhi::TextureHandle handle = create_texture_mips(debug_name, data);
    texture_cache.emplace(key, handle); // cache failures too: never retry every frame
    return handle;
}

rhi::TextureHandle EngineRuntime::Impl::upload_uncached_texture(const std::filesystem::path& path, bool srgb) {
    return create_texture_mips(detail::path_to_utf8(path.filename()), decode_texture_mips(path, srgb));
}

rhi::TextureHandle EngineRuntime::Impl::create_texture_mips(const std::string& debug_name,
                                                            const TextureData& data) {
    rhi::TextureHandle handle{};
    if (!data.empty()) {
        auto created = device->create_texture({
            .width = data.width,
            .height = data.height,
            .mip_levels = static_cast<u32>(data.mips.size()),
            .format = data.format,
            .debug_name = debug_name,
        });
        if (created) {
            handle = *created;
            for (u32 level = 0; level < data.mips.size(); ++level) {
                if (auto r = device->upload_texture(handle, data.mips[level], level); !r) {
                    log_warn("Material texture upload failed: " + describe(r.error()));
                    device->destroy_texture(handle);
                    handle = {};
                    break;
                }
            }
        } else {
            log_warn("Material texture '" + debug_name + "' not created: " + describe(created.error()));
        }
    }
    return handle;
}

std::optional<std::string> EngineRuntime::Impl::upload_next_texture(PreparedModel& prepared) {
    // Smallest key first: a deterministic order (unordered_map iteration is not).
    auto next = prepared.predecoded.end();
    for (auto it = prepared.predecoded.begin(); it != prepared.predecoded.end(); ++it) {
        if (it->second.empty() || texture_cache.contains(it->first)) continue; // failed decode / shared
        if (next == prepared.predecoded.end() || it->first < next->first) next = it;
    }
    if (next == prepared.predecoded.end()) return std::nullopt;
    std::string key = next->first;
    const std::string path = key.substr(0, key.rfind('|'));
    (void)upload_texture_mips(key, detail::path_to_utf8(detail::path_from_utf8(path).filename()), next->second);
    // Erased, not emptied: should the cached texture be gone by the time the model uploads, the
    // model decodes it again instead of binding an empty (invalid) texture.
    prepared.predecoded.erase(next);
    return key;
}

Result<void> EngineRuntime::Impl::initialize_gpu() {
    auto dev_res = rhi::create_rhi_device({
        .backend = rhi::BackendKind::Vulkan,
        .headless = config.headless,
        .enable_validation = config.enable_validation,
        .enable_gpu_timestamps = config.enable_gpu_timestamps,
        .prefer_mesh_shaders = true,
        .prefer_ray_query = true,
        .window = config.window,
    });
    if (!dev_res) {
        return std::unexpected(dev_res.error());
    }
    device = std::move(*dev_res);

    rdg_json_path =
        config.shader_root.empty()
            ? detail::find_repo_file(std::filesystem::path("shaders") / "rdg" /
                                     "default_pbr.yun.rdg.json")
            : (config.shader_root / "rdg" / "default_pbr.yun.rdg.json");

    // The runtime renders Reversed-Z (finite far, ecs::perspective_reversed_z in runtime_frame.cpp);
    // every pipeline reading scene depth must agree. Shadow maps stay standard Z.
    if (auto r = pbr_pipeline.initialize(*device, {.shadow_map_resolution = 2048,
                                                   .ibl_env_size = 512,
                                                   .enable_gtao = true,
                                                   .enable_csm = true,
                                                   .reversed_z = true});
        !r) {
        return r;
    }
    pbr_initialized = true;

    {
        auto cmd_res = device->create_command_list();
        if (!cmd_res) {
            return std::unexpected(cmd_res.error());
        }
        cmd_res.value()->begin();
        auto bake_res = pbr_pipeline.bake_ibl(*device, *cmd_res.value(), "procedural_day");
        if (!bake_res) {
            return std::unexpected(bake_res.error());
        }
        ibl = *bake_res;
        cmd_res.value()->end();
        if (auto r = device->submit(*cmd_res.value()); !r) {
            return r;
        }
        device->wait_idle();
    }

    if (auto r = postfx_pipeline.initialize(*device, config.width, config.height, true); !r) {
        return r;
    }
    postfx_initialized = true;

#ifdef YR_RUNTIME_HAS_PHASE3
    if (config.enable_meshlets) {
        if (auto r = meshlet_pipeline.initialize(*device, {.reversed_z = true}); !r) {
            return r;
        }
        meshlet_initialized = true;
    }
    if (config.enable_rt_gi && device->capabilities().ray_query_supported) {
        if (auto r = rt_gi_pipeline.initialize(*device, {.enable_shadows = false, // rt_composite never blends rt_shadows (CSM covers it)
                                         .half_res_trace = config.rt_gi_half_res,
                                         .reversed_z = true});
            !r) {
            return r;
        }
        rt_gi_initialized = true;
    }
#endif

    return {};
}

void EngineRuntime::Impl::evict_stale_models() {
    std::vector<std::string> stale;
    for (const auto& [key, model] : mesh_cache) {
        if (model.source_stamp != detail::model_source_stamp(active_scene_dir, key)) {
            stale.push_back(key);
        }
    }
    if (stale.empty()) {
        return;
    }
    if (device) {
        device->wait_idle(); // the last frames may still read these buffers
    }
    for (const auto& key : stale) {
        const auto it = mesh_cache.find(key);
        for (auto& mesh : it->second.meshes) {
            if (device && mesh.ib.is_valid()) device->destroy_buffer(mesh.ib);
            if (device && mesh.vb.is_valid()) device->destroy_buffer(mesh.vb);
        }
        mesh_cache.erase(it);
    }
    // Textures stay in texture_cache (keyed by their own resolved path; .yun.mat overrides may
    // share the handles): a model from another folder brings textures under other paths.
    // Foliage copied its species geometry from the cached models: build it again.
    destroy_foliage_gpu();
    log_info("Reloading " + std::to_string(stale.size()) + " model(s) whose file changed for this scene.");
}

void EngineRuntime::Impl::clear_mesh_cache() {
    color_lut_cache = {}; // its handle lives in texture_cache
    if (!device) {
        mesh_cache.clear();
        texture_cache.clear();
        return;
    }
    for (auto& [key, model] : mesh_cache) {
        (void)key;
        for (auto& entry : model.meshes) {
            if (entry.ib.is_valid()) device->destroy_buffer(entry.ib);
            if (entry.vb.is_valid()) device->destroy_buffer(entry.vb);
        }
    }
    mesh_cache.clear();
    for (auto& [key, tex] : texture_cache) {
        (void)key;
        if (tex.is_valid()) device->destroy_texture(tex);
    }
    texture_cache.clear();
}

void EngineRuntime::Impl::shutdown_gpu() {
    if (!device) {
        return;
    }
    device->wait_idle();

    render_graph.release_gpu_resources(*device);
    render_graph.clear();

#ifdef YR_RUNTIME_HAS_PHASE3
    if (particles_initialized) {
        gpu_particles.destroy(*device);
        particles_initialized = false;
    }
    particles_failed = false;
    vfx_effects.destroy(*device);
    vfx_failed = false;
    rt_lighting.destroy(*device);
    rt_lighting_failed = false;
    if (rt_gi_initialized) {
        rt_gi_pipeline.destroy(*device);
        rt_gi_initialized = false;
        rt_gi_water_only = false;
    }
    rt_gi_water_failed = false;
    meshlet_graph.release_gpu_resources(*device);
    meshlet_graph.clear();
    if (meshlet_initialized) {
        meshlet_pipeline.destroy(*device);
        meshlet_initialized = false;
    }
#endif

    if (postfx_initialized) {
        postfx_pipeline.destroy(*device);
        postfx_initialized = false;
    }
    if (ibl.brdf_lut.is_valid()) device->destroy_texture(ibl.brdf_lut);
    if (ibl.prefilter_cubemap.is_valid()) device->destroy_texture(ibl.prefilter_cubemap);
    if (ibl.irradiance_cubemap.is_valid()) device->destroy_texture(ibl.irradiance_cubemap);
    if (ibl.env_cubemap.is_valid()) device->destroy_texture(ibl.env_cubemap);
    ibl = render::IblResources{};

    destroy_foliage_gpu();
    destroy_terrain_gpu();
    destroy_water_foam_mask();
    if (pbr_initialized) {
        pbr_pipeline.destroy(*device);
        pbr_initialized = false;
    }

    clear_mesh_cache();
    device->wait_idle();
    device.reset();
}

rhi::TextureHandle EngineRuntime::Impl::resolve_aov_texture(
    std::string_view aov_name) const noexcept {
    const std::string res_name = detail::aov_to_rdg_resource(aov_name);
#ifdef YR_RUNTIME_HAS_PHASE3
    if (res_name == "meshlet_id" || res_name == "overdraw") {
        return meshlet_graph.get_texture(res_name);
    }
#endif
    return render_graph.get_texture(res_name);
}

/// Renders from `camera` (0 = live) for the guard's lifetime. A warm-up or another viewpoint must
/// not blend history from the live view, nor leave its own, nor become the reported camera_view.
struct EngineRuntime::Impl::CaptureViewScope {
    Impl& self;
    f32 adapt_time;
    CameraView view;
    bool fresh;

    CaptureViewScope(Impl& impl, u64 camera, bool reset)
        : self(impl), adapt_time(impl.adapt_time_seconds), view(impl.last_camera_view), fresh(reset) {
        self.capture_camera = camera;
        reset_history();
    }
    CaptureViewScope(const CaptureViewScope&) = delete;
    CaptureViewScope& operator=(const CaptureViewScope&) = delete;
    ~CaptureViewScope() {
        self.capture_camera = 0;
        self.adapt_time_seconds = adapt_time;
        self.last_camera_view = view;
        reset_history();
    }
    void reset_history() {
        if (fresh) {
            self.postfx_pipeline.reset_history();
            self.has_prev_view_proj = false;
        }
    }
};

namespace {

/// A camera with a Transform, by scene id or name (see detail::find_scene_entity); 0 if none.
[[nodiscard]] u64 find_camera_entity(ecs::World& world, std::string_view id) {
    const u64 found = detail::find_scene_entity<ecs::Camera>(world, id);
    return found != 0 && flecs::entity(world.raw(), found).has<ecs::Transform>() ? found : 0;
}

} // namespace

Result<std::vector<std::string>> EngineRuntime::Impl::capture_aov_internal(
    const ai_bridge::AovCaptureRequest& request) {
    if (request.output_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "output_dir cannot be empty.");
    }
    const u32 target_w = request.width > 0 ? request.width : config.width;
    const u32 target_h = request.height > 0 ? request.height : config.height;
    constexpr u32 kMaxCaptureExtent = 8192u;
    if (target_w > kMaxCaptureExtent || target_h > kMaxCaptureExtent) {
        return make_error(ErrorCode::InvalidArgument,
                          "AOV capture extent exceeds 8192 pixels per axis.");
    }

    if (request.frames > kMaxFramesPerCall) {
        return make_error(ErrorCode::InvalidArgument, "frames must be <= 600 per call.");
    }
    const u32 frames_to_render = (std::max)(1u, request.frames);
    u64 camera = 0;
    if (!request.camera_entity.empty()) {
        camera = find_camera_entity(world, request.camera_entity);
        if (camera == 0) {
            return make_error(ErrorCode::NotFound,
                              "camera_entity has no Transform + Camera: " + request.camera_entity);
        }
    }

    const CaptureViewScope view_scope(*this, camera, frames_to_render > 1 || camera != 0);

    // Capture resolution is temporary: restore the live render size on every exit path.
    const LiveSizeRestore restore_live_size{*this, config.width, config.height};
    if (auto r = set_render_size(target_w, target_h); !r) {
        return std::unexpected(r.error());
    }

    std::vector<std::string> aovs = request.aovs;
    if (aovs.empty()) {
        aovs.push_back("lit");
    }

    for (u32 i = 0; i < frames_to_render; ++i) {
        if (i > 0) {
            adapt_time_seconds += 0.25f; // no tick runs between warm-up frames: let AE converge
        }
        if (auto r = render_frame_internal(aovs, true); !r) {
            return std::unexpected(r.error());
        }
    }

    const std::filesystem::path out_dir = detail::path_from_utf8(request.output_dir);
    std::error_code dir_ec;
    std::filesystem::create_directories(out_dir, dir_ec);
    if (dir_ec) {
        return make_error(ErrorCode::IoError,
                          "Failed to create AOV output directory: " + request.output_dir,
                          dir_ec.message());
    }

    std::vector<std::string> written_files;
    for (const auto& aov_name : aovs) {
        const auto tex = resolve_aov_texture(aov_name);
        if (!tex.is_valid()) {
            return make_error(ErrorCode::NotFound,
                              "Requested AOV texture is not available: " + aov_name);
        }
        auto rb = device->readback_texture(tex);
        if (!rb) {
            return std::unexpected(rb.error());
        }

        const usize expected_rgba8 = static_cast<usize>(target_w) * target_h * 4u;
        const usize expected_rgba16f = static_cast<usize>(target_w) * target_h * 8u;
        std::vector<u8> pixels;
        if (rb->size() == expected_rgba8) {
            pixels = std::move(*rb);
        } else if (rb->size() == expected_rgba16f) {
            const bool is_normal = (aov_name == "normal" || aov_name == "gbuffer_normal");
            pixels = convert_rgba16f_to_rgba8(*rb, target_w, target_h, is_normal);
        } else {
            return make_error(ErrorCode::RhiError,
                              "Unsupported readback byte count for AOV: " + aov_name);
        }

        if (aov_name == "albedo" || aov_name == "gbuffer_albedo") {
            for (usize a = 3; a < pixels.size(); a += 4) {
                // G-buffer albedo.a holds material occlusion (> 0 on geometry): export coverage.
                pixels[a] = pixels[a] > 0 ? 255 : 0;
            }
        }

        const std::string png_path = detail::path_to_utf8(out_dir / (aov_name + ".png"));
        if (auto r = asset::write_png_rgba8(
                png_path, {.width = target_w, .height = target_h, .pixels = std::move(pixels)});
            !r) {
            return std::unexpected(r.error());
        }
        written_files.push_back(png_path);
    }

    return written_files;
}

Result<ai_bridge::FrameReport> EngineRuntime::Impl::profile_frame_internal(
    u32 frames, std::string_view camera_entity) {
    if (frames > kMaxFramesPerCall) {
        return make_error(ErrorCode::InvalidArgument, "frames must be <= 600 per call.");
    }
    const u32 count = (std::max)(1u, frames);
    u64 camera = 0;
    if (!camera_entity.empty()) {
        camera = find_camera_entity(world, camera_entity);
        if (camera == 0) {
            return make_error(ErrorCode::NotFound,
                              "camera_entity has no Transform + Camera: " + std::string(camera_entity));
        }
    }
    const CaptureViewScope view_scope(*this, camera, camera != 0);

    RuntimeFrameStats latest{};
    // GPUs downclock when idle and ramp up over ~100 ms of sustained load, which inflated the
    // first profiled frames 2-3x at 4K. Saturate the GPU with pipelined frames first so the
    // measured frame runs at steady-state clocks.
    constexpr u32 kWarmupFrames = 24;
    for (u32 i = 0; i < kWarmupFrames; ++i) {
        if (auto r = render_frame_internal({}, false); !r) {
            return std::unexpected(r.error());
        }
    }
    // Several frames: wall time of each pipelined frame, as the running game paces them.
    std::vector<f64> samples;
    if (count > 1) {
        samples.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            const auto begin = std::chrono::steady_clock::now();
            if (auto r = render_frame_internal({}, false); !r) {
                return std::unexpected(r.error());
            }
            samples.push_back(
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin)
                    .count());
        }
    }
    // One more frame on an idle queue for exact per-pass timings (not part of the samples).
    auto exact = render_frame_internal({}, true);
    if (!exact) {
        return std::unexpected(exact.error());
    }
    latest = *exact;
    if (samples.empty()) {
        samples.push_back((std::max)(latest.cpu_ms, latest.gpu_ms));
    }
    const ai_bridge::FrameTimeStats stats = ai_bridge::compute_frame_time_stats(samples);

    ai_bridge::FrameReport report{};
    report.frame_index = latest.frame_index;
    report.width = latest.width;
    report.height = latest.height;
    report.total_cpu_ms = latest.cpu_ms;
    report.total_gpu_ms = latest.gpu_ms;
    report.vram_used_mb =
        device ? static_cast<f64>(device->capabilities().dedicated_vram_bytes) / (1024.0 * 1024.0)
               : 0.0;
    report.validation_errors = latest.validation_errors;
    report.validation_layer_active = device && device->validation_layer_active();
    report.passes = last_pass_reports;
    report.foliage = latest.foliage;
    report.grass = latest.grass;
    report.frames_sampled = stats.frames_sampled;
    report.p50_ms = stats.p50_ms;
    report.p95_ms = stats.p95_ms;
    report.max_ms = stats.max_ms;
    report.hitch_count = stats.hitch_count;
    report.mesh_lod_instances.assign(latest.mesh_lod_instances.begin(), latest.mesh_lod_instances.end());
    report.material_texture_bytes = latest.material_texture_bytes;
    if (device) {
        const rhi::RhiResourceStats rs = device->resource_stats();
        constexpr f64 kMiB = 1024.0 * 1024.0;
        report.vram_usage_mb = static_cast<f64>(rs.vram_usage_bytes) / kMiB;
        report.vram_budget_mb = static_cast<f64>(rs.vram_budget_bytes) / kMiB;
        report.rhi_live_textures = rs.textures;
        report.rhi_live_buffers = rs.buffers;
        report.rhi_live_pipelines = rs.pipelines;
        report.rhi_live_accel_structs = rs.accel_structs;
        report.rhi_cached_binding_sets = rs.cached_binding_sets;
    }
    return report;
}

} // namespace yr::runtime
