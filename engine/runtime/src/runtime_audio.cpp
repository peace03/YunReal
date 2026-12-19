// ECR-G10: per-step audio environment (doppler, occlusion, reverb zones, ambience).
// yr_audio stays below yr_physics: the occlusion raycast is injected here as a callback.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

/// 1 when a non-trigger collider blocks listener -> source, else 0 (v1: one ray, no partial).
/// The source's own collider is ignored by the filter; hits on the listener's own collider are
/// stepped through (convex shapes are solid, so a ray starting inside one hits at distance 0).
f32 occlusion_ray(const physics::PhysicsWorld& physics, const Vec3& listener, const Vec3& source,
                  u64 source_entity, u64 listener_entity) {
    const Vec3 d = source - listener;
    f32 remaining = glm::length(d);
    if (!(remaining > 0.05f)) {
        return 0.0f;
    }
    const Vec3 dir = d / remaining;
    Vec3 from = listener;
    // ponytail: 0.25 m steps out of the listener's collider, 8 tries (2 m); bigger listener
    // bodies would need a two-entity ignore filter in PhysicsWorld.
    for (int i = 0; i < 8 && remaining > 0.0f; ++i) {
        const auto hit = physics.raycast(from, dir, remaining,
                                         {.include_triggers = false, .ignore_user_data = source_entity});
        if (!hit) {
            return 0.0f;
        }
        if (listener_entity == 0 || hit->user_data != listener_entity) {
            return 1.0f;
        }
        const f32 advance = hit->distance + 0.25f;
        from += dir * advance;
        remaining -= advance;
    }
    return 0.0f;
}

} // namespace

// ECR-A02: splat-weighted TerrainLayer.footstep_hardness under `position` (first Terrain, the same
// extent / UV as Terrain.splatmaps), the cliff layer where |N.y| < cliff_slope_threshold. -1 when no
// layer sets a hardness, outside the terrain or when its maps cannot be read (warned once).
f32 EngineRuntime::Impl::footstep_hardness_at(const Vec3& position) {
    const ecs::Transform* tr = nullptr;
    const ecs::Terrain* t = nullptr;
    world.raw().each([&](const ecs::Transform& a, const ecs::Terrain& b) {
        if (t == nullptr) {
            tr = &a;
            t = &b;
        }
    });
    if (t == nullptr || t->heightmap_width < 2u || t->heightmap_height < 2u || !(t->sample_spacing_m > 0.0f) ||
        std::none_of(t->layers.begin(), t->layers.end(), [](const ecs::TerrainLayer& l) { return l.footstep_hardness >= 0.0f; })) {
        return -1.0f;
    }
    std::string key = active_scene_dir.generic_string() + '|' + t->heightmap;
    for (const auto& s : t->splatmaps) key += '|' + s;
    if (footstep_surface.key != key) {
        footstep_surface = FootstepSurface{.key = key};
        auto heights = detail::load_terrain_heights(active_scene_dir, *t);
        bool ok = heights.has_value() && !t->splatmaps.empty();
        if (ok) footstep_surface.heights = std::move(*heights);
        for (const auto& s : t->splatmaps) {
            if (!ok) break;
            const std::filesystem::path path = detail::resolve_scene_asset_path(active_scene_dir, s);
            auto img = asset::load_image_rgba8(detail::path_to_utf8(path.empty() ? detail::path_from_utf8(s) : path));
            ok = img.has_value() && img->width > 0 && img->height > 0;
            if (ok) footstep_surface.splats.push_back(std::move(*img));
        }
        footstep_surface.valid = ok;
        if (!ok) log_warn("TerrainLayer.footstep_hardness: the terrain heightmap / splat maps could not be read; footsteps keep the clip hardness.");
    }
    if (!footstep_surface.valid) return -1.0f;
    const f32 sx = (position.x - tr->position[0]) / t->sample_spacing_m;
    const f32 sz = (position.z - tr->position[2]) / t->sample_spacing_m;
    const f32 wmax = static_cast<f32>(t->heightmap_width - 1u), hmax = static_cast<f32>(t->heightmap_height - 1u);
    if (!(sx >= 0.0f && sz >= 0.0f && sx <= wmax && sz <= hmax)) return -1.0f;
    const auto layer_hardness = [&](u32 i) { return i < t->layers.size() ? t->layers[i].footstep_hardness : -1.0f; };
    // Slope from the height samples around the point (one cell each way).
    const auto height = [&](f32 x, f32 z) {
        const u32 ix = static_cast<u32>(std::clamp(x, 0.0f, wmax)), iz = static_cast<u32>(std::clamp(z, 0.0f, hmax));
        const usize idx = static_cast<usize>(iz) * t->heightmap_width + ix;
        return idx < footstep_surface.heights.size() ? footstep_surface.heights[idx] : 0.0f;
    };
    const f32 dhx = (height(sx + 1.0f, sz) - height(sx - 1.0f, sz)) * (tr->scale[1] != 0.0f ? tr->scale[1] : 1.0f);
    const f32 dhz = (height(sx, sz + 1.0f) - height(sx, sz - 1.0f)) * (tr->scale[1] != 0.0f ? tr->scale[1] : 1.0f);
    const f32 run = 2.0f * t->sample_spacing_m;
    const f32 ny = run / std::sqrt(dhx * dhx + dhz * dhz + run * run);
    if (ny < t->cliff_slope_threshold && layer_hardness(t->cliff_layer) >= 0.0f) return layer_hardness(t->cliff_layer);
    f32 sum = 0.0f, wsum = 0.0f;
    for (usize m = 0; m < footstep_surface.splats.size() && m < 2u; ++m) {
        const auto& img = footstep_surface.splats[m];
        const u32 px = std::min(static_cast<u32>(sx / wmax * static_cast<f32>(img.width - 1u) + 0.5f), img.width - 1u);
        const u32 pz = std::min(static_cast<u32>(sz / hmax * static_cast<f32>(img.height - 1u) + 0.5f), img.height - 1u);
        const usize base = (static_cast<usize>(pz) * img.width + px) * 4u;
        for (u32 c = 0; c < 4u && base + c < img.pixels.size(); ++c) {
            const f32 h = layer_hardness(static_cast<u32>(m) * 4u + c);
            const f32 w = static_cast<f32>(img.pixels[base + c]) / 255.0f;
            if (h >= 0.0f && w > 0.0f) {
                sum += h * w;
                wsum += w;
            }
        }
    }
    return wsum > 1e-3f ? sum / wsum : -1.0f;
}

namespace {

u64 mix_hash(u64 h, std::string_view s) {
    for (const char c : s) h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
    return (h ^ 0xFFu) * 0x100000001B3ull;
}

u64 mix_hash(u64 h, f32 v) {
    u32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (h ^ bits) * 0x100000001B3ull;
}

bool static_collider(flecs::entity e, const ecs::Collider& c) {
    if (c.is_trigger) return false;
    const auto* rb = e.try_get<ecs::RigidBody>();
    return rb == nullptr || rb->motion_type == "static";
}

// Terrain absorption / transmission: soil and grass (earth blocks sound entirely).
constexpr f32 kTerrainAbsorption = 0.3f;
constexpr f32 kTerrainTransmissionDb = -60.0f;
// Bounds the acoustic BVH (~64 B per triangle): terrain downsampled to <= 256 cells a side, then
// mesh colliders until the cap (the rest skipped with a warning).
constexpr u32 kTerrainCells = 256;
constexpr usize kMaxAcousticTriangles = 400000;

} // namespace

void EngineRuntime::Impl::update_acoustic_meshes() {
    bool acoustics = false;
    world.raw().each([&](const ecs::AudioListener& l) { acoustics = acoustics || (l.active && l.acoustics); });
    if (!acoustics) {
        if (acoustic_mesh_signature != 0) {
            audio_engine.set_static_acoustic_meshes({});
            acoustic_mesh_signature = 0;
        }
        return;
    }
    if (acoustic_mesh_check++ % 60u != 0u) return;
    u64 sig = mix_hash(0xCBF29CE484222325ull, active_scene_dir.generic_string());
    world.raw().each([&](flecs::entity e, const ecs::Collider& c, const ecs::Transform& t) {
        if ((c.shape != "mesh" && c.shape != "convex") || !static_collider(e, c) || !e.has<ecs::MeshRenderer>()) return;
        sig = mix_hash(sig, e.get<ecs::MeshRenderer>().mesh);
        const Mat4 m = ecs::world_matrix(e, t);
        for (int i = 0; i < 16; ++i) sig = mix_hash(sig, m[i / 4][i % 4]);
        sig = mix_hash(mix_hash(sig, c.acoustic_absorption), c.acoustic_transmission_db);
    });
    world.raw().each([&](const ecs::Terrain& t, const ecs::Transform& tr) {
        if (!t.generate_collider) return;
        sig = mix_hash(mix_hash(sig, t.heightmap), t.sample_spacing_m);
        for (const f32 v : {tr.position[0], tr.position[1], tr.position[2], t.height_scale, t.height_offset}) sig = mix_hash(sig, v);
    });
    if (sig == acoustic_mesh_signature) return;
    acoustic_mesh_signature = sig;

    std::vector<audio::AcousticMesh> meshes;
    usize tris = 0;
    bool capped = false;
    world.raw().each([&](const ecs::Terrain& t, const ecs::Transform& tr) {
        if (!t.generate_collider || t.heightmap_width < 2u || t.heightmap_height < 2u || !(t.sample_spacing_m > 0.0f)) return;
        auto heights = detail::load_terrain_heights(active_scene_dir, t);
        if (!heights || heights->size() < static_cast<usize>(t.heightmap_width) * t.heightmap_height) return;
        const u32 step = (std::max)(1u, ((std::max)(t.heightmap_width, t.heightmap_height) + kTerrainCells - 1u) / kTerrainCells);
        std::vector<u32> xs, zs;
        for (u32 x = 0; x < t.heightmap_width; x += step) xs.push_back(x);
        if (xs.back() != t.heightmap_width - 1u) xs.push_back(t.heightmap_width - 1u);
        for (u32 z = 0; z < t.heightmap_height; z += step) zs.push_back(z);
        if (zs.back() != t.heightmap_height - 1u) zs.push_back(t.heightmap_height - 1u);
        audio::AcousticMesh m{.absorption = kTerrainAbsorption, .transmission_db = kTerrainTransmissionDb};
        m.positions.reserve(xs.size() * zs.size());
        for (const u32 z : zs) {
            for (const u32 x : xs) {
                m.positions.emplace_back(tr.position[0] + static_cast<f32>(x) * t.sample_spacing_m,
                                         tr.position[1] + (*heights)[static_cast<usize>(z) * t.heightmap_width + x],
                                         tr.position[2] + static_cast<f32>(z) * t.sample_spacing_m);
            }
        }
        const u32 nx = static_cast<u32>(xs.size());
        for (u32 j = 0; j + 1 < zs.size(); ++j) {
            for (u32 i = 0; i + 1 < nx; ++i) {
                const u32 a = j * nx + i, b = a + 1, c = a + nx, d = c + 1;
                m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
            }
        }
        tris += m.indices.size() / 3;
        meshes.push_back(std::move(m));
    });
    world.raw().each([&](flecs::entity e, const ecs::Collider& c, const ecs::Transform& t) {
        if ((c.shape != "mesh" && c.shape != "convex") || !static_collider(e, c) || !e.has<ecs::MeshRenderer>()) return;
        const auto src = detail::load_collision_model(active_scene_dir, e.get<ecs::MeshRenderer>().mesh);
        if (!src) return;
        const Mat4 world_m = ecs::world_matrix(e, t);
        audio::AcousticMesh m{.absorption = std::isfinite(c.acoustic_absorption) ? std::clamp(c.acoustic_absorption, 0.0f, 1.0f) : 0.1f,
                              .transmission_db = std::isfinite(c.acoustic_transmission_db) ? (std::min)(c.acoustic_transmission_db, 0.0f) : -30.0f};
        for (const auto& inst : src->instances) {
            if (inst.mesh_index >= src->meshes.size()) continue;
            const auto& mesh = src->meshes[inst.mesh_index];
            if (tris + mesh.indices.size() / 3 > kMaxAcousticTriangles) {
                capped = true;
                continue;
            }
            const Mat4 xf = world_m * inst.transform;
            const u32 base = static_cast<u32>(m.positions.size());
            for (const Vec3& p : mesh.positions) m.positions.push_back(Vec3(xf * glm::vec4(p, 1.0f)));
            for (const u32 i : mesh.indices) m.indices.push_back(base + i);
            tris += mesh.indices.size() / 3;
        }
        if (!m.indices.empty()) meshes.push_back(std::move(m));
    });
    if (capped) {
        log_warn("Acoustics: static mesh colliders exceed " + std::to_string(kMaxAcousticTriangles) +
                 " triangles; the rest are left out of the acoustic geometry.");
    }
    audio_engine.set_static_acoustic_meshes(std::move(meshes));
}

Result<void> EngineRuntime::Impl::update_audio(f32 dt) {
    if (!audio_occlusion_installed) {
        // Impl is heap-owned by EngineRuntime, so `this` outlives the engine's callback.
        audio_engine.set_occlusion_query([this](const Vec3& l, const Vec3& s, u64 entity) {
            return physics_initialized ? occlusion_ray(physics_world, l, s, entity, audio_listener_entity) : 0.0f;
        });
        audio_engine.set_surface_hardness_query([this](const Vec3& p) { return footstep_hardness_at(p); });
        audio_occlusion_installed = true;
    }
    update_acoustic_meshes();
    audio_listener_entity = 0;
    // Same pick as AudioEngine::sync_from_ecs: first active listener with a Transform.
    world.raw().each([&](flecs::entity e, const ecs::AudioListener& l, const ecs::Transform&) {
        if (l.active && audio_listener_entity == 0) {
            audio_listener_entity = e.id();
        }
    });
    update_weather_audio(); // item 181: weather.rain / .wind / .fog / .wetness ambience parameters
    // Audio never stops the simulation/player: bad clips, decode failures and voice limits only
    // warn (failed voices are parked by the engine, so each warns once).
    // max_voices (OutOfMemory) retries every step, so it stays silent instead of spamming.
    if (auto r = audio_engine.update(world, dt); !r && r.error().code != ErrorCode::OutOfMemory) {
        log_warn("Audio update skipped: " + describe(r.error()));
    }
    return {};
}

#endif

} // namespace yr::runtime
