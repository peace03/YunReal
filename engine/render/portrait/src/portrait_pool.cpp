#include "portrait_pool.hpp"

#include "portrait_hair.hpp"

#include <algorithm>

namespace yr::render {

Result<std::shared_ptr<PortraitPool>> PortraitPool::create(rhi::IRhiDevice& device, const PortraitPoolDesc& desc) {
    if (desc.width < 64 || desc.height < 64 || desc.width > 8192 || desc.height > 8192) {
        return make_error(ErrorCode::InvalidArgument, "Portrait size must be 64..8192.");
    }
    auto package = portrait::PortraitPackage::load(desc.package, portrait::PackageKind::Pool);
    if (!package) return std::unexpected(package.error());
    auto pool = std::make_shared<portrait::PortraitPoolImpl>(device, desc, std::move(*package));
    if (auto r = pool->initialize(); !r) return std::unexpected(r.error());
    return pool;
}

} // namespace yr::render

namespace yr::render::portrait {

using rhi::Format;

namespace {

constexpr Format kHdr = Format::RGBA16_FLOAT;
constexpr u32 kPoolSeed = 1; ///< of the shared skin cells

} // namespace

rhi::TextureHandle uv_map(PortraitGpu& gpu, std::string_view name, u32 size, Format format, u32 layers, bool target) {
    const rhi::TextureDesc desc{.width = size, .height = size, .format = format, .render_target = target, .uav = !target,
                                .debug_name = "portrait_" + std::string(name), .array_size = layers};
    const auto t = gpu.texture(desc);
    if (!target) gpu.clear(desc, t);
    return t;
}

std::vector<PortraitMemory> memory_by_size(const PortraitGpu& gpu) {
    std::map<std::string, u64> bytes;
    gpu.list_memory(bytes);
    std::vector<PortraitMemory> out;
    for (const auto& [name, size] : bytes) out.push_back({name, size});
    std::ranges::stable_sort(out, std::ranges::greater{}, &PortraitMemory::bytes);
    return out;
}

PortraitPoolImpl::PortraitPoolImpl(rhi::IRhiDevice& device, const PortraitPoolDesc& pool_desc, PortraitPackage pool_package)
    : gpu(device, pool_desc.shader_dir), desc(pool_desc), package(std::move(pool_package)) {}

Result<void> PortraitPoolImpl::initialize() {
    cells = bake_skin_cells(gpu, package, "cell_fields", kPoolSeed);
    gpu.table["skin_nodes"] = cells.nodes;
    gpu.table["skin_cells"] = cells.records;
    create_tables();
    create_targets();
    return gpu.status();
}

void PortraitPoolImpl::create_tables() {
    using rhi::AddressMode;
    auto& t = gpu.table;
    t["linear_sampler"] = t["clamp_sampler"] = gpu.sampler({.debug_name = "portrait_linear"});
    t["shadow_sampler"] = gpu.sampler({.comparison_enable = true, .debug_name = "portrait_shadow"});
    t["skin_sampler"] = t["eye_clamp_sampler"] = gpu.sampler({.max_anisotropy = 8.0f, .debug_name = "portrait_aniso"});
    t["eye_wrap_sampler"] = gpu.sampler({.address_u = AddressMode::Repeat, .max_anisotropy = 8.0f, .debug_name = "portrait_wrap"});

    const auto colours = build_skin_colour_table();
    const auto table = gpu.texture({.width = kSkinTableSize, .height = kSkinTableSize, .depth = kSkinTableDepth, .format = kHdr,
                                    .debug_name = "portrait_colour_table"});
    gpu.upload(table, {reinterpret_cast<const u8*>(colours.data()), colours.size() * 2});
    t["colour_table"] = table;
    t["ltc_tex"] = entry_texture(gpu, package, "ltc_table", kHdr);
    t["iris_caustic_tex"] = entry_texture(gpu, package, "iris_caustic", kHdr, true);
    const auto dry = gpu.texture({.format = kHdr, .debug_name = "portrait_dry"});
    gpu.upload(dry, std::array<u8, 8>{});
    t["wetness_map"] = dry;
}

rhi::TextureHandle PortraitPoolImpl::screen(std::string_view name, u32 width, u32 height, Format format, bool target) {
    return gpu.texture({.width = width, .height = height, .format = format, .render_target = target, .uav = !target,
                        .debug_name = "portrait_" + std::string(name)});
}

void PortraitPoolImpl::create_targets() {
    auto& t = gpu.table;
    atlas = gpu.texture({.width = 4 * kShadowTile, .height = 5 * kShadowTile, .format = Format::D16_UNORM, .render_target = true,
                         .debug_name = "portrait_shadow_atlas"});
    t["shadow_atlas"] = atlas;
    t["position_map"] = position_map = uv_map(gpu, "position_map", kLightMap, Format::RGBA32_FLOAT, 1, true);
    t["normal_map"] = normal_map = uv_map(gpu, "normal_map", kLightMap, kHdr, 1, true);
    t["zone_map"] = uv_map(gpu, "zone_map", kLightMap, kHdr, 1, true);
    t["zone_map_b"] = uv_map(gpu, "zone_map_b", kLightMap, kHdr, 1, true);
    spare_light = uv_map(gpu, "light_layers", kLightMap, kHdr, kLightLayers);
    spare_bounce = uv_map(gpu, "bounce_map", kScatterMap, kHdr);
    irradiance = uv_map(gpu, "irradiance", kLightMap, kHdr);
    blur_scratch = uv_map(gpu, "blur_scratch", kScatterMap / 2, kHdr);
    t["bridge_map"] = bridge = uv_map(gpu, "bridge_map", kScatterMap, kHdr); // drawn again with the geometry of each person
    t["ray_hits"] = gpu.buffer("ray_hits", 16'777'216, BufferUse::Storage);

    const u32 w = desc.width, h = desc.height;
    scene = screen("scene", w, h, kHdr, true);
    motion = screen("motion", w, h, Format::RG16_FLOAT, true);
    depth = screen("depth", w, h, Format::D32_FLOAT, true);
    visibility = screen("visibility", w, h, Format::R32_UINT, true);
    focused = screen("focused", w, h, kHdr, false);
    result = screen("result", w, h, Format::RGBA8_UNORM, false);
    t["motion_tex"] = motion;
    t["depth_tex"] = depth;
    t["visibility_tex"] = visibility;
    for (u32 i = 0; i < 2; ++i) {
        const rhi::TextureDesc old{.width = w, .height = h, .format = kHdr, .uav = true, .debug_name = "portrait_history"};
        history[i] = gpu.texture(old);
        gpu.clear(old, history[i]);
        const rhi::TextureDesc tiles{.width = groups(w, 16), .height = groups(h, 16), .format = kHdr, .uav = true, .debug_name = "portrait_focus_tiles"};
        focus_tiles[i] = gpu.texture(tiles);
        gpu.clear(tiles, focus_tiles[i]);
    }
    for (u32 i = 0; i < kBloomLevels; ++i) {
        bloom_down[i] = screen("bloom_down", std::max(1u, w >> (i + 1)), std::max(1u, h >> (i + 1)), kHdr, false);
        bloom_up[i] = screen("bloom_up", std::max(1u, w >> (i + 1)), std::max(1u, h >> (i + 1)), kHdr, false);
    }
}

void PortraitPoolImpl::grow(std::string_view name, u64 bytes) {
    u64& size = sizes_[std::string(name)];
    if (size >= bytes || !gpu.ok()) return;
    auto& entry = gpu.table[std::string(name)];
    if (size != 0) {
        gpu.device().wait_idle();
        gpu.release(entry.buffer);
        owner_ = nullptr; // the content is gone
    }
    size = bytes;
    entry = gpu.table[std::string(name) + "_rw"] = gpu.buffer(name, bytes, BufferUse::Storage);
}

void PortraitPoolImpl::share_mesh(const PortraitMesh& m) {
    grow("corners", (u64{m.vertices} + m.patch_vertices) * 64);
    auto& t = gpu.table;
    if (t.contains("adjacency") || !gpu.ok()) return;
    t["adjacency"] = gpu.buffer("adjacency", m.adjacency);
    t["uvs"] = gpu.buffer("uvs", m.uvs);
    t["triangles"] = triangles = gpu.buffer("triangles", m.triangles, BufferUse::Index);
    t["placed_positions"] = gpu.buffer("placed_positions", u64{m.vertices} * 16, BufferUse::Storage);
    t["shift_index"] = gpu.buffer("shift_index", u64{m.skin_vertices} * 4, BufferUse::Storage); // no facial expression yet
    t["shift_vectors"] = gpu.buffer("shift_vectors", 16, BufferUse::Storage);
    t["bvh_triangles"] = gpu.buffer("bvh_triangles", m.proxy.size() * 16, BufferUse::Storage); // corners as the refit placed them
    t["patch_scratch"] = gpu.buffer("patch_scratch", 30'384, BufferUse::Storage);
    t["cloth_range"] = gpu.uniform("cloth_range", std::array<u32, 4>{~0u, m.skin_vertices, 0, 0});
    proxy = gpu.buffer("shadow_triangles", m.proxy, BufferUse::Index);
    eye_indices = gpu.buffer("eye_indices", read_entry(gpu, package, "eye_mesh_indices").bytes, BufferUse::Index);
    for (usize i = 0; i < seams.size(); ++i) {
        const u32 size = kLightMap >> i;
        const auto data = build_seam_map(m, size);
        seams[i] = gpu.texture({.width = size, .height = size, .format = Format::RG32_FLOAT, .debug_name = "portrait_seams"});
        gpu.upload(seams[i], {reinterpret_cast<const u8*>(data.data()), data.size() * 4});
    }
}

void PortraitPoolImpl::share_hair(u32 vertices, u32 strands, u32 points, u32 segments) {
    const u32 w = desc.width, h = desc.height;
    // Every point twice (hair, contact shade), the root ends under the skin, the fuzz.
    grow("points", (2 * u64{points} + 2 * u64{strands} + 3 * kMaxFuzz) * 12);
    grow("point_colours", (u64{points} + 3 * kMaxFuzz) * 8);
    grow("strand_state", u64{strands} * 16);
    grow("point_strand", u64{points} * 4);
    grow("segments", u64{segments} * 4);
    auto& t = gpu.table;
    if (t.contains("hair_layers") || !gpu.ok()) return;
    hair_tiles = groups(w, 8) * groups(h, 8);
    grow("slices", u64{kMaxSlices} * 8);
    grow("hair_tiles", u64{hair_tiles} * 4);
    t["root_positions"] = gpu.buffer("root_positions", u64{vertices} * 12, BufferUse::Storage);
    t["root_normals"] = gpu.buffer("root_normals", u64{vertices} * 12, BufferUse::Storage);
    t["hair_layers"] = gpu.buffer("hair_layers", (u64{w} * h * 6 + hair_tiles) * 4, BufferUse::Storage);
    t["hair_counters"] = hair_counters = gpu.buffer("hair_counters", 16, BufferUse::Storage);
    t["hair_arguments"] = t["hair_arguments_rw"] = hair_arguments = gpu.buffer("hair_arguments", 64, BufferUse::Indirect);
    t["hair_output"] = t["hair_colour_tex"] = screen("hair_colour", w, h, kHdr, false);
    t["hair_depth"] = t["hair_depth_rw"] = screen("hair_depth", w, h, Format::R32_UINT, false);
    for (auto& old : hair_history) {
        const rhi::TextureDesc history_desc{.width = w, .height = h, .format = kHdr, .uav = true, .debug_name = "portrait_hair_history"};
        old = gpu.texture(history_desc);
        gpu.clear(history_desc, old);
    }
    // Chiang et al. 2016 lobes: azimuth x tilt x angle table and its albedo, both only depend on constants.
    t["lobe_table"] = t["lobe_table_rw"] = gpu.texture({.width = 64, .height = 32, .depth = 32, .format = kHdr, .uav = true,
                                                         .debug_name = "portrait_lobe_table"});
    t["albedo_table"] = t["albedo_table_rw"] = screen("albedo_table", 32, 32, kHdr, false);
    gpu.run([&](rhi::IRhiCommandList& cmd) {
        gpu.dispatch(cmd, {"hair", "build_lobe_table"}, {}, 16, 8, 8);
        gpu.dispatch(cmd, {"hair", "build_albedo_table"}, {}, 4, 4);
    });
}

} // namespace yr::render::portrait
