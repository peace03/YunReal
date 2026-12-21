// Item 213 (Phase E3): VoxelVolume runtime glue. The first enabled VoxelVolume of the scene drives a
// voxel::VoxelWorld (yr_voxel worker threads: SDF generation over yr::noise, sphere edits, Transvoxel
// meshing, LOD0 collider cooking through PhysicsWorld::prepare_mesh_shape). Per rendered frame the
// main thread only: updates the LOD selection, uploads finished chunk meshes, swaps the static mesh
// bodies of the shown LOD0 chunks and appends one cullable draw per shown chunk. A scene without a
// VoxelVolume never creates the state object, a thread or a GPU resource.

#include "runtime_voxel_state.hpp"

#include "yunreal/voxel/voxel_collider.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace yr::runtime {

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] std::string signature_of(const ecs::VoxelVolume& v, bool physics) {
    std::string s = v.shape;
    const auto add = [&](auto x) { s += '|' + std::format("{}", x); };
    for (const f32 x : {v.voxel_size_m, v.view_distance_m, v.lod_split_factor, v.y_range_m[0], v.y_range_m[1],
                        v.base_height_m, v.height_amplitude_m, v.height_frequency, v.cave_frequency, v.cave_threshold,
                        v.cave_depth_m, v.blob_center[0], v.blob_center[1], v.blob_center[2], v.blob_radius_m,
                        v.blob_noise_m, v.transition_width, v.friction}) {
        add(x);
    }
    for (const u32 x : {v.lod_count, v.seed, v.height_octaves, v.workers, v.layer}) add(x);
    add(v.generate_collider && physics);
    return s;
}

[[nodiscard]] voxel::VoxelWorldDesc world_desc(const ecs::VoxelVolume& v) {
    voxel::VoxelWorldDesc d;
    const auto finite_or = [](f32 x, f32 fallback) { return std::isfinite(x) ? x : fallback; };
    d.gen.shape = v.shape == "blob" ? voxel::VoxelShape::Blob : voxel::VoxelShape::Terrain;
    d.gen.voxel_size_m = std::clamp(finite_or(v.voxel_size_m, 0.5f), 0.05f, 16.0f);
    d.gen.seed = v.seed;
    d.gen.base_height_m = finite_or(v.base_height_m, 0.0f);
    d.gen.height_amplitude_m = finite_or(v.height_amplitude_m, 16.0f);
    d.gen.height_frequency = finite_or(v.height_frequency, 0.006f);
    d.gen.height_octaves = std::clamp(v.height_octaves, 1u, 8u);
    d.gen.cave_frequency = finite_or(v.cave_frequency, 0.03f);
    d.gen.cave_threshold = finite_or(v.cave_threshold, 0.55f);
    d.gen.cave_depth_m = finite_or(v.cave_depth_m, 30.0f);
    d.gen.blob_center = v.blob_center;
    d.gen.blob_radius_m = std::max(finite_or(v.blob_radius_m, 20.0f), 0.0f);
    d.gen.blob_noise_m = finite_or(v.blob_noise_m, 4.0f);
    d.lod.lod_count = std::clamp(v.lod_count, 1u, voxel::kMaxLods);
    d.lod.voxel_size_m = d.gen.voxel_size_m;
    d.lod.view_distance_m = std::clamp(finite_or(v.view_distance_m, 128.0f), 8.0f, 4096.0f);
    d.lod.split_factor = std::clamp(finite_or(v.lod_split_factor, 1.0f), 0.25f, 8.0f);
    d.lod.min_y_m = std::min(finite_or(v.y_range_m[0], -32.0f), finite_or(v.y_range_m[1], 64.0f));
    d.lod.max_y_m = std::max(finite_or(v.y_range_m[0], -32.0f), finite_or(v.y_range_m[1], 64.0f));
    d.transition_width = std::clamp(finite_or(v.transition_width, 0.0f), 0.0f, 0.5f);
    d.workers = std::clamp(v.workers, 1u, 16u);
    return d;
}

/// LOD debug tint (LOD0 red, 1 green, 2 blue, 3 yellow).
constexpr std::array<std::array<f32, 3>, voxel::kMaxLods> kLodTint{
    {{0.85f, 0.25f, 0.2f}, {0.3f, 0.8f, 0.3f}, {0.25f, 0.4f, 0.9f}, {0.9f, 0.8f, 0.25f}}};

} // namespace

Result<EngineRuntime::Impl::VoxelRuntime::Gpu> EngineRuntime::Impl::VoxelRuntime::upload(const voxel::VoxelMesh& m) {
    const u64 nv = m.vertices.size(), ni = m.indices.size();
    if (nv > kPageVertices || ni > kPageIndices) {
        return make_error(ErrorCode::InvalidArgument, "Voxel chunk mesh exceeds a buffer page.");
    }
    Gpu g{.vertex_count = nv, .index_count = ni, .bounds = m.bounds};
    bool placed = false;
    for (u32 i = 0; i < pages.size() && !placed; ++i) {
        const auto v = pages[i]->vertices.alloc(nv);
        if (!v) continue;
        const auto x = pages[i]->indices.alloc(ni);
        if (!x) {
            pages[i]->vertices.release(*v, nv);
            continue;
        }
        g.page = i;
        g.vertex_offset = *v;
        g.index_offset = *x;
        placed = true;
    }
    if (!placed) {
        auto page = std::make_unique<Page>();
        auto vb = device->create_buffer({.size_bytes = kPageVertices * sizeof(voxel::VoxelVertex), .vertex_buffer = true,
                                         .debug_name = "voxel_page_vb"});
        if (!vb) return std::unexpected(vb.error());
        page->vb = *vb;
        auto ib = device->create_buffer({.size_bytes = kPageIndices * sizeof(u32), .index_buffer = true,
                                         .debug_name = "voxel_page_ib"});
        if (!ib) {
            device->destroy_buffer(page->vb);
            return std::unexpected(ib.error());
        }
        page->ib = *ib;
        g.page = static_cast<u32>(pages.size());
        g.vertex_offset = *page->vertices.alloc(nv);
        g.index_offset = *page->indices.alloc(ni);
        pages.push_back(std::move(page));
    }
    const Page& p = *pages[g.page];
    std::vector<u32> rebased(m.indices.size());
    const u32 base = static_cast<u32>(g.vertex_offset);
    std::ranges::transform(m.indices, rebased.begin(), [base](u32 i) { return i + base; });
    if (auto e = device->upload_buffer(p.vb, {reinterpret_cast<const u8*>(m.vertices.data()), nv * sizeof(voxel::VoxelVertex)},
                                       g.vertex_offset * sizeof(voxel::VoxelVertex));
        !e) {
        return std::unexpected(e.error());
    }
    if (auto e = device->upload_buffer(p.ib, {reinterpret_cast<const u8*>(rebased.data()), ni * sizeof(u32)},
                                       g.index_offset * sizeof(u32));
        !e) {
        return std::unexpected(e.error());
    }
    return g;
}

void EngineRuntime::Impl::VoxelRuntimeDeleter::operator()(VoxelRuntime* p) const noexcept { delete p; }

void EngineRuntime::Impl::release_voxels() {
    if (!voxels) return;
    VoxelRuntime& vr = *voxels;
    vr.world.reset(); // workers stop before their physics hook target goes away
#ifdef YR_RUNTIME_HAS_PHASE3
    if (physics_initialized) {
        for (auto& [id, body] : vr.bodies) physics_world.destroy_body(body);
        std::scoped_lock lock(vr.cooked_mutex);
        for (const u64 id : vr.cooked) physics_world.release_mesh_shape(vr.shape_prefix + std::to_string(id), false);
    }
    vr.bodies.clear();
#endif
    voxels.reset();
}

Result<void> EngineRuntime::Impl::update_voxels(const Vec3& camera, std::vector<render::PbrDrawItem>& draws) {
    flecs::world& w = world.raw();
    flecs::entity source;
    w.each([&](flecs::entity e, const ecs::VoxelVolume& v) {
        if (!source.is_valid() && v.enabled) source = e;
    });
    if (!source.is_valid() || !device) {
        if (voxels) release_voxels();
        return {};
    }
    const auto& vol = source.get<ecs::VoxelVolume>();
    const auto t0 = Clock::now();
#ifdef YR_RUNTIME_HAS_PHASE3
    const bool physics = physics_initialized;
#else
    const bool physics = false;
#endif
    const std::string sig = signature_of(vol, physics);
    if (voxels && voxels->signature != sig) release_voxels();
    if (voxels && voxels->entity != source.id()) {
        // scene.patch recreates every entity (new ids) without changing it: keep the volume and its
        // edits, re-create the bodies so queries resolve to the new id.
        voxels->entity = source.id();
#ifdef YR_RUNTIME_HAS_PHASE3
        if (physics_initialized) {
            for (auto& [id, body] : voxels->bodies) physics_world.destroy_body(body);
        }
        voxels->bodies.clear();
#endif
    }
    if (!voxels) {
        voxels.reset(new VoxelRuntime());
        VoxelRuntime& vr = *voxels;
        vr.device = device.get();
        vr.entity = source.id();
        vr.signature = sig;
        vr.shape_prefix = std::format("voxel://{}/{:016x}/", source.id(), std::hash<std::string>{}(sig));
        voxel::VoxelWorldDesc desc = world_desc(vol);
#ifdef YR_RUNTIME_HAS_PHASE3
        if (vol.generate_collider && physics) {
            vr.colliders = true;
            // Worker thread: cook the static mesh shape of every LOD0 chunk mesh (thread-safe cache).
            const f32 collider_error = desc.gen.voxel_size_m / 6.0f;
            desc.on_lod0_mesh = [this, &vr, collider_error](u64 mesh_id, const voxel::VoxelMesh& mesh) -> f64 {
                const auto c0 = Clock::now();
                // Simplified within a sixth of a voxel (borders locked: neighbour colliders still meet).
                const voxel::ColliderMesh cm = voxel::collider_mesh(mesh, collider_error);
                vr.collider_triangles_in += mesh.indices.size() / 3u;
                vr.collider_triangles_out += cm.indices.size() / 3u;
                physics::MeshColliderSource src;
                physics::MeshColliderMesh m;
                m.positions.reserve(cm.positions.size());
                for (const auto& p : cm.positions) m.positions.emplace_back(p[0], p[1], p[2]);
                m.indices = cm.indices;
                src.meshes.push_back(std::move(m));
                src.instances.push_back({.mesh_index = 0});
                if (physics_world.prepare_mesh_shape(vr.shape_prefix + std::to_string(mesh_id), src, false)) {
                    std::scoped_lock lock(vr.cooked_mutex);
                    vr.cooked.insert(mesh_id);
                }
                return ms_since(c0);
            };
        }
#endif
        vr.world = std::make_unique<voxel::VoxelWorld>(std::move(desc));
    }
    VoxelRuntime& vr = *voxels;
    ++vr.frame;
    vr.flush_retired(false);

    // Material scalars refresh every frame (no rebuild).
    if (vr.material_key != vol.material || vr.frame == 1u) {
        vr.material_key = vol.material;
        vr.material = {};
        vr.material.base_color_factor = {vol.color[0], vol.color[1], vol.color[2], 1.0f};
        vr.material.metallic_factor = 0.0f;
        vr.material.roughness_factor = std::clamp(vol.roughness, 0.02f, 1.0f);
        if (!vol.material.empty()) detail::apply_material_file(active_scene_dir, vol.material, vr.material);
    }
    if (vol.material.empty()) {
        vr.material.base_color_factor = {vol.color[0], vol.color[1], vol.color[2], 1.0f};
        vr.material.roughness_factor = std::clamp(vol.roughness, 0.02f, 1.0f);
    }
    // World-space 3-axis projection on every slope (the meshes carry no authored UVs).
    const f32 tiling = std::isfinite(vol.triplanar_tiling_m) && vol.triplanar_tiling_m > 0.01f ? vol.triplanar_tiling_m : 4.0f;
    vr.material.triplanar_strength = vr.material.albedo_tex.is_valid() ? 1.0f : 0.0f;
    vr.material.triplanar_slope_threshold = 2.0f;
    vr.material.detail_tiling = {8.0f / tiling, 8.0f / tiling};
    vr.material.double_sided = false;

    voxel::VoxelWorld& vw = *vr.world;
    vr.last_camera = {camera.x, camera.y, camera.z};
    vw.update(vr.last_camera, vr.upload_queue.empty()); // a new leaf set waits for its uploads

    // Uploads: meshes of shown chunks first (an edit's chunks commit together and draw this frame),
    // then queued meshes of the next leaf set within a per-frame budget (streaming stays hitch-free).
    const auto u0 = Clock::now();
    const f64 setup_ms = std::chrono::duration<f64, std::milli>(u0 - t0).count(); // incl. VoxelWorld::update
    bool uploaded = false;
    for (voxel::ReadyMesh& r : vw.take_ready()) {
        if (!r.mesh->indices.empty()) vr.upload_queue.push_back(std::move(r));
    }
    const auto upload_one = [&](const voxel::ReadyMesh& r) -> Result<void> {
        auto g = vr.upload(*r.mesh);
        if (!g) return std::unexpected(g.error());
        vr.gpu_bytes += VoxelRuntime::range_bytes(*g);
        vr.upload_bytes += VoxelRuntime::range_bytes(*g);
        if (auto old = vr.gpu.find(r.mesh_id); old != vr.gpu.end()) vr.retire(old->second);
        vr.gpu[r.mesh_id] = *g;
        uploaded = true;
        return {};
    };
    if (!vr.upload_queue.empty()) {
        std::unordered_set<u64> needed;
        for (const voxel::ShownChunk& c : vw.shown()) {
            if (!vr.gpu.contains(c.mesh_id)) needed.insert(c.mesh_id);
        }
        for (auto it = vr.upload_queue.begin(); !needed.empty() && it != vr.upload_queue.end();) {
            if (needed.erase(it->mesh_id) > 0u) {
                if (auto e = upload_one(*it); !e) return e;
                it = vr.upload_queue.erase(it);
            } else {
                ++it;
            }
        }
        while (!vr.upload_queue.empty() && ms_since(u0) < VoxelRuntime::kUploadBudgetMs) {
            if (auto e = upload_one(vr.upload_queue.front()); !e) return e;
            vr.upload_queue.pop_front();
        }
    }
    if (uploaded) vr.upload_ms.add(ms_since(u0));

    // After a commit (set swap / edit): free meshes nothing references any more.
    const auto p0 = Clock::now();
    const voxel::VoxelStats st = vw.stats();
    const u32 commits = st.set_swaps + st.edits_committed;
    if (commits != vr.last_commits || uploaded) {
        vr.last_commits = commits;
        const auto live_ids = vw.live_mesh_ids();
        const std::unordered_set<u64> live(live_ids.begin(), live_ids.end());
        for (auto it = vr.gpu.begin(); it != vr.gpu.end();) {
            if (!live.contains(it->first)) {
                vr.retire(it->second);
                it = vr.gpu.erase(it);
            } else {
                ++it;
            }
        }
        std::erase_if(vr.upload_queue, [&](const voxel::ReadyMesh& r) { return !live.contains(r.mesh_id); });
    }

    const std::vector<voxel::ShownChunk>& shown = vw.shown();
    f64 prune_ms = std::chrono::duration<f64, std::milli>(Clock::now() - p0).count();
#ifdef YR_RUNTIME_HAS_PHASE3
    // Static mesh bodies follow the shown LOD0 chunks (swapped in the frame their meshes are).
    if (vr.colliders && physics_initialized) {
        const auto b0 = Clock::now();
        prune_ms = std::chrono::duration<f64, std::milli>(b0 - p0).count();
        bool changed = false;
        std::unordered_set<u64> want;
        for (const voxel::ShownChunk& c : shown) {
            if (c.key.lod == 0u) want.insert(c.mesh_id);
        }
        for (auto it = vr.bodies.begin(); it != vr.bodies.end();) {
            if (!want.contains(it->first)) {
                physics_world.destroy_body(it->second);
                physics_world.release_mesh_shape(vr.shape_prefix + std::to_string(it->first), false);
                {
                    std::scoped_lock lock(vr.cooked_mutex);
                    vr.cooked.erase(it->first);
                }
                it = vr.bodies.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        for (const u64 id : want) {
            if (vr.bodies.contains(id)) continue;
            {
                std::scoped_lock lock(vr.cooked_mutex);
                if (!vr.cooked.contains(id)) continue; // empty or not cooked (no body)
            }
            physics::BodyDesc bd;
            bd.body = ecs::RigidBody{.motion_type = "static"};
            bd.collider.shape = "mesh";
            bd.collider.friction = std::clamp(vol.friction, 0.0f, 4.0f);
            bd.collider.layer = vol.layer;
            bd.user_data = vr.entity; // queries resolve to the VoxelVolume entity
            bd.mesh_key = vr.shape_prefix + std::to_string(id);
            auto body = physics_world.create_body(bd);
            if (!body) {
                if (vr.body_failures++ == 0u) spdlog::warn("Voxel chunk collider failed: {}", describe(body.error()));
                vr.bodies[id] = {};
                continue;
            }
            vr.bodies[id] = *body;
            changed = true;
        }
        // Meshes cooked but superseded before being shown: drop their shapes.
        {
            std::scoped_lock lock(vr.cooked_mutex);
            if (vr.cooked.size() > vr.bodies.size() + 64u) {
                const auto live_ids = vw.live_mesh_ids();
                const std::unordered_set<u64> live(live_ids.begin(), live_ids.end());
                std::erase_if(vr.cooked, [&](u64 id) {
                    if (live.contains(id) || vr.bodies.contains(id)) return false;
                    physics_world.release_mesh_shape(vr.shape_prefix + std::to_string(id), false);
                    return true;
                });
            }
        }
        vr.body_count = static_cast<u32>(vr.bodies.size());
        if (changed) vr.body_ms.add(ms_since(b0));
    }
#endif

    const auto d0 = Clock::now();
    vr.drawn = 0;
    for (const voxel::ShownChunk& c : shown) {
        const auto it = vr.gpu.find(c.mesh_id);
        if (it == vr.gpu.end()) continue;
        const VoxelRuntime::Gpu& g = it->second;
        const VoxelRuntime::Page& page = *vr.pages[g.page];
        render::PbrDrawItem item{.vertex_buffer = page.vb,
                                 .index_buffer = page.ib,
                                 .index_count = static_cast<u32>(g.index_count),
                                 .first_index = static_cast<u32>(g.index_offset),
                                 .material = vr.material,
                                 .world_bounds = g.bounds,
                                 .cullable = true};
        if (vol.debug_lod_colors) {
            const auto& t = kLodTint[std::min<u32>(c.key.lod, voxel::kMaxLods - 1u)];
            item.material.base_color_factor = {t[0], t[1], t[2], 1.0f};
        }
        draws.push_back(std::move(item));
        ++vr.drawn;
    }
    const f64 main = ms_since(t0);
    if (main > vr.worst.total_ms) {
        vr.worst = {.total_ms = main, .setup_ms = setup_ms, .upload_ms = std::chrono::duration<f64, std::milli>(p0 - u0).count(),
                    .prune_ms = prune_ms, .body_ms = std::chrono::duration<f64, std::milli>(d0 - p0).count() - prune_ms,
                    .draws_ms = ms_since(d0)};
    }
    vr.main_ms.add(main);
    if (main > 0.5) ++vr.hitches;
    return {};
}

} // namespace yr::runtime
