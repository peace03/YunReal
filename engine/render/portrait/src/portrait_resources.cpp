#include "portrait_renderer_impl.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace yr::render {

Result<std::unique_ptr<PortraitRenderer>> PortraitRenderer::create(rhi::IRhiDevice& device, const PortraitRendererDesc& desc) {
    if (desc.width < 64 || desc.height < 64 || desc.width > 8192 || desc.height > 8192) {
        return make_error(ErrorCode::InvalidArgument, "Portrait renderer size must be 64..8192.");
    }
    auto package = portrait::PortraitPackage::load(desc.package);
    if (!package) return std::unexpected(package.error());
    auto renderer = std::make_unique<portrait::PortraitRendererImpl>(device, desc);
    std::optional<portrait::PortraitPackage> hair;
    if (!desc.hair_package.empty()) {
        auto loaded = portrait::PortraitPackage::load(desc.hair_package);
        if (!loaded) return std::unexpected(loaded.error());
        hair = std::move(*loaded);
    }
    if (auto r = renderer->initialize(*package, hair ? &*hair : nullptr); !r) return std::unexpected(r.error());
    return renderer;
}

} // namespace yr::render

namespace yr::render::portrait {

using rhi::Format;

PortraitRendererImpl::PortraitRendererImpl(rhi::IRhiDevice& device, const PortraitRendererDesc& desc)
    : gpu_(device, desc.shader_dir), desc_(desc) {}

Result<void> PortraitRendererImpl::initialize(const PortraitPackage& package, const PortraitPackage* hair) {
    auto mesh = build_portrait_mesh(package);
    if (!mesh) return std::unexpected(mesh.error());
    auto skin = bake_skin_maps(gpu_, package);
    if (!skin) return std::unexpected(skin.error());
    create_samplers();
    create_mesh(*mesh);
    create_tables(package, *skin);
    create_eyes(package);
    create_targets();
    if (hair != nullptr) create_hair(*hair);
    return gpu_.status();
}

PackageArray PortraitRendererImpl::read(const PortraitPackage& package, std::string_view name) {
    auto a = package.read(name);
    if (a) return std::move(*a);
    gpu_.fail(a.error());
    return {.type = "u8", .shape = {1, 1, 1, 1}, .bytes = std::vector<u8>(64)};
}

rhi::TextureHandle PortraitRendererImpl::package_texture(const PortraitPackage& package, std::string_view name, Format format, bool volume) {
    const PackageArray a = read(package, name);
    if (!gpu_.ok()) return {};
    const auto t = gpu_.texture({.width = a.shape[2], .height = a.shape[1], .depth = volume ? a.shape[0] : 1, .format = format,
                                 .debug_name = "portrait_" + std::string(name), .array_size = volume ? 1 : a.shape[0]});
    const u32 layers = volume ? 1 : a.shape[0];
    const usize bytes = a.bytes.size() / layers;
    for (u32 l = 0; l < layers; ++l) gpu_.upload(t, std::span(a.bytes).subspan(l * bytes, bytes), l);
    return t;
}

/// Square UV-space map, cleared: the history maps are read before they are first written.
rhi::TextureHandle PortraitRendererImpl::map(std::string_view name, u32 size, Format format, u32 layers, bool target) {
    const rhi::TextureDesc desc{.width = size, .height = size, .format = format, .render_target = target, .uav = !target,
                                .debug_name = "portrait_" + std::string(name), .array_size = layers};
    const auto t = gpu_.texture(desc);
    if (!target) gpu_.clear(desc, t);
    return t;
}

rhi::TextureHandle PortraitRendererImpl::screen(std::string_view name, u32 width, u32 height, Format format, bool target) {
    return gpu_.texture({.width = width, .height = height, .format = format, .render_target = target, .uav = !target,
                         .debug_name = "portrait_" + std::string(name)});
}

void PortraitRendererImpl::create_samplers() {
    using rhi::AddressMode;
    gpu_.table["linear_sampler"] = gpu_.table["clamp_sampler"] = gpu_.sampler({.debug_name = "portrait_linear"});
    gpu_.table["shadow_sampler"] = gpu_.sampler({.comparison_enable = true, .debug_name = "portrait_shadow"});
    gpu_.table["skin_sampler"] = gpu_.table["eye_clamp_sampler"] = gpu_.sampler({.max_anisotropy = 8.0f, .debug_name = "portrait_aniso"});
    gpu_.table["eye_wrap_sampler"] = gpu_.sampler({.address_u = AddressMode::Repeat, .max_anisotropy = 8.0f, .debug_name = "portrait_wrap"});
}

void PortraitRendererImpl::create_mesh(const PortraitMesh& m) {
    skin_vertices_ = m.skin_vertices;
    vertices_ = m.vertices;
    skin_triangles_ = m.skin_triangles;
    eye_triangles_ = m.eye_triangles;
    patch_triangles_ = m.patch_triangles;
    proxy_indices_ = static_cast<u32>(m.proxy.size());
    eye_centres_ = m.eye_centres;
    patch_.counts = {m.vertices, m.patch_vertices, m.patch_coarse, m.skin_triangles};

    std::vector<u32> welded(m.vertices);
    for (usize i = 0; i < welded.size(); ++i) welded[i] = m.welded[i] | (static_cast<u32>(std::lround(1023.0f * m.neck_fade[i])) << 22);
    const u64 corners = u64{m.vertices} + m.patch_vertices;
    auto& t = gpu_.table;
    t["corners"] = t["corners_rw"] = gpu_.buffer("corners", corners * 64, BufferUse::Storage);
    t["previous_corners"] = t["previous_corners_rw"] = gpu_.buffer("previous_corners", corners * 16, BufferUse::Storage);
    t["placed_positions"] = gpu_.buffer("placed_positions", u64{m.vertices} * 16, BufferUse::Storage);
    t["rest_positions"] = gpu_.buffer("rest_positions", std::vector<f32>(m.positions.begin(), m.positions.begin() + static_cast<std::ptrdiff_t>(usize{m.skin_vertices} * 3)));
    t["eyeball_positions"] = gpu_.buffer("eyeball_positions", std::vector<f32>(m.positions.begin() + static_cast<std::ptrdiff_t>(usize{m.skin_vertices} * 3), m.positions.end()));
    t["rest_normals"] = gpu_.buffer("rest_normals", m.rest_normals);
    t["shift_index"] = gpu_.buffer("shift_index", u64{m.skin_vertices} * 4, BufferUse::Storage); // no facial expression in E1
    t["shift_vectors"] = gpu_.buffer("shift_vectors", 16, BufferUse::Storage);
    t["uvs"] = gpu_.buffer("uvs", m.uvs);
    t["welded_id"] = gpu_.buffer("welded_id", welded);
    t["adjacency"] = gpu_.buffer("adjacency", m.adjacency);
    t["zone_values"] = gpu_.buffer("zone_values", m.zones);
    t["triangles"] = triangles_ = gpu_.buffer("triangles", m.triangles, BufferUse::Index);
    proxy_ = gpu_.buffer("shadow_triangles", m.proxy, BufferUse::Index);
    t["patch_coarse"] = gpu_.buffer("patch_corners", m.patch_corners);
    t["patch_vertices"] = gpu_.buffer("patch_coarse_corners", m.patch_coarse_corners);
    t["patch_nodes"] = gpu_.buffer("patch_nodes", m.patch_nodes);
    t["patch_cover_bits"] = gpu_.buffer("patch_cover_bits", m.patch_cover_bits);
    t["patch_scratch"] = gpu_.buffer("patch_scratch", 30'384, BufferUse::Storage);
    t["patch_params"] = patch_params_ = gpu_.uniform("patch_params", patch_);
    t["motion_amount"] = t["motion_amount_rw"] = motion_amount_ = gpu_.buffer("motion_amount", 16, BufferUse::Storage);
    t["head_matrix"] = head_matrix_ = gpu_.uniform("head_matrix", Mat4(1.0f));
    t["S"] = scene_constants_ = gpu_.uniform("scene", scene_data_);

    const PortraitBvh tree = build_portrait_bvh(m.positions, m.proxy);
    t["bvh_nodes"] = gpu_.buffer("bvh_nodes", tree.nodes);
    t["bvh_triangles"] = gpu_.buffer("bvh_triangles", tree.triangles);
    tree_levels_ = tree.levels;
    for (usize i = 0; i + 1 < tree_levels_.size(); ++i) {
        tree_ranges_.push_back(gpu_.uniform("bvh_range", std::array<u32, 4>{tree_levels_[i], tree_levels_[i + 1] - tree_levels_[i], 0, 0}));
    }
    t["refit_range"] = tree_ranges_.front();
    for (usize i = 0; i < seams_.size(); ++i) {
        const u32 size = kLightMap >> i;
        const auto data = build_seam_map(m, size);
        seams_[i] = gpu_.texture({.width = size, .height = size, .format = Format::RG32_FLOAT, .debug_name = "portrait_seams"});
        gpu_.upload(seams_[i], {reinterpret_cast<const u8*>(data.data()), data.size() * 4});
    }
}

void PortraitRendererImpl::create_tables(const PortraitPackage& package, const SkinMaps& skin) {
    auto& t = gpu_.table;
    const auto colours = build_skin_colour_table();
    const auto table = gpu_.texture({.width = kSkinTableSize, .height = kSkinTableSize, .depth = kSkinTableDepth, .format = Format::RGBA16_FLOAT,
                                     .debug_name = "portrait_colour_table"});
    gpu_.upload(table, {reinterpret_cast<const u8*>(colours.data()), colours.size() * 2});
    t["colour_table"] = table;
    t["ltc_tex"] = package_texture(package, "ltc_table", Format::RGBA16_FLOAT);
    t["hair_shadow_tex"] = package_texture(package, "hair_shadow", Format::RGBA8_UNORM);
    t["face_state_tex"] = package_texture(package, "face_state", Format::RGBA16_FLOAT);
    t["blood_map"] = package_texture(package, "blood_flow", Format::RGBA16_FLOAT);
    const auto dry = gpu_.texture({.format = Format::RGBA16_FLOAT, .debug_name = "portrait_dry"});
    gpu_.upload(dry, std::array<u8, 8>{});
    t["wetness_map"] = dry;
    t["skin_constant_table"] = gpu_.buffer("skin_constants", read(package, "skin_constants").bytes, BufferUse::Uniform);
    const auto person = read_person_settings(package);
    if (!person) return gpu_.fail(person.error());
    auto settings = read(package, "skin_settings").as<f32>(); // struct SkinParams, whose last rows are not in the package
    settings.insert(settings.end(), {person->portrait_marks, person->ear_glow, person->shirt, 0.0f});
    settings.insert(settings.end(), person->neckline.begin(), person->neckline.end());
    t["skin_params"] = gpu_.buffer("skin_settings", settings, BufferUse::Uniform);
    t["skin_height_layers"] = skin.height;
    t["skin_colour_layers"] = skin.colour;
    t["skin_nodes"] = skin.nodes;
    t["skin_cells"] = skin.cells;
    const auto pose = read(package, "head_pose").as<f32>();
    if (pose.size() >= 16) std::memcpy(&rest_pose_, pose.data(), sizeof(rest_pose_));
}

void PortraitRendererImpl::create_eyes(const PortraitPackage& package) {
    auto& t = gpu_.table;
    t["iris_colour_tex"] = package_texture(package, "iris_colour", Format::RGBA8_SRGB);
    t["iris_height_tex"] = package_texture(package, "iris_height", Format::R16_FLOAT);
    t["sclera_vein_tex"] = package_texture(package, "sclera_veins", Format::R8_UNORM);
    t["sclera_detail_tex"] = package_texture(package, "sclera_detail", Format::RGBA8_UNORM);
    t["iris_caustic_tex"] = package_texture(package, "iris_caustic", Format::RGBA16_FLOAT, true);
    const PackageArray lash = read(package, "lash_occlusion");
    for (usize i = 0; i < 2; ++i) {
        const std::string side = i == 0 ? "eye_left" : "eye_right";
        eyes_[i].data = gpu_.buffer(side, read(package, side).bytes);
        eyes_[i].frame = gpu_.buffer(side + "_frame", read(package, side + "_frame").bytes, BufferUse::Uniform);
        eyes_[i].previous = gpu_.buffer(side + "_previous", 64, BufferUse::Storage);
        eyes_[i].first_index = i == 0 ? 0u : 43'842u;
        eyes_[i].lash = gpu_.texture({.width = 1024, .height = 128, .format = Format::RG8_UNORM, .debug_name = "portrait_" + side + "_lash"});
        gpu_.upload(eyes_[i].lash, std::span(lash.bytes).subspan(i * lash.bytes.size() / 2, lash.bytes.size() / 2));
    }
    // One interleaved stream: position, normal, parameters, previous position (the eyelids do not move in E1).
    const auto p = read(package, "eye_mesh_positions").as<f32>();
    const auto n = read(package, "eye_mesh_normals").as<f32>();
    const auto e = read(package, "eye_mesh_params").as<f32>();
    std::vector<f32> stream;
    for (usize i = 0; i < p.size() / 3 && gpu_.ok(); ++i) {
        stream.insert(stream.end(), {p[i * 3], p[i * 3 + 1], p[i * 3 + 2], n[i * 3], n[i * 3 + 1], n[i * 3 + 2], e[i * 4], e[i * 4 + 1],
                                     e[i * 4 + 2], e[i * 4 + 3], p[i * 3], p[i * 3 + 1], p[i * 3 + 2]});
    }
    eye_vertices_ = gpu_.buffer("eye_vertices", stream, BufferUse::Vertex);
    eye_indices_ = gpu_.buffer("eye_indices", read(package, "eye_mesh_indices").bytes, BufferUse::Index);
}

void PortraitRendererImpl::create_targets() {
    auto& t = gpu_.table;
    constexpr Format kHdr = Format::RGBA16_FLOAT;
    atlas_ = gpu_.texture({.width = 4 * kShadowTile, .height = 5 * kShadowTile, .format = Format::D16_UNORM, .render_target = true,
                           .debug_name = "portrait_shadow_atlas"});
    t["shadow_atlas"] = atlas_;
    t["position_map"] = position_map_ = map("position_map", kLightMap, Format::RGBA32_FLOAT, 1, true);
    t["normal_map"] = normal_map_ = map("normal_map", kLightMap, kHdr, 1, true);
    t["zone_map"] = map("zone_map", kLightMap, kHdr, 1, true);
    t["zone_map_b"] = map("zone_map_b", kLightMap, kHdr, 1, true);
    // Layers: visibility 0, transmission 0, 0.5 mm scattering, visibility 1, transmission 1. Three neighbours are always current.
    light_layers_ = map("light_layers", kLightMap, kHdr, 5);
    t["scatter_layers"] = scatter_ = map("scatter_layers", kScatterMap, kHdr, 3);
    irradiance_ = map("irradiance", kLightMap, kHdr);
    blur_scratch_ = map("blur_scratch", kScatterMap / 2, kHdr);
    t["outgoing_map"] = outgoing_ = map("outgoing_map", kScatterMap, kHdr);
    t["bridge_map"] = map("bridge_map", kScatterMap, kHdr);
    t["ray_hits"] = gpu_.buffer("ray_hits", 16'777'216, BufferUse::Storage);
    t["cloth_range"] = gpu_.uniform("cloth_range", std::array<u32, 4>{~0u, skin_vertices_, 0, 0});
    for (u32 i = 0; i < 2; ++i) {
        bounce_[i] = map("bounce_map", kScatterMap, kHdr);
        uv_tasks_[i] = gpu_.uniform("uv_task", Vec4(static_cast<f32>(i), 0.0f, 0.0f, 0.0f));
        uv_layers_[i] = gpu_.uniform("uv_layer_index", std::array<u32, 4>{i, 1 + i, 2 - 2 * i, 0});
    }

    const u32 w = desc_.width, h = desc_.height;
    scene_ = screen("scene", w, h, kHdr, true);
    motion_ = screen("motion", w, h, Format::RG16_FLOAT, true);
    depth_ = screen("depth", w, h, Format::D32_FLOAT, true);
    visibility_ = screen("visibility", w, h, Format::R32_UINT, true);
    focused_ = screen("focused", w, h, kHdr, false);
    result_ = screen("result", w, h, Format::RGBA8_UNORM, false);
    t["motion_tex"] = motion_;
    t["depth_tex"] = depth_;
    t["visibility_tex"] = visibility_;
    for (u32 i = 0; i < 2; ++i) {
        const rhi::TextureDesc history{.width = w, .height = h, .format = kHdr, .uav = true, .debug_name = "portrait_history"};
        history_[i] = gpu_.texture(history);
        gpu_.clear(history, history_[i]);
        const rhi::TextureDesc tiles{.width = groups(w, 16), .height = groups(h, 16), .format = kHdr, .uav = true, .debug_name = "portrait_focus_tiles"};
        focus_tiles_[i] = gpu_.texture(tiles);
        gpu_.clear(tiles, focus_tiles_[i]);
    }
    for (u32 i = 0; i < kBloomLevels; ++i) {
        bloom_down_[i] = screen("bloom_down", std::max(1u, w >> (i + 1)), std::max(1u, h >> (i + 1)), kHdr, false);
        bloom_up_[i] = screen("bloom_up", std::max(1u, w >> (i + 1)), std::max(1u, h >> (i + 1)), kHdr, false);
    }
}

} // namespace yr::render::portrait
