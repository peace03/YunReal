// Phase J-3: skin and eye look of a SkinnedCharacter. A character with a non-empty `skin` field gets its bind
// data (thickness, face landmarks, fitted eyeballs) uploaded once per (character, recipe); render::SkinShading
// then replaces the lit colour of its pixels. The body itself is the ordinary draw, the eyeballs are one extra
// rigid draw. Characters without the field never reach this file: no pipeline, buffer or pass exists then.

#include "runtime_character_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

using namespace character_detail;

namespace {

using Clock = std::chrono::steady_clock;
constexpr usize kMaxRecipeBytes = 64 * 1024;

/// Everything of the material but the textures.
[[nodiscard]] render::SkinMaterial to_material(const animation::SkinRecipe& r) {
    render::SkinMaterial m;
    m.tile_m = r.maps.tile_m;
    m.color = r.tone.color;
    m.map_strength = r.tone.map_strength;
    m.blotches = r.tone.blotches;
    m.redness = r.tone.redness;
    m.lips = r.tone.lips;
    m.lips_strength = r.tone.lips_strength;
    m.roughness = r.surface.roughness;
    m.roughness_map = r.surface.roughness_map;
    m.bump = r.surface.bump;
    m.oil = r.surface.oil;
    m.specular = r.surface.specular;
    m.scatter = r.scatter.strength;
    m.scatter_width = r.scatter.width;
    m.transmission = r.scatter.transmission;
    m.brow_color = r.brows.color;
    m.brow_strength = r.brows.strength;
    m.lash_line = r.brows.lash_line;
    m.iris = r.eyes.iris;
    m.iris_inner = r.eyes.iris_inner;
    m.sclera = r.eyes.sclera;
    m.iris_radius_m = r.eyes.iris_radius_mm * 0.001f;
    m.pupil = r.eyes.pupil;
    m.veins = r.eyes.veins;
    m.eye_roughness = r.eyes.roughness;
    m.lid_shadow = r.eyes.lid_shadow;
    m.gaze_rad = {glm::radians(r.eyes.gaze_deg[0]), glm::radians(r.eyes.gaze_deg[1])};
    m.seed = static_cast<f32>(r.eyes.seed % 1024u);
    m.half_res_scatter = r.scatter.half_res;
    m.lash_color = r.lashes.color;
    m.lash_width_m = r.lashes.width_mm * 0.001f;
    m.lash_ao = r.lashes.enabled ? r.lashes.contact_ao : 0.0f;
    const animation::SkinPortraitRecipe& p = r.portrait;
    if (p.enabled) {
        m.portrait = {.enabled = true, .flush = p.flush, .flush_color = p.flush_color, .lid_tint = p.lid_tint, .crease_m = p.crease_mm * 0.001f,
                      .crease_shade = p.crease_shade, .limbus = p.limbus, .lip_gradient = p.lip_gradient, .lip_lines = p.lip_lines,
                      .lip_gloss = p.lip_gloss, .catchlight = p.catchlight, .tear = p.tear, .scalp_shade = p.scalp_shade};
    }
    const animation::BrowStrandRecipe& b = r.brow_strands;
    if (b.enabled) {
        m.portrait.brow_color = b.color;
        m.portrait.brow_tint = b.tint;
        m.portrait.brow_opacity = b.opacity;
        m.portrait.brow_width_m = b.width_mm * 0.001f;
    }
    return m;
}

/// Phase J-4: sizes that depend on the face: the crease and the brows' place for the shade under their strands.
void place_portrait(render::SkinMaterial& m, const animation::SkinRecipe& r) {
    render::SkinPortrait& p = m.portrait;
    const f32 mm = 0.001f * m.head_height / 0.25f;
    p.crease_m = r.portrait.crease_mm * mm;
    if (!r.brow_strands.enabled) return;
    const animation::BrowStrandRecipe& b = r.brow_strands;
    p.brow_height = b.height_mm * mm;
    p.brow_arch = b.arch_mm * mm;
    p.brow_drop = b.tail_drop_mm * mm;
    p.brow_tilt = b.tilt_mm * mm;
    p.brow_half = 0.5f * b.thickness_mm * mm;
    for (usize i = 0; i < 2; ++i) {
        p.brow_inner[i] = b.inner * m.eyes[i].half_width;
        p.brow_outer[i] = b.outer * m.eyes[i].half_width;
    }
}

[[nodiscard]] Result<animation::SkinRecipe> read_recipe(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Skin recipe not found.", key_of(file));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.size() > kMaxRecipeBytes) return make_error(ErrorCode::InvalidArgument, "Skin recipe is larger than 64 KB.", key_of(file));
    return animation::parse_skin_recipe(text);
}

} // namespace

EngineRuntime::Impl::CharacterRuntime::SkinSet::~SkinSet() {
    for (const u32 s : {body, eyes}) {
        if (s != 0) owner->remove_surface(*device, s);
    }
    if (lashes != 0) owner->remove_lashes(*device, lashes);
    for (const auto b : {eye_vb, eye_ib}) {
        if (b.is_valid()) device->destroy_buffer(b);
    }
}

Result<std::shared_ptr<EngineRuntime::Impl::CharacterRuntime::SkinSet>> EngineRuntime::Impl::CharacterRuntime::skin_set(
    const std::filesystem::path& scene_dir, const std::string& source, Asset& a) {
    const std::filesystem::path file = detail::resolve_scene_asset_path(scene_dir, source);
    const std::string key = a.asset->path + "|" + key_of(file);
    if (const auto it = skin_sets.find(key); it != skin_sets.end()) {
        if (auto live = it->second.lock()) return live;
    }
    auto recipe = read_recipe(file);
    if (!recipe) return std::unexpected(recipe.error());
    build_face(a); // counts its own time in load_ms
    const auto t0 = Clock::now();
    const animation::SkinnedMeshData& mesh = a.asset->rig.meshes.front();
    auto set = std::make_shared<SkinSet>();
    set->owner = &skin_shading;
    set->device = device;
    set->name = recipe->name;
    const std::array<const std::string*, 3> maps{&recipe->maps.color, &recipe->maps.gray, &recipe->maps.normal};
    for (usize i = 0; i < maps.size(); ++i) {
        if (!maps[i]->empty()) set->maps[i] = file.parent_path() / from_utf8(*maps[i]);
    }
    render::SkinMaterial& m = set->material;
    m = to_material(*recipe);

    // Face landmarks in bind space; a character without a face keeps plain skin.
    std::vector<animation::EyeOpening> openings;
    std::vector<u32> folds;
    const bool wrinkles = recipe->wrinkles.strength > 0.0f && a.face;
    if (a.face) {
        const facial::FaceLandmarks& l = a.face_report.landmarks;
        const i32 head = animation::find_joint(a.asset->rig.skin.joints, "head");
        set->joint = static_cast<u32>(head);
        animation::SkinFaceInput f{.head_joint = Vec3(glm::inverse(a.asset->rig.skin.inverse_bind_matrices[set->joint])[3]),
                                   .head_height = l.head_height,
                                   .mouth_centre = l.mouth_center,
                                   .mouth_left = l.mouth_corner_left,
                                   .mouth_right = l.mouth_corner_right,
                                   .eye = {l.eye_left, l.eye_right},
                                   .eye_half_width = l.eye_half_width,
                                   .nose_tip = l.nose_tip,
                                   .chin = l.chin,
                                   .rims = a.face_regions.pinned_rims};
        if (f.eye[0].x < f.eye[1].x) std::swap(f.eye[0], f.eye[1]);
        m.head = f.head_joint;
        m.head_height = f.head_height;
        m.mouth = f.mouth_centre;
        m.mouth_half_width = 0.5f * std::abs(f.mouth_left.x - f.mouth_right.x);
        m.nose = f.nose_tip;
        m.chin = f.chin;
        for (u32 side = 0; side < 2u; ++side) {
            auto e = animation::fit_eye(mesh.positions, f, side);
            if (!e) {
                spdlog::warn("Skin {}: eye {}: {}", recipe->name, side, describe(e.error()));
                continue;
            }
            m.eyes[side] = {.centre = e->centre, .half_width = e->half_width, .upper = e->upper, .lower = e->lower, .ball = e->ball, .radius = e->radius};
            const auto still = [](u32) { return Vec3(0.0f); };
            m.eyes[side].curve = {animation::lid_curve(*e, mesh.positions, still, true), animation::lid_curve(*e, mesh.positions, still, false)};
            if (recipe->eyes.enabled) openings.push_back(*e);
            set->openings[side] = std::move(*e);
        }
        place_portrait(m, *recipe);
        if (wrinkles) {
            set->wrinkles = recipe->wrinkles;
            folds = animation::wrinkle_mask(mesh.positions, mesh.normals, f);
            set->strain = facial::build_face_strain(mesh.positions, mesh.indices, a.face->union_vertices);
        }
    }

    // A refined face is measured on its source vertices: the search costs the square of their density.
    const usize source_n = a.face_parents.empty() ? mesh.positions.size() : a.rest_normals.size();
    std::vector<f32> thickness = animation::skin_thickness(std::span(mesh.positions).first(source_n), std::span(mesh.normals).first(source_n),
                                                           a.face_parents.empty() ? std::span(a.indices).first(a.lod[0][1]) : std::span(a.rest_indices));
    for (const auto& [i, j] : a.face_parents) thickness.push_back(0.5f * (thickness[i] + thickness[j]));
    auto body = skin_shading.add_surface(*device, mesh.positions, mesh.normals, thickness, folds);
    if (!body) return std::unexpected(body.error());
    set->body = *body;
    if (auto r = skin_shading.prepare(*device, wrinkles, recipe->scatter.half_res, recipe->portrait.enabled); !r) return std::unexpected(r.error());
    if (recipe->lashes.enabled) {
        const animation::LashSet l = animation::make_lashes(mesh.positions, set->openings, recipe->lashes);
        std::vector<render::SkinLash> strands, cards;
        for (const auto& lid : l.lids) {
            const u32 flags = (lid.eye << 31u) | (lid.upper ? 0u : 1u << 30u);
            const auto put = [&](const animation::LashStrand& s, std::vector<render::SkinLash>& to) {
                to.push_back({.a = s.a | flags, .b = s.b, .t = s.t, .length_m = s.length_m, .fan = s.fan, .start = s.start, .curl = s.curl, .along = s.along});
            };
            for (u32 i = 0; i < lid.count; ++i) put(l.strands[lid.first + i], strands);
            for (u32 i = 0; i < lid.card_columns; ++i) put(l.cards[lid.first_card + i], cards);
        }
        if (recipe->brow_strands.enabled) {
            for (const auto& s : animation::make_brows(mesh.positions, mesh.normals, std::span(a.indices).first(a.lod[0][1]), set->openings, m.head_height, recipe->brow_strands)) {
                strands.push_back({.a = s.a | 1u << 29u, .b = s.b, .t = s.t, .length_m = s.length_m, .fan = s.fan, .start = s.start, .curl = s.curl, .along = s.along});
            }
        }
        if (!strands.empty()) {
            auto id = skin_shading.add_lashes(*device, {.strands = strands, .cards = cards, .columns = l.lids.front().card_columns, .per_lid = recipe->lashes.count});
            if (!id) return std::unexpected(id.error());
            set->lashes = *id;
        }
    }
    if (!openings.empty()) {
        animation::EyeMesh eye = animation::make_eye_mesh(openings, recipe->portrait.teeth ? 0.1f : 0.0f);
        const auto append = [&](const animation::EyeMesh& part) {
            const u32 base = static_cast<u32>(eye.positions.size());
            eye.positions.insert(eye.positions.end(), part.positions.begin(), part.positions.end());
            eye.normals.insert(eye.normals.end(), part.normals.begin(), part.normals.end());
            for (const u32 v : part.indices) eye.indices.push_back(base + v);
        };
        if (recipe->portrait.enabled && recipe->portrait.teeth) {
            const animation::TeethMesh teeth = animation::make_teeth(m.mouth, m.head_height);
            append(teeth.upper);
            append(teeth.lower);
            set->jaw_indices = static_cast<u32>(teeth.lower.indices.size());
            set->jaw_pivot = a.face_report.landmarks.jaw_pivot;
            set->jaw_scale = m.head_height / 0.25f;
        }
        auto eyes = skin_shading.add_surface(*device, eye.positions, eye.normals, {});
        if (!eyes) return std::unexpected(eyes.error());
        set->eyes = *eyes;
        std::vector<asset::Vertex> vertices(eye.positions.size());
        for (usize i = 0; i < vertices.size(); ++i) {
            vertices[i].position = {eye.positions[i].x, eye.positions[i].y, eye.positions[i].z};
            vertices[i].normal = {eye.normals[i].x, eye.normals[i].y, eye.normals[i].z};
        }
        std::vector<u32> indices(3u, 0u); // the cascades get this one empty triangle: the head casts the shadow
        indices.insert(indices.end(), eye.indices.begin(), eye.indices.end());
        set->eye_indices = static_cast<u32>(eye.indices.size()) - set->jaw_indices;
        const auto upload = [&](rhi::BufferHandle& out, const void* data, usize bytes, bool index) -> Result<void> {
            auto b = device->create_buffer({.size_bytes = bytes, .vertex_buffer = !index, .index_buffer = index, .debug_name = "skin_eyes"});
            if (!b) return std::unexpected(b.error());
            out = *b;
            return device->upload_buffer(out, {static_cast<const u8*>(data), bytes});
        };
        if (auto r = upload(set->eye_vb, vertices.data(), vertices.size() * sizeof(asset::Vertex), false); !r) return std::unexpected(r.error());
        if (auto r = upload(set->eye_ib, indices.data(), indices.size() * sizeof(u32), true); !r) return std::unexpected(r.error());
    }
    load_ms += std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    skin_sets[key] = set;
    return set;
}

void EngineRuntime::Impl::CharacterRuntime::drop_skin(Instance& inst) {
    if (inst.skin_look && inst.skin_look->set) device->wait_idle(); // rare: a frame in flight may still read the buffers
    if (inst.skin_look && inst.skin_look->tension.is_valid()) device->destroy_buffer(inst.skin_look->tension);
    inst.skin_look.reset();
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_skin(Instance& inst, const std::string& want, Asset& a,
                                                                const std::filesystem::path& scene_dir, std::span<const Mat4> palette) {
    if (inst.skin_look && inst.skin_look->source != want) drop_skin(inst);
    if (want.empty()) return {};
    if (!inst.skin_look) {
        inst.skin_look = std::make_unique<SkinLook>(); // kept on failure: not retried every frame
        inst.skin_look->source = want;
        auto set = skin_set(scene_dir, want, a);
        if (!set) return std::unexpected(set.error());
        inst.skin_look->set = std::move(*set);
    }
    if (!inst.skin_look->set) return {};
    inst.skin_look->pose = palette[inst.skin_look->set->joint];
    return update_skin_face(inst, a);
}

Result<void> EngineRuntime::Impl::CharacterRuntime::update_skin_face(Instance& inst, const Asset& a) {
    SkinLook& k = *inst.skin_look;
    const SkinSet& s = *k.set;
    k.face.reset();
    if (!inst.facial || !a.face || inst.facial->applied_targets == 0) return {};
    if (s.lashes == 0 && s.wrinkles.strength <= 0.0f) return {};
    const Facial& f = *inst.facial;
    const std::vector<u32>& ids = a.face->union_vertices;
    auto face = std::make_shared<render::SkinFaceFrame>();
    const std::span<const Vec3> positions = a.asset->rig.meshes.front().positions;
    const auto delta = [&](u32 v) {
        const auto it = std::ranges::lower_bound(ids, v);
        return it != ids.end() && *it == v ? f.deltas[static_cast<usize>(it - ids.begin())] : Vec3(0.0f);
    };
    face->lids = true;
    for (usize i = 0; i < 2; ++i) {
        const animation::EyeOpening& e = s.openings[i];
        face->upper[i] = e.upper;
        face->lower[i] = e.lower;
        if (e.half_width > 0.0f) (void)animation::morph_lids(e, positions, delta, face->upper[i], face->lower[i]); // else the rest margins
        if (s.material.portrait.enabled) face->curve[i] = {animation::lid_curve(e, positions, delta, true), animation::lid_curve(e, positions, delta, false)};
    }
    if (s.wrinkles.strength > 0.0f) {
        const facial::WrinkleWeights w = facial::wrinkle_weights(f.player.weights());
        const facial::FaceLandmarks& l = a.face_report.landmarks;
        const bool left_is_plus = l.eye_left.x >= l.eye_right.x;
        face->fold_left = left_is_plus ? w.left : w.right;
        face->fold_right = left_is_plus ? w.right : w.left;
        face->fold_strength = s.wrinkles.strength;
        face->fold_tension = s.wrinkles.tension;
        if (s.wrinkles.tension > 0.0f && !s.strain.edges.empty()) {
            if (!k.tension.is_valid()) {
                auto b = device->create_buffer({.size_bytes = positions.size() * sizeof(u32), .storage_buffer = true, .debug_name = "skin_tension"});
                if (!b) return std::unexpected(b.error());
                k.tension = *b;
                k.packed.assign(positions.size(), 0u);
                k.strain.assign(ids.size(), Vec2(0.0f));
            }
            facial::face_tension(s.strain, f.deltas, k.strain);
            const auto unorm = [](f32 v) { return static_cast<u32>(std::clamp(2.0f * v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
            for (usize i = 0; i < ids.size(); ++i) k.packed[ids[i]] = unorm(k.strain[i].x) | (unorm(k.strain[i].y) << 16u);
            if (auto r = device->upload_buffer(k.tension, {reinterpret_cast<const u8*>(k.packed.data()), k.packed.size() * sizeof(u32)}); !r) return r;
            face->tension = k.tension;
        }
    }
    k.face = std::move(face);
    return {};
}

void EngineRuntime::Impl::CharacterRuntime::emit_skin(Instance& inst, const render::PbrDrawItem& body, const Mat4& model, const TextureLookup& texture,
                                                      std::vector<render::PbrDrawItem>& draws) {
    SkinLook& k = *inst.skin_look;
    if (!k.set) return;
    SkinSet& s = *k.set;
    // Asked for every frame like any other material, so a level change keeps (or reloads) the maps.
    std::array<rhi::TextureHandle, 3> maps{};
    for (usize i = 0; i < maps.size(); ++i) {
        if (!s.maps[i].empty()) maps[i] = texture(s.maps[i], i == 0u);
    }
    if (!s.shared || maps != std::array{s.material.color_tex, s.material.gray_tex, s.material.normal_tex}) {
        s.material.color_tex = maps[0];
        s.material.gray_tex = maps[1];
        s.material.normal_tex = maps[2];
        s.shared = std::make_shared<const render::SkinMaterial>(s.material);
    }
    std::array<f32, 3> scalp{};
    if (inst.hair && inst.hair->set) scalp = {inst.hair->set->groom.scalp_height, inst.hair->set->groom.scalp_middle_z, inst.hair->set->groom.hairline_shift};
    skin_draws.push_back({.surface = s.body, .eye = false, .vertex_buffer = body.vertex_buffer, .index_buffer = body.index_buffer,
                          .first_index = body.first_index, .index_count = body.index_count, .model = body.model_matrix, .material = s.shared,
                          .face = k.face, .lashes = s.lashes, .scalp = scalp, .head = to_arr(k.pose)});
    if (s.eyes == 0) return;
    const Mat4 head = model * k.pose;
    const Mat4 prev = k.has_prev ? k.prev_head : head;
    // The lower teeth ride on the jaw exactly as the skin of the chin does (face_shapes.cpp).
    Mat4 jaw = head;
    std::array<f32, 3> parted{};
    if (s.jaw_indices != 0 && inst.facial) {
        namespace ak = facial::arkit;
        const facial::ArkitWeights& w = inst.facial->player.weights();
        const f32 rad = glm::radians(facial::FaceBuildParams{}.jaw_open_deg), open = w[ak::jawOpen], reach = 0.006f * s.jaw_scale;
        const Mat4 turned = glm::translate(Mat4(1.0f), s.jaw_pivot) * glm::rotate(Mat4(1.0f), rad, Vec3(1.0f, 0.0f, 0.0f)) * glm::translate(Mat4(1.0f), -s.jaw_pivot);
        Mat4 moved = Mat4(1.0f) * (1.0f - open) + turned * open; // a morph is linear in its weight
        moved[3] += Vec4(reach * (w[ak::jawLeft] - w[ak::jawRight]), 0.0f, reach * w[ak::jawForward], 0.0f);
        jaw = head * moved;
        parted[0] = std::clamp(5.0f * open + 1.5f * (w[ak::mouthUpperUpLeft] + w[ak::mouthUpperUpRight] + w[ak::mouthLowerDownLeft] + w[ak::mouthLowerDownRight]) + w[ak::mouthFunnel], 0.0f, 1.0f);
    }
    const Mat4 prev_jaw = k.has_prev ? k.prev_jaw : jaw;
    k.prev_head = head;
    k.prev_jaw = jaw;
    k.has_prev = true;
    render::PbrMaterialData mat{};
    mat.base_color_factor = {s.material.sclera[0], s.material.sclera[1], s.material.sclera[2], 1.0f};
    mat.roughness_factor = s.material.eye_roughness;
    mat.metallic_factor = 0.0f;
    render::PbrDrawItem d{.model_matrix = to_arr(head),
                          .prev_model_matrix = to_arr(prev),
                          .vertex_buffer = s.eye_vb,
                          .index_buffer = s.eye_ib,
                          .index_count = s.eye_indices,
                          .first_index = 3u,
                          .material = mat};
    d.deform.shadow_range = {0u, 3u};
    if (s.jaw_indices != 0) {
        render::PbrDrawItem low = d;
        low.model_matrix = to_arr(jaw);
        low.prev_model_matrix = to_arr(prev_jaw);
        low.first_index = 3u + s.eye_indices;
        low.index_count = s.jaw_indices;
        draws.push_back(std::move(low));
        skin_draws.push_back({.surface = s.eyes, .eye = true, .vertex_buffer = s.eye_vb, .index_buffer = s.eye_ib, .first_index = 3u + s.eye_indices,
                              .index_count = s.jaw_indices, .model = to_arr(jaw), .material = s.shared, .face = k.face, .scalp = parted});
    }
    draws.push_back(std::move(d));
    skin_draws.push_back({.surface = s.eyes, .eye = true, .vertex_buffer = s.eye_vb, .index_buffer = s.eye_ib,
                          .first_index = 3u, .index_count = s.eye_indices, .model = to_arr(head), .material = s.shared, .face = k.face, .scalp = parted});
}

Result<void> EngineRuntime::Impl::register_skin_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                       const render::PbrLightData& lights) {
    if (!characters || characters->skin_draws.empty()) return {};
    auto r = characters->skin_shading.register_with_rdg(graph, camera, lights, characters->skin_draws, [this]() -> render::HairSunShadow {
        const auto s = pbr_pipeline.last_sun_shadow();
        return {.csm = s.csm, .texel = s.texel, .prefilter_max_mip = s.prefilter_max_mip, .ibl = pbr_pipeline.current_ibl()};
    });
    if (!r) return std::unexpected(r.error());
    return {};
}

#else

Result<void> EngineRuntime::Impl::register_skin_passes(render::RenderGraph&, const render::PbrCameraData&, const render::PbrLightData&) {
    return {};
}

#endif

} // namespace yr::runtime
