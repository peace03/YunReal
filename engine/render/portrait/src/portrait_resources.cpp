#include "portrait_renderer_impl.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render {

Result<std::unique_ptr<PortraitRenderer>> PortraitRenderer::create(std::shared_ptr<PortraitPool> pool, const PortraitRendererDesc& desc) {
    if (pool == nullptr) return make_error(ErrorCode::InvalidArgument, "A portrait person needs a pool.");
    auto shared = std::static_pointer_cast<portrait::PortraitPoolImpl>(std::move(pool)); // the only implementation
    auto package = portrait::PortraitPackage::load(desc.person, portrait::PackageKind::Person);
    if (!package) return std::unexpected(package.error());
    if (auto r = package->attach(shared->package); !r) return std::unexpected(r.error());
    auto renderer = std::make_unique<portrait::PortraitRendererImpl>(std::move(shared));
    if (auto r = renderer->initialize(*package, desc); !r) return std::unexpected(r.error());
    return renderer;
}

} // namespace yr::render

namespace yr::render::portrait {

using rhi::Format;

PortraitRendererImpl::PortraitRendererImpl(std::shared_ptr<PortraitPoolImpl> pool) : pool_(std::move(pool)), gpu_(pool_->gpu) {}

PortraitRendererImpl::~PortraitRendererImpl() { pool_->forget(this); }

Result<void> PortraitRendererImpl::initialize(const PortraitPackage& package, const PortraitRendererDesc& desc) {
    compact_ = desc.maps == PortraitMaps::AsPackaged ? package.header().maps == "compact" : desc.maps == PortraitMaps::Compact;
    const auto person = read_person_settings(package);
    if (!person) return std::unexpected(person.error());
    // Without that define the skin is the 58-year-old's, whose numbers are constants.
    if (person->portrait_marks == 0.0f) {
        for (const char* module : {"skin", "uv_shading", "eye", "hair", "hair_blend"}) gpu_.define(module, "YR_PERSON");
    }
    for (const char* module : {"skin", "uv_shading", "eye"}) {
        if (compact_) gpu_.define(module, "YR_COMPACT");
    }
    if (package.has("yr_albedo")) {
        gpu_.define("skin", "YR_ALBEDO");
        gpu_.define("uv_shading", "YR_ALBEDO");
    }
    if (compact_) gpu_.define("corner_split", "YR_COMPACT");
    auto mesh = build_portrait_mesh(package);
    if (!mesh) return std::unexpected(mesh.error());
    create_skin(package, *person);
    create_mesh(*mesh);
    create_eyes(package);
    create_extra(package, *mesh);
    create_light_maps();
    if (desc.hair) create_hair(package);
    gpu_.check(pool_->gpu.status());
    return gpu_.status();
}

void PortraitRendererImpl::create_mesh(const PortraitMesh& m) {
    pool_->share_mesh(m);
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
    t["previous_corners"] = t["previous_corners_rw"] = gpu_.buffer("previous_corners", corners * 12, BufferUse::Storage);
    t["rest_positions"] = gpu_.buffer("rest_positions", std::vector<f32>(m.positions.begin(), m.positions.begin() + static_cast<std::ptrdiff_t>(usize{m.skin_vertices} * 3)));
    t["eyeball_positions"] = gpu_.buffer("eyeball_positions", std::vector<f32>(m.positions.begin() + static_cast<std::ptrdiff_t>(usize{m.skin_vertices} * 3), m.positions.end()));
    t["rest_normals"] = gpu_.buffer("rest_normals", m.rest_normals);
    t["welded_id"] = gpu_.buffer("welded_id", welded);
    t["zone_values"] = gpu_.buffer("zone_values", m.zones);
    t["patch_triangles"] = gpu_.buffer("patch_triangles", m.patch_corner_ids);
    t["zone_range"] = gpu_.uniform("zone_range", m.zone_range);
    t["patch_coarse"] = gpu_.buffer("patch_corners", m.patch_corners);
    t["patch_vertices"] = gpu_.buffer("patch_coarse_corners", m.patch_coarse_corners);
    t["patch_nodes"] = gpu_.buffer("patch_nodes", m.patch_nodes);
    t["patch_cover_bits"] = gpu_.buffer("patch_cover_bits", m.patch_cover_bits);
    t["patch_params"] = patch_params_ = gpu_.uniform("patch_params", patch_);
    t["motion_amount"] = t["motion_amount_rw"] = motion_amount_ = gpu_.buffer("motion_amount", 16, BufferUse::Storage);
    t["head_matrix"] = head_matrix_ = gpu_.uniform("head_matrix", Mat4(1.0f));
    t["S"] = scene_constants_ = gpu_.uniform("scene", scene_data_);

    const PortraitBvh tree = build_portrait_bvh(m.positions, m.proxy);
    t["bvh_nodes"] = gpu_.buffer("bvh_nodes", tree.nodes);
    t["bvh_corner_ids"] = gpu_.buffer("bvh_corner_ids", tree.corners);
    tree_levels_ = tree.levels;
    for (usize i = 0; i + 1 < tree_levels_.size(); ++i) {
        tree_ranges_.push_back(gpu_.uniform("bvh_range", std::array<u32, 4>{tree_levels_[i], tree_levels_[i + 1] - tree_levels_[i], 0, 0}));
    }
    t["refit_range"] = tree_ranges_.front();
}

void PortraitRendererImpl::create_skin(const PortraitPackage& package, const PersonSettings& person) {
    const bool own_cells = !compact_ && package.has("cell_tiles");
    SkinCells cells = own_cells ? bake_skin_cells(gpu_, package, "skin_fields", person.seed) : pool_->cells;
    const auto maps = bake_skin_maps(gpu_, package, cells);
    if (!maps) return gpu_.fail(maps.error());
    auto& t = gpu_.table;
    if (own_cells) {
        t["skin_nodes"] = cells.nodes;
        t["skin_cells"] = cells.records;
        gpu_.release(cells.pore_list);
    } else {
        gpu_.define("skin", "YR_POOL_CELLS");
        gpu_.define("uv_shading", "YR_POOL_CELLS");
        t["skin_dome"] = gpu_.buffer("skin_dome", read_entry(gpu_, package, "dome_table").bytes);
    }
    if (compact_) {
        const CompactSkinMaps c = compact_skin_maps(gpu_, *maps);
        t["skin_height_coarse"] = c.height_coarse;
        t["skin_height_fine"] = c.height_fine;
        t["skin_height_scale"] = c.height_scale;
        t["skin_colour_tex"] = c.colour;
        t["skin_moment_tex"] = c.moment;
        t["skin_param_tex"] = c.parameters;
        t["skin_block_tex"] = c.blocks;
        t["hair_shadow_tex"] = compressed_entry(gpu_, package, "hair_shadow", Format::BC7_UNORM);
    } else {
        t["skin_height_layers"] = maps->height;
        t["skin_colour_layers"] = maps->colour;
        t["hair_shadow_tex"] = entry_texture(gpu_, package, "hair_shadow", Format::RGBA8_UNORM);
    }
    if (package.has("yr_albedo")) t["yr_albedo_tex"] = entry_texture(gpu_, package, "yr_albedo", Format::RGBA8_SRGB);
    const auto face = entry_texture(gpu_, package, "face_state", Format::RGBA16_FLOAT);
    t["face_state_tex"] = face;
    // Blood flow at rest is also the second layer of the face state.
    const auto state = read_entry(gpu_, package, "face_state").bytes, blood = read_entry(gpu_, package, "blood_flow").bytes;
    const bool resting = state.size() == 2 * blood.size() && std::equal(blood.begin(), blood.end(), state.end() - static_cast<std::ptrdiff_t>(blood.size()));
    t["blood_map"] = resting ? Resource{face, 0, 1} : Resource{entry_texture(gpu_, package, "blood_flow", Format::RGBA16_FLOAT)};
    t["skin_constant_table"] = gpu_.buffer("skin_constants", read_entry(gpu_, package, "skin_constants").bytes, BufferUse::Uniform);
    auto settings = read_entry(gpu_, package, "skin_settings").as<f32>(); // struct SkinParams, whose last rows are PersonSettings
    settings.insert(settings.end(), {person.portrait_marks, person.ear_glow, person.shirt, 0.0f});
    settings.insert(settings.end(), person.neckline.begin(), person.neckline.end());
    settings.insert(settings.end(), person.lid_fold.begin(), person.lid_fold.end());
    settings.insert(settings.end(), person.lid_line.begin(), person.lid_line.end());
    settings.insert(settings.end(), person.nostril.begin(), person.nostril.end());
    settings.insert(settings.end(), person.eye.begin(), person.eye.end());
    t["skin_params"] = gpu_.buffer("skin_settings", settings, BufferUse::Uniform);
    const auto pose = read_entry(gpu_, package, "head_pose").as<f32>();
    if (pose.size() >= 16) std::memcpy(&rest_pose_, pose.data(), sizeof(rest_pose_));
}

void PortraitRendererImpl::create_eyes(const PortraitPackage& package) {
    auto& t = gpu_.table;
    const auto picture = [&](std::string_view name, Format full, Format compressed) {
        return compact_ ? compressed_entry(gpu_, package, name, compressed) : entry_texture(gpu_, package, name, full);
    };
    t["iris_colour_tex"] = picture("iris_colour", Format::RGBA8_SRGB, Format::BC7_SRGB);
    t["iris_height_tex"] = entry_texture(gpu_, package, "iris_height", Format::R16_FLOAT);
    t["sclera_vein_tex"] = picture("sclera_veins", Format::R8_UNORM, Format::BC5_UNORM);
    t["sclera_detail_tex"] = picture("sclera_detail", Format::RGBA8_UNORM, Format::BC7_UNORM);
    const PackageArray lash = read_entry(gpu_, package, "lash_occlusion");
    for (usize i = 0; i < 2; ++i) {
        const std::string side = i == 0 ? "eye_left" : "eye_right";
        eyes_[i].data = gpu_.buffer(side, read_entry(gpu_, package, side).bytes);
        eyes_[i].frame = gpu_.buffer(side + "_frame", read_entry(gpu_, package, side + "_frame").bytes, BufferUse::Uniform);
        eyes_[i].previous = gpu_.buffer(side + "_previous", 64, BufferUse::Storage);
        eyes_[i].first_index = i == 0 ? 0u : 43'842u;
        eyes_[i].lash = gpu_.texture({.width = 1024, .height = 128, .format = Format::RG8_UNORM, .debug_name = "portrait_" + side + "_lash"});
        gpu_.upload(eyes_[i].lash, std::span(lash.bytes).subspan(i * lash.bytes.size() / 2, lash.bytes.size() / 2));
    }
    // One interleaved stream: position, normal, parameters, previous position (the eyelids do not move in E1).
    const auto p = read_entry(gpu_, package, "eye_mesh_positions").as<f32>();
    const auto n = read_entry(gpu_, package, "eye_mesh_normals").as<f32>();
    const auto e = read_entry(gpu_, package, "eye_mesh_params").as<f32>();
    std::vector<f32> stream;
    for (usize i = 0; i < p.size() / 3 && gpu_.ok(); ++i) {
        stream.insert(stream.end(), {p[i * 3], p[i * 3 + 1], p[i * 3 + 2], n[i * 3], n[i * 3 + 1], n[i * 3 + 2], e[i * 4], e[i * 4 + 1],
                                     e[i * 4 + 2], e[i * 4 + 3], p[i * 3], p[i * 3 + 1], p[i * 3 + 2]});
    }
    eye_vertices_ = gpu_.buffer("eye_vertices", stream, BufferUse::Vertex);
}

void PortraitRendererImpl::create_light_maps() {
    constexpr Format kHdr = Format::RGBA16_FLOAT;
    auto& t = gpu_.table;
    light_layers_ = uv_map(gpu_, "light_layers", kLightMap, kHdr, kLightLayers);
    bounce_ = uv_map(gpu_, "bounce_map", kScatterMap, kHdr);
    t["scatter_layers"] = scatter_ = uv_map(gpu_, "scatter_layers", kScatterMap, kHdr, 3);
    t["outgoing_map"] = outgoing_ = uv_map(gpu_, "outgoing_map", kScatterMap, kHdr);
    t["uv_layer_index"] = gpu_.uniform("uv_layer_index", std::array<u32, 4>{0, 1, 2, 0});
    for (u32 i = 0; i < 2; ++i) uv_tasks_[i] = gpu_.uniform("uv_task", Vec4(static_cast<f32>(i), 0.0f, 0.0f, 0.0f));
}

} // namespace yr::render::portrait
