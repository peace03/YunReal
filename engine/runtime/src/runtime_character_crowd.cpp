// Item 202 (Phase D1-a): VatCrowd runtime. A crowd bakes its clip once (VAT, 16 B per vertex and
// frame), scatters `count` (<= 4096) instances by seeded rejection sampling (animation::scatter_crowd)
// on the physics ground and draws them
// as up to three instanced VAT draws, one per mesh LOD (picked per instance from the projected height;
// shadows use the coarsest LOD). Crowds are raster only (no BLAS).

#include "runtime_character_state.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <chrono>

namespace yr::runtime {

using namespace character_detail;

Result<void> EngineRuntime::Impl::CharacterRuntime::update_crowds(flecs::world& w, const std::filesystem::path& scene_dir,
                                                                  const CharacterFrameView& view, f32 dt,
                                                                  const animation::GroundProbe& ground,
                                                                  std::vector<render::PbrDrawItem>& draws) {
    // Item 207: invalid input or a failed load / bake / upload skips this crowd only (one warning); a
    // failed crowd keeps its entry (no re-bake every frame) and holds no GPU buffer.
    w.each([&](flecs::entity e, const ecs::VatCrowd& vc, const ecs::Transform& tr) {
        if (!vc.enabled || vc.character.empty() || vc.count == 0) return;
        if (auto r = animation::validate_vat_crowd(vc); !r) {
            skip(e.id(), r.error());
            return;
        }
        auto a = asset(scene_dir, vc.character);
        if (!a) {
            skip(e.id(), a.error());
            return;
        }
        const animation::CharacterAsset& asset = *(*a)->asset;
        auto& crowd = crowds[e.id()];
        crowd.seen = frame;
        if (crowd.failed) {
            ++skipped;
            return;
        }
        const Mat4 base = ecs::world_matrix(e, tr);
        std::optional<Error> err;
        const auto fail = [&](const Error& er) {
            retire_crowd(crowd); // a pending upload copy holds its own NVRHI reference
            crowd.failed = true;
            skip(e.id(), er);
        };
        if (!crowd.frames.is_valid()) {
            const auto b0 = std::chrono::steady_clock::now();
            const auto clip_it = std::ranges::find_if(asset.rig.clips, [&](const auto& cl) { return cl.name == vc.clip; });
            if (clip_it == asset.rig.clips.end()) {
                fail(make_error(ErrorCode::NotFound, "VatCrowd clip not found.", vc.clip).error());
                return;
            }
            const animation::SkinnedMeshData& m = asset.rig.meshes.front();
            auto baked = animation::bake_vat(asset.crig, m, *clip_it, {.fps = vc.fps});
            if (!baked) {
                fail(baked.error());
                return;
            }
            crowd.clip = std::move(*baked);
            std::vector<asset::Vertex> verts(m.positions.size());
            for (usize i = 0; i < verts.size(); ++i) {
                verts[i].position = {m.positions[i].x, m.positions[i].y, m.positions[i].z};
                verts[i].normal = {m.normals[i].x, m.normals[i].y, m.normals[i].z};
            }
            const auto make = [&](rhi::BufferHandle& out, const rhi::BufferDesc& d, std::span<const u8> bytes) -> bool {
                auto b = device->create_buffer(d);
                if (!b) {
                    err = b.error();
                    return false;
                }
                out = *b;
                if (auto r = device->upload_buffer(out, bytes); !r) {
                    err = r.error();
                    return false;
                }
                return true;
            };
            const auto& fr = crowd.clip.frames;
            if (!make(crowd.frames, {.size_bytes = fr.size() * 16u, .storage_buffer = true, .debug_name = "vat_frames"},
                      {reinterpret_cast<const u8*>(fr.data()), fr.size() * 16u}) ||
                !make(crowd.vb, {.size_bytes = verts.size() * sizeof(asset::Vertex), .vertex_buffer = true, .debug_name = "vat_rest"},
                      {reinterpret_cast<const u8*>(verts.data()), verts.size() * sizeof(asset::Vertex)}) ||
                !make(crowd.ib, {.size_bytes = (*a)->indices.size() * 4u, .index_buffer = true, .debug_name = "vat_indices"},
                      {reinterpret_cast<const u8*>((*a)->indices.data()), (*a)->indices.size() * 4u})) {
                fail(*err);
                return;
            }
            crowd.index_count = static_cast<u32>(m.indices.size());
            // Scatter: seeded rejection sampling with a minimum spacing, ground from the physics ray.
            const animation::CrowdScatter sc = animation::scatter_crowd(vc.count, vc.extent, vc.min_spacing_m, vc.seed);
            for (usize i = 0; i < sc.points.size(); ++i) {
                Vec3 lp(sc.points[i][0], 0.0f, sc.points[i][1]);
                const Vec3 wp = Vec3(base * Vec4(lp, 1.0f));
                if (auto g = ground(wp + Vec3(0.0f, 1.0f, 0.0f), 3.0f)) lp.y = g->point.y - base[3][1];
                crowd.local.push_back(glm::rotate(glm::translate(Mat4(1.0f), lp), sc.draws[i][0] * 6.2831853f, Vec3(0, 1, 0)));
                crowd.phase.push_back(sc.draws[i][1] * static_cast<f32>(crowd.clip.frame_count));
            }
            const f32 r = (std::max)(vc.extent[0], vc.extent[1]) + 1.0f;
            crowd.bounds = {base[3][0] - r, base[3][1] - 1.0f, base[3][2] - r, base[3][0] + r, base[3][1] + 3.0f, base[3][2] + r};
            vat_bake_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - b0).count();
        }
        const f32 prev = crowd.time;
        crowd.time += dt * vc.playback * crowd.clip.fps;
        render::PbrMaterialData mat{};
        mat.base_color_factor = vc.base_color;
        mat.roughness_factor = vc.roughness;
        mat.metallic_factor = vc.metallic;
        if (!vc.material.empty()) detail::apply_material_file(scene_dir, vc.material, mat);
        // One instanced draw per mesh LOD; an instance's LOD follows its projected height like URO.
        std::array<render::PbrDrawItem, 3> lods;
        for (u32 l = 0; l < 3u; ++l) {
            render::PbrDrawItem& d = lods[l];
            d = {.vertex_buffer = crowd.vb, .index_buffer = crowd.ib, .index_count = (*a)->lod[l][1],
                 .first_index = (*a)->lod[l][0], .material = mat, .world_bounds = crowd.bounds, .cullable = true};
            d.deform.vat_frames = crowd.frames;
            d.deform.vat_vertex_count = crowd.clip.vertex_count;
            d.deform.vat_frame_count = crowd.clip.frame_count;
            d.deform.shadow_range = (*a)->lod[2]; // crowd shadows: coarsest LOD
        }
        for (usize i = 0; i < crowd.local.size(); ++i) {
            const Mat4 wm = base * crowd.local[i];
            const f32 px = animation::screen_height_px(asset.crig.desc().height_m, glm::length(Vec3(wm[3]) - view.camera),
                                                       view.fov_y_rad, view.viewport_height);
            render::PbrDrawItem& d = lods[lod_level(animation::select_anim_lod(px).interval)];
            const auto m = to_arr(wm);
            d.instances.push_back({.model = m, .prev_model = m});
            d.deform.vat_time.push_back({crowd.phase[i] + crowd.time, crowd.phase[i] + prev});
        }
        for (auto& d : lods) {
            if (!d.instances.empty()) draws.push_back(std::move(d));
        }
    });
    for (auto it = crowds.begin(); it != crowds.end();) {
        if (it->second.seen != frame) {
            device->wait_idle(); // rare (crowd removed); its buffers may be in flight
            retire_crowd(it->second);
            it = crowds.erase(it);
        } else {
            ++it;
        }
    }
    return {};
}

} // namespace yr::runtime

#endif
