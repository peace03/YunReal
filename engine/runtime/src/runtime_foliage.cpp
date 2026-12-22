// ECR-G03/G04 runtime foliage: scatters the FoliageField of the rendered Terrain entity, uploads
// species meshes (with COLOR_0 wind weights) and baked impostors, and feeds the PBR pipeline the
// per-frame wind (first WindSettings) and interactors (CharacterController feet).
#include "runtime_internal.hpp"
#include "yunreal/core/profile.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <future>
#include <limits>

namespace yr::runtime {

namespace {

/// The renderer's holes (first kMaxTerrainHoles valid ones) as local XZ rectangles.
[[nodiscard]] std::vector<std::array<f32, 4>> foliage_holes(const ecs::Terrain& t) {
    std::vector<std::array<f32, 4>> out;
    for (const ecs::TerrainHole& h : t.holes) {
        if (ecs::terrain_hole_valid(h) && out.size() < ecs::kMaxTerrainHoles) {
            out.push_back({h.min[0], h.min[1], h.max[0], h.max[1]});
        }
    }
    return out;
}

[[nodiscard]] render::FoliageBounds mesh_bounds(const asset::MeshAsset& m) {
    Vec3 lo(std::numeric_limits<f32>::max());
    Vec3 hi(std::numeric_limits<f32>::lowest());
    for (const auto& v : m.vertices) {
        lo = glm::min(lo, Vec3(v.position[0], v.position[1], v.position[2]));
        hi = glm::max(hi, Vec3(v.position[0], v.position[1], v.position[2]));
    }
    const Vec3 c = (lo + hi) * 0.5f;
    f32 r = 0.0f;
    for (const auto& v : m.vertices) r = std::max(r, glm::length(Vec3(v.position[0], v.position[1], v.position[2]) - c));
    return {.center = {c.x, c.y, c.z}, .radius = std::max(r, 1e-3f), .height = std::max(hi.y, 1e-3f)};
}

} // namespace

namespace detail {

FoliageMergedMesh merge_foliage_model(const CachedGpuModel& model) {
    FoliageMergedMesh out;
    asset::MeshAsset& dst = out.mesh;
    const bool any_colors = std::ranges::any_of(model.meshes, [](const CachedGpuMesh& g) { return !g.cpu_mesh.colors.empty(); });
    // A model without node placements (procedural / fallback) draws each mesh once, untransformed.
    std::vector<CachedModelInstance> placements = model.instances;
    if (placements.empty()) {
        for (u32 i = 0; i < model.meshes.size(); ++i) placements.push_back({.mesh_index = i});
    }
    for (const CachedModelInstance& inst : placements) {
        if (inst.mesh_index >= model.meshes.size()) continue;
        const CachedGpuMesh& g = model.meshes[inst.mesh_index];
        const asset::MeshAsset& src = g.cpu_mesh;
        if (src.vertices.empty() || src.indices.empty()) continue;
        Mat4 world(1.0f);
        std::memcpy(&world[0][0], inst.world.data(), sizeof(f32) * 16u);
        const glm::mat3 linear(world);
        const glm::mat3 normal_m = glm::transpose(glm::inverse(linear));
        const bool mirrored = glm::determinant(linear) < 0.0f;
        const auto base = static_cast<u32>(dst.vertices.size());
        for (usize i = 0; i < src.vertices.size(); ++i) {
            asset::Vertex v = src.vertices[i];
            const Vec3 p = Vec3(world * glm::vec4(v.position[0], v.position[1], v.position[2], 1.0f));
            Vec3 n = normal_m * Vec3(v.normal[0], v.normal[1], v.normal[2]);
            Vec3 t = linear * Vec3(v.tangent[0], v.tangent[1], v.tangent[2]);
            n = glm::length(n) > 1e-12f ? glm::normalize(n) : Vec3(0.0f, 1.0f, 0.0f);
            t = glm::length(t) > 1e-12f ? glm::normalize(t) : Vec3(1.0f, 0.0f, 0.0f);
            v.position = {p.x, p.y, p.z};
            v.normal = {n.x, n.y, n.z};
            v.tangent = {t.x, t.y, t.z, mirrored ? -v.tangent[3] : v.tangent[3]};
            dst.vertices.push_back(v);
            if (any_colors) dst.colors.push_back(i < src.colors.size() ? src.colors[i] : 0xFF000000u);
        }
        const auto first = static_cast<u32>(dst.indices.size());
        for (usize i = 0; i + 2 < src.indices.size(); i += 3) {
            // A mirroring node transform flips the winding back.
            dst.indices.push_back(base + src.indices[i]);
            dst.indices.push_back(base + src.indices[mirrored ? i + 2 : i + 1]);
            dst.indices.push_back(base + src.indices[mirrored ? i + 1 : i + 2]);
        }
        if (dst.name.empty()) dst.name = src.name;
        if (g.parts.empty()) {
            out.parts.push_back({.first_index = first, .index_count = static_cast<u32>(dst.indices.size()) - first});
            out.names.push_back({.material = {}, .mesh = src.name});
        } else {
            for (const CachedMeshPart& p : g.parts) {
                CachedMeshPart q = p;
                q.first_index += first;
                out.parts.push_back(std::move(q));
                out.names.push_back({.material = p.material_name, .mesh = src.name});
            }
        }
    }
    return out;
}

bool part_material_matches(const ecs::FoliagePartMaterial& o, const FoliagePartNames& part, usize part_index) {
    return o.part == part.material || o.part == part.mesh || o.part == "#" + std::to_string(part_index);
}

FoliagePartAssignment assign_foliage_part_materials(std::span<const FoliagePartNames> parts,
                                                    std::span<const ecs::FoliagePartMaterial> overrides) {
    FoliagePartAssignment out;
    out.per_part.resize(parts.size());
    const usize n = std::min<usize>(overrides.size(), 16u);
    for (usize oi = 0; oi < n; ++oi) {
        const ecs::FoliagePartMaterial& o = overrides[oi];
        if (o.part.empty() || o.material.empty()) continue;
        bool matched = false;
        for (usize pi = 0; pi < parts.size(); ++pi) {
            if (part_material_matches(o, parts[pi], pi)) {
                out.per_part[pi].push_back(oi);
                matched = true;
            }
        }
        if (!matched) out.unmatched.push_back(oi);
    }
    return out;
}

} // namespace detail

void EngineRuntime::Impl::destroy_foliage_gpu() {
    pbr_pipeline.set_foliage(std::nullopt);
    if (device && (!foliage_gpu.buffers.empty() || !foliage_gpu.textures.empty())) {
        device->wait_idle(); // still referenced by frames in flight
        for (const auto b : foliage_gpu.buffers) device->destroy_buffer(b);
        for (const auto t : foliage_gpu.textures) device->destroy_texture(t);
    }
    foliage_gpu = {};
}

namespace detail {

FoliageMeshCpu prepare_foliage_mesh_cpu(const CachedGpuModel& model) {
    FoliageMeshCpu out{.merged = merge_foliage_model(model), .verts = {}, .pivots = {}};
    const asset::MeshAsset& m = out.merged.mesh;
    out.verts.resize(m.vertices.size());
    std::vector<Vec3> positions(m.vertices.size());
    for (usize i = 0; i < m.vertices.size(); ++i) {
        const auto& v = m.vertices[i];
        out.verts[i] = {.position = v.position, .normal = v.normal, .tangent = v.tangent, .uv0 = v.uv0,
                        .color = i < m.colors.size() ? m.colors[i] : 0xFFFFFFFFu};
        positions[i] = Vec3(v.position[0], v.position[1], v.position[2]);
    }
    if (!m.vertices.empty() && !m.indices.empty()) {
        const auto t0 = std::chrono::steady_clock::now();
        out.pivots = render::foliage::bake_pivots(positions, m.indices);
        log_info(std::format("Foliage pivot bake: {} vertices, {} elements in {:.1f} ms", positions.size(),
                             out.pivots.elements.size(),
                             std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count()));
    }
    // Item 191: the translation-weight wind jitters COLOR_0.g along the normal, which the importer
    // writes uniformly over each card, so a leaf's petiole end slid off its stem. Scale it by the
    // distance from the piece's attachment point (0 at the root, 1 at the farthest point).
    // YR_LEAF_ROOT_WEIGHT=0 keeps the imported weights (A/B).
    static const bool root_weight = [] {
        const char* v = std::getenv("YR_LEAF_ROOT_WEIGHT");
        return v == nullptr || v[0] != '0';
    }();
    if (root_weight && !m.colors.empty()) {
        for (usize i = 0; i < out.verts.size(); ++i) {
            const u32 e = i < out.pivots.vertex_element.size() ? out.pivots.vertex_element[i] : render::kNoFoliagePivot;
            if (e == render::kNoFoliagePivot || e >= out.pivots.elements.size()) continue;
            const render::FoliagePivotElement& el = out.pivots.elements[e];
            const f32 d = glm::length(positions[i] - Vec3(el.pivot[0], el.pivot[1], el.pivot[2]));
            const f32 w = std::clamp(d / std::max(el.extent, 1e-4f), 0.0f, 1.0f);
            u32& c = out.verts[i].color;
            const u32 g = static_cast<u32>(std::lround(static_cast<f32>((c >> 8u) & 0xFFu) * w));
            c = (c & ~0xFF00u) | (g << 8u);
        }
    }
    return out;
}

} // namespace detail

Result<render::PbrFoliageMesh> EngineRuntime::Impl::upload_foliage_mesh(const std::string& key,
                                                                        const ecs::FoliageSpecies& species,
                                                                        const detail::FoliageMeshCpu& cpu) {
    const detail::FoliageMergedMesh& merged = cpu.merged;
    const asset::MeshAsset& m = merged.mesh;
    if (m.vertices.empty() || m.indices.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Foliage mesh has no geometry.", key);
    }
    const std::vector<render::FoliageVertex>& verts = cpu.verts;
    const auto upload = [&](std::span<const u8> bytes, bool vertex) -> Result<rhi::BufferHandle> {
        auto b = device->create_buffer({.size_bytes = bytes.size(), .vertex_buffer = vertex, .index_buffer = !vertex,
                                        .debug_name = "foliage_mesh"});
        if (!b) return std::unexpected(b.error());
        foliage_gpu.buffers.push_back(*b);
        if (auto r = device->upload_buffer(*b, bytes); !r) return std::unexpected(r.error());
        return *b;
    };
    auto vb = upload(std::span<const u8>(reinterpret_cast<const u8*>(verts.data()), verts.size() * sizeof(verts[0])), true);
    if (!vb) return std::unexpected(vb.error());
    auto ib = upload(std::span<const u8>(reinterpret_cast<const u8*>(m.indices.data()), m.indices.size() * sizeof(u32)),
                     false);
    if (!ib) return std::unexpected(ib.error());
    render::PbrFoliageMesh out{.vertex_buffer = *vb, .index_buffer = *ib, .has_colors = !m.colors.empty()};
    // Pivot Painter elements (used when the species turns pivot_wind on): ids, then elements.
    const render::FoliagePivots& pivots = cpu.pivots;
    if (!pivots.elements.empty()) {
        // The shaders read uint4 entries: elements start on a 16-byte boundary.
        std::vector<u32> words(pivots.vertex_element);
        const usize first = (words.size() + 3u) & ~usize{3};
        words.resize(first + pivots.elements.size() * 8u);
        std::memcpy(words.data() + first, pivots.elements.data(), pivots.elements.size() * sizeof(render::FoliagePivotElement));
        auto pb = device->create_buffer({.size_bytes = words.size() * sizeof(u32), .storage_buffer = true,
                                         .debug_name = "foliage_pivots"});
        if (!pb) return std::unexpected(pb.error());
        foliage_gpu.buffers.push_back(*pb);
        if (auto r = device->upload_buffer(*pb, std::span<const u8>(reinterpret_cast<const u8*>(words.data()),
                                                                    words.size() * sizeof(u32)));
            !r) {
            return std::unexpected(r.error());
        }
        out.pivots = *pb;
        out.pivot_base = static_cast<u32>(first);
        out.pivot_branch_reach = pivots.branch_reach;
        out.pivot_leaf_reach = pivots.leaf_reach;
        u32 depth = 0;
        usize leaves = 0;
        for (const auto& e : pivots.elements) {
            if (render::foliage_pivot_depth(e.parent_flags) >= render::kMaxFoliagePivotDepth) continue; // merged up
            depth = std::max(depth, render::foliage_pivot_depth(e.parent_flags));
            leaves += render::foliage_pivot_leaf(e.parent_flags) ? 1u : 0u;
        }
        log_info(std::format("Foliage pivots {}: {} elements ({} leaves, max depth {}), {} of {} vertices on the trunk; "
                             "{} pivot at their contact, {} moved > 1/4 size off the trunk-axis vertex; "
                             "wind reach branch {:.2f} m, leaf {:.2f} m",
                             key, pivots.elements.size(), leaves, depth, pivots.trunk_vertices, m.vertices.size(),
                             pivots.contact_pivots, pivots.moved_pivots, pivots.branch_reach, pivots.leaf_reach));
    }
    for (const auto& p : merged.parts) out.parts.push_back({p.first_index, p.index_count, p.material});
    const detail::MaterialTextureLoaderScope material_textures(
        [this](const std::filesystem::path& path, bool srgb, bool cutout) {
            return get_or_upload_texture(path, srgb, nullptr, 0, cutout);
        });
    for (auto& p : out.parts) {
        if (!species.material.empty()) detail::apply_material_file(active_scene_dir, species.material, p.material);
    }
    // Per-part overrides after the whole-mesh one; a key matching no part is warned (once per build).
    const auto assigned = detail::assign_foliage_part_materials(merged.names, species.part_materials);
    for (usize pi = 0; pi < out.parts.size(); ++pi) {
        for (const usize oi : assigned.per_part[pi]) {
            detail::apply_material_file(active_scene_dir, species.part_materials[oi].material, out.parts[pi].material);
        }
    }
    for (const usize oi : assigned.unmatched) {
        log_warn("FoliageSpecies " + key + ": part_materials part '" + species.part_materials[oi].part +
                 "' matches no part (" + std::to_string(out.parts.size()) + " parts).");
    }
    return out;
}

/// Scatter and asset inputs; everything else (LOD distances, wind weights) is refreshed per frame.
/// No entity id: scene.patch recreates every entity (new ids) without changing any of them.
std::string detail::foliage_signature(const std::filesystem::path& scene_dir, const ecs::Transform& tr,
                                            const ecs::Terrain& t, const ecs::FoliageField& f) {
    std::string s = detail::path_to_utf8(scene_dir) + '|' + t.heightmap + '|' +
                    std::to_string(t.heightmap_width) + 'x' + std::to_string(t.heightmap_height) + '|' +
                    std::to_string(t.height_scale) + '|' + std::to_string(t.height_offset) + '|' +
                    std::to_string(t.sample_spacing_m) + '|' + std::to_string(f.seed) + '|' +
                    std::to_string(f.max_instances);
    for (const f32 v : {tr.position[0], tr.position[1], tr.position[2], f.area_min[0], f.area_min[1], f.area_max[0],
                        f.area_max[1]}) {
        s += '|' + std::to_string(v);
    }
    for (const auto& m : f.placement_masks.empty() ? t.splatmaps : f.placement_masks) s += '|' + m;
    s += f.placement_masks.empty() ? "|splat" : "|mask";
    if (f.respect_holes) {
        for (const auto& h : foliage_holes(t)) {
            for (const f32 v : h) s += ',' + std::to_string(v);
        }
    }
    for (const auto& sp : f.species) {
        s += '#' + sp.mesh + ',' + sp.lod1_mesh + ',' + sp.material + ',' + std::to_string(sp.impostor_distance_m > 0.0f);
        for (const auto& o : sp.part_materials) s += ",pm:" + o.part + '=' + o.material;
        for (const f32 v : {sp.density_per_m2, sp.min_scale, sp.max_scale, sp.min_height_m, sp.max_height_m,
                            sp.min_normal_y, sp.min_splat_weight, sp.ground_radius_m, sp.sink_m, sp.area_min[0],
                            sp.area_min[1], sp.area_max[0], sp.area_max[1]}) {
            s += ',' + std::to_string(v);
        }
        s += ',' + std::to_string(sp.splat_layer);
        // Placements: FNV-1a over their bytes (lists can be large).
        u64 h = 1469598103934665603ull;
        for (const ecs::FoliagePlacement& p : sp.placements) {
            const std::array<f32, 5> v{p.position[0], p.position[1], p.position[2], p.yaw_deg, p.scale};
            const auto* bytes = reinterpret_cast<const u8*>(v.data());
            for (usize i = 0; i < sizeof(v); ++i) h = (h ^ bytes[i]) * 1099511628211ull;
        }
        s += ",p" + std::to_string(sp.placements.size()) + ':' + std::to_string(h) +
             (sp.placements_on_terrain ? "t" : "o");
    }
    return s;
}

Result<render::foliage::ScatterResult> detail::prepare_foliage_scatter(const std::filesystem::path& scene_dir,
                                                                       const ecs::Transform& tr, const ecs::Terrain& t,
                                                                       const ecs::FoliageField& f) {
    YR_PROFILE_ZONE(zone_inputs, "foliage_load_inputs");
    auto heights = detail::load_terrain_heights(scene_dir, t);
    if (!heights) return std::unexpected(heights.error());
    std::vector<asset::ImageRgba8> splat_images;
    // Placement masks replace the rendering splat maps for the splat_layer rule.
    for (const auto& key : f.placement_masks.empty() ? t.splatmaps : f.placement_masks) {
        std::filesystem::path path = detail::resolve_scene_asset_path(scene_dir, key);
        auto img = asset::load_image_rgba8(detail::path_to_utf8(path.empty() ? detail::path_from_utf8(key) : path));
        if (!img) return std::unexpected(img.error());
        splat_images.push_back(std::move(*img));
    }
    std::vector<render::foliage::SplatView> splats;
    for (const auto& img : splat_images) splats.push_back({.rgba = img.pixels, .width = img.width, .height = img.height});
    const std::vector<std::array<f32, 4>> holes = f.respect_holes ? foliage_holes(t) : std::vector<std::array<f32, 4>>{};
    for (usize i = 0; i < f.species.size(); ++i) {
        if (f.species[i].placements.size() > ecs::kMaxFoliagePlacements) {
            log_warn("FoliageField species " + std::to_string(i) + " (" + f.species[i].mesh + ") has " +
                     std::to_string(f.species[i].placements.size()) + " placements; only the first " +
                     std::to_string(ecs::kMaxFoliagePlacements) + " are used.");
        }
    }
    // A mask channel past the given masks would read "no data" (the rule cannot reject, i.e. place
    // everywhere): such species are warned and not placed. Rendering splat maps keep that rule.
    ecs::FoliageField scatter_field = f;
    if (!f.placement_masks.empty()) {
        const i32 channels = static_cast<i32>(4u * f.placement_masks.size());
        for (usize i = 0; i < scatter_field.species.size(); ++i) {
            ecs::FoliageSpecies& sp = scatter_field.species[i];
            if (sp.splat_layer >= channels) {
                log_warn("FoliageField species " + std::to_string(i) + " (" + sp.mesh + ") not placed: splat_layer " +
                         std::to_string(sp.splat_layer) + " needs mask channel " + std::to_string(sp.splat_layer) +
                         " but placement_masks has " + std::to_string(channels) + ".");
                sp.density_per_m2 = 0.0f;
            }
        }
    }
    zone_inputs.end();
    YR_PROFILE_ZONE(zone_scatter, "foliage_scatter");
    return render::foliage::scatter_foliage(
        scatter_field, {.heights = *heights, .width = t.heightmap_width, .depth = t.heightmap_height,
            .spacing_m = t.sample_spacing_m, .origin = tr.position, .holes = holes},
        splats);
}

Result<void> EngineRuntime::Impl::build_foliage(const ecs::Transform& tr, const ecs::Terrain& t,
                                                const ecs::FoliageField& f) {
    if (f.species.empty() || f.species.size() > render::kMaxFoliageSpecies || f.placement_masks.size() > 2u) {
        return make_error(ErrorCode::InvalidArgument, "FoliageField needs 1-16 species and at most 2 placement masks.");
    }
    Result<render::foliage::ScatterResult> scatter_result;
    if (foliage_prefetch && foliage_prefetch->scatter &&
        foliage_prefetch->signature == detail::foliage_signature(active_scene_dir, tr, t, f)) {
        scatter_result = std::move(*foliage_prefetch->scatter); // item 236: done while the level loaded
        foliage_prefetch->scatter.reset();
    } else {
        scatter_result = detail::prepare_foliage_scatter(active_scene_dir, tr, t, f);
    }
    if (!scatter_result) return std::unexpected(scatter_result.error());
    const render::foliage::ScatterResult& scattered = *scatter_result;
    // max_instances thins every species uniformly (and coarsens the grid of very dense ones first):
    // say so instead of silently drawing a sparser field than the scene asks for.
    for (usize i = 0; i < scattered.budget.size(); ++i) {
        const auto& b = scattered.budget[i];
        if (b.requested == 0u || b.kept >= b.requested) continue;
        const f64 kept = static_cast<f64>(b.kept) / static_cast<f64>(b.requested);
        if (kept > 0.995) continue; // grid rounding, not the budget
        ++foliage_gpu.density_cut_species;
        foliage_gpu.min_density_kept = std::min(foliage_gpu.min_density_kept, static_cast<f32>(kept));
        log_warn(std::format("FoliageField species {} ({}): density_per_m2 {} cut to {}% by max_instances {} ({} of ~{} "
                             "scattered instances); raise max_instances or lower density_per_m2.",
                             i, f.species[i].mesh, f.species[i].density_per_m2, std::lround(kept * 100.0),
                             f.max_instances, b.kept, b.requested));
    }
    render::PbrFoliageData& d = foliage_gpu.data;
    d.instance_count = static_cast<u32>(scattered.instances.size());
    if (d.instance_count > 0u) {
        const auto bytes = std::span<const u8>(reinterpret_cast<const u8*>(scattered.instances.data()),
                                               scattered.instances.size() * sizeof(render::FoliageInstance));
        auto b = device->create_buffer({.size_bytes = bytes.size(), .storage_buffer = true,
                                        .debug_name = "foliage_instances"});
        if (!b) return std::unexpected(b.error());
        foliage_gpu.buffers.push_back(*b);
        if (auto r = device->upload_buffer(*b, bytes); !r) return std::unexpected(r.error());
        d.instances = *b;
    }
    const detail::MaterialTextureLoaderScope material_textures(
        [this](const std::filesystem::path& path, bool srgb, bool cutout) {
            return get_or_upload_texture(path, srgb, nullptr, 0, cutout);
        });
    // Phase B2: models resident first (preloaded, else loaded here), then the CPU half of every
    // distinct mesh on worker threads; uploads stay in species order on this thread.
    YR_PROFILE_ZONE(zone_prep, "foliage_mesh_prep");
    std::vector<std::string> mesh_keys;
    for (const ecs::FoliageSpecies& src : f.species) {
        for (const std::string* k : {&src.mesh, &src.lod1_mesh}) {
            if (!k->empty() && std::ranges::find(mesh_keys, *k) == mesh_keys.end()) mesh_keys.push_back(*k);
        }
    }
    std::vector<detail::FoliageMeshCpu> mesh_cpu(mesh_keys.size());
    std::vector<std::pair<usize, std::future<detail::FoliageMeshCpu>>> jobs;
    for (usize i = 0; i < mesh_keys.size(); ++i) {
        auto model = get_or_upload_model(mesh_keys[i]);
        if (!model) return std::unexpected(model.error());
        if (foliage_prefetch) {
            const auto it = foliage_prefetch->meshes.find(mesh_keys[i]);
            if (it != foliage_prefetch->meshes.end() && it->second) {
                mesh_cpu[i] = std::move(*it->second);
                foliage_prefetch->meshes.erase(it);
                continue;
            }
        }
        jobs.emplace_back(i, std::async(std::launch::async, detail::prepare_foliage_mesh_cpu, std::cref(**model)));
    }
    try {
        for (auto& [i, j] : jobs) mesh_cpu[i] = j.get();
    } catch (const std::exception& e) {
        return make_error(ErrorCode::OutOfMemory, std::string("Foliage mesh preparation failed: ") + e.what());
    }
    const auto cpu_of = [&](const std::string& k) -> const detail::FoliageMeshCpu& {
        return mesh_cpu[static_cast<usize>(std::ranges::find(mesh_keys, k) - mesh_keys.begin())];
    };
    zone_prep.end();
    for (usize i = 0; i < f.species.size(); ++i) {
        const ecs::FoliageSpecies& src = f.species[i];
        render::PbrFoliageSpecies sp{.first_instance = scattered.ranges[i][0], .instance_count = scattered.ranges[i][1]};
        YR_PROFILE_ZONE(zone_meshes, "foliage_species_meshes");
        auto lod0 = upload_foliage_mesh(src.mesh, src, cpu_of(src.mesh));
        if (!lod0) return std::unexpected(lod0.error());
        sp.lod0 = std::move(*lod0);
        if (!src.lod1_mesh.empty()) {
            auto lod1 = upload_foliage_mesh(src.lod1_mesh, src, cpu_of(src.lod1_mesh));
            if (!lod1) return std::unexpected(lod1.error());
            sp.lod1 = std::move(*lod1);
        }
        sp.bounds = mesh_bounds(cpu_of(src.mesh).merged.mesh);
        zone_meshes.end();
        YR_PROFILE_SCOPE("foliage_impostor_bake");
        if (src.impostor_distance_m > 0.0f) {
            auto imp = pbr_pipeline.bake_foliage_impostor(*device, sp.lod0, sp.bounds);
            if (!imp) return std::unexpected(imp.error());
            foliage_gpu.textures.push_back(imp->albedo_alpha);
            foliage_gpu.textures.push_back(imp->normal_thickness);
            sp.impostor = *imp;
        }
        d.species.push_back(std::move(sp));
    }
    return {};
}

void EngineRuntime::Impl::update_wind_frame() {
    // Wind: the first enabled WindSettings; the gust field scrolls by the simulated time step.
    const f32 dt = std::clamp(sim_time_seconds - foliage_wind.last_time_s, 0.0f, 0.25f);
    foliage_wind.last_time_s = sim_time_seconds;
    foliage_wind.dt = dt;
    render::FoliageWindState wind{.time_s = sim_time_seconds};
    f32 radius = 0.0f;
    // Item 181: the weather scales the first enabled WindSettings (else the first one, else a default)
    // on a copy; an inactive weather leaves the authored wind untouched.
    std::optional<ecs::WindSettings> settings;
    std::optional<ecs::WindSettings> first_any;
    world.raw().each([&](const ecs::WindSettings& w) {
        if (!first_any) first_any = w;
        if (!settings && w.enabled) settings = w;
    });
    if (frame_weather) {
        ecs::WindSettings base = settings.value_or(first_any.value_or(ecs::WindSettings{.enabled = false}));
        ecs::apply_weather(base, *frame_weather);
        settings = base;
    }
    if (settings && settings->enabled) {
        const ecs::WindSettings& w = *settings;
        const f32 len = std::hypot(w.direction[0], w.direction[1]);
        const std::array<f32, 2> dir = len > 1e-4f ? std::array{w.direction[0] / len, w.direction[1] / len}
                                                   : std::array{1.0f, 0.0f};
        auto& off = foliage_wind.scroll_offset;
        off[0] += static_cast<f64>(dir[0]) * w.scroll_speed * dt;
        off[1] += static_cast<f64>(dir[1]) * w.scroll_speed * dt;
        wind = {.direction = dir, .strength = w.strength, .gust_strength = w.gust_strength,
                .turbulence_scale_m = w.turbulence_scale_m,
                .scroll_offset = {static_cast<f32>(off[0]), static_cast<f32>(off[1])},
                .time_s = sim_time_seconds, .interaction_strength = w.interaction_strength,
                .hierarchy_motion = w.hierarchy_motion, .animated_normals = w.animated_normals,
                .debug_view = w.debug_view};
        radius = w.interaction_radius_m;
        weather_frame_info.wind_strength = w.strength;
    }
    foliage_wind.interactors.clear();
    if (radius > 0.0f) {
        world.raw().each([&](const ecs::Transform& t, const ecs::CharacterController&) {
            if (foliage_wind.interactors.size() < render::kMaxFoliageInteractors) {
                foliage_wind.interactors.push_back({.position = t.position, .radius = radius});
            }
        });
    }
    foliage_wind.wind = wind;
}

void EngineRuntime::Impl::update_foliage_render() {
    foliage_gpu.rendered = false;
    const ecs::Transform* tr = nullptr;
    const ecs::Terrain* terrain = nullptr;
    const ecs::FoliageField* field = nullptr;
    // The rendered terrain is the first one (update_terrain_render); its entity carries the field.
    world.raw().each([&](flecs::entity e, const ecs::Transform& t, const ecs::Terrain& c) {
        if (terrain == nullptr) {
            tr = &t;
            terrain = &c;
            field = e.try_get<ecs::FoliageField>();
        }
    });
    if (field == nullptr || !device || !pbr_initialized) {
        if (!foliage_gpu.signature.empty()) destroy_foliage_gpu();
        return;
    }
    std::vector<std::string> files = field->placement_masks.empty() ? terrain->splatmaps : field->placement_masks;
    files.push_back(terrain->heightmap);
    const std::string signature = detail::foliage_signature(active_scene_dir, *tr, *terrain, *field) + '#' +
                                  detail::file_stamp(foliage_files, active_scene_dir, files,
                                                     config.background_file_checks);
    if (signature != foliage_gpu.signature) {
        destroy_foliage_gpu();
        foliage_gpu.signature = signature;
        ++foliage_build_count;
        if (auto r = build_foliage(*tr, *terrain, *field); r) {
            foliage_gpu.built = true;
        } else {
            log_warn("Foliage not rendered (" + describe(r.error()) + ")"); // once per signature
            std::string failed = std::move(foliage_gpu.signature);
            destroy_foliage_gpu();
            foliage_gpu.signature = std::move(failed);
        }
    }
    if (!foliage_gpu.built || !field->visible || !terrain->visible) {
        pbr_pipeline.set_foliage(std::nullopt);
        return;
    }
    render::PbrFoliageData& d = foliage_gpu.data;
    for (usize i = 0; i < d.species.size(); ++i) {
        const ecs::FoliageSpecies& s = field->species[i];
        render::PbrFoliageSpecies& sp = d.species[i];
        sp.lod1_distance_m = s.lod1_distance_m;
        sp.impostor_distance_m = s.impostor_distance_m;
        sp.cull_distance_m = s.cull_distance_m;
        sp.fade_width_m = s.fade_width_m;
        sp.cast_shadows = s.cast_shadows;
        sp.trunk_sway = s.trunk_sway;
        sp.branch_flutter = s.branch_flutter;
        sp.leaf_jitter = s.leaf_jitter;
        sp.pivot_wind = s.pivot_wind;
    }

    const render::FoliageWindState& wind = foliage_wind.wind;
    const std::vector<render::FoliageInteractor>& interactors = foliage_wind.interactors;
    d.prev_wind = foliage_gpu.has_prev ? d.wind : wind;
    d.prev_interactors = foliage_gpu.has_prev ? d.interactors : interactors;
    d.wind = wind;
    d.interactors = interactors;
    foliage_gpu.has_prev = true;
    d.shadow_mesh_cascades = field->shadow_mesh_cascades;
    pbr_pipeline.set_foliage(d);
    foliage_gpu.rendered = true;
}

ai_bridge::FoliageFrameReport EngineRuntime::Impl::foliage_frame_report() {
    if (!device || !foliage_gpu.rendered) return {};
    const render::FoliageStats s = pbr_pipeline.last_foliage_stats(*device);
    if (!s.valid) return {};
    return {.valid = true,
            .total_instances = s.total_instances,
            .visible_instances = s.visible_instances,
            .culled_instances = s.total_instances - std::min(s.visible_instances, s.total_instances),
            .lod0_instances = s.lod_instances[0],
            .lod1_instances = s.lod_instances[1],
            .impostor_instances = s.lod_instances[2],
            .phase1_rejected = s.phase1_rejected,
            .phase2_recovered = s.phase2_recovered,
            .shadow_casters = s.shadow_casters,
            .draw_calls = s.camera_draw_calls,
            .shadow_draw_calls = s.shadow_draw_calls,
            .density_cut_species = foliage_gpu.density_cut_species,
            .min_density_kept = foliage_gpu.min_density_kept};
}

} // namespace yr::runtime
