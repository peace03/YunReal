// Item 205 (Phase D1-c): Destructible glass panes / props. Pre-fracture (forensics::fracture_voronoi,
// manifold) runs once when the component is first seen ("prefracture": scene load) or inside the
// break ("runtime", comparison). The shards share one vertex / index buffer (one range each) and
// one convex physics shape each; breaking hides the MeshRenderer and spawns every shard as a
// dynamic body on the "debris" layer (collides with static geometry only, island sleep) with a
// push along the break direction plus a radial part from the impact point. While the forensic
// timeline scrubs, shards are drawn at their recorded pose (physics is paused, never rewound).

#include "runtime_forensics_state.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] std::array<f32, 16> to_arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), &m, sizeof(a));
    return a;
}

/// Rotation + translation of a world matrix (scale dropped: shards are in metres).
[[nodiscard]] Mat4 rigid_of(const Mat4& m) {
    Mat4 r(1.0f);
    for (int c = 0; c < 3; ++c) {
        const Vec3 axis(m[c]);
        const f32 len = glm::length(axis);
        r[c] = Vec4(len > 1e-8f ? axis / len : Vec3(c == 0, c == 1, c == 2), 0.0f);
    }
    r[3] = m[3];
    return r;
}

[[nodiscard]] std::string signature_of(const ecs::Destructible& d, const ecs::Transform& tr, const std::string& mesh) {
    return std::format("{}|{}|{}|{},{},{}|{}|{}|{},{},{}|{}|{},{},{}|{}", d.source, d.kind, d.fracture, d.half_extents[0], d.half_extents[1],
                       d.half_extents[2], d.pieces, d.seed, d.impact_point[0], d.impact_point[1], d.impact_point[2],
                       d.impact_bias, tr.scale[0], tr.scale[1], tr.scale[2], d.source == "mesh" ? mesh : std::string());
}

/// One convex physics shape per shard ("<shape_prefix><i>", hull relative to the shard center).
template <class Destruct>
Result<void> ensure_shapes(physics::PhysicsWorld& pw, Destruct& d) {
    if (d.shapes_ready || !d.fracture) return {};
    for (usize i = 0; i < d.fracture->pieces.size(); ++i) {
        physics::MeshColliderSource s;
        s.meshes.push_back({.positions = d.fracture->pieces[i].hull, .indices = {}});
        s.instances.push_back({.mesh_index = 0});
        if (auto r = pw.prepare_mesh_shape(d.shape_prefix + std::to_string(i), s, true); !r) return r;
    }
    d.shapes_ready = true;
    return {};
}

} // namespace

Result<void> EngineRuntime::Impl::forensic_fracture(flecs::entity e, const ecs::Destructible& dc, const ecs::Transform& tr) {
    auto& im = *this;
    ForensicsRuntime::Destruct& d = forensics->destructs[e.id()];
    const auto t0 = Clock::now();
    forensics::FractureSource src;
    if (dc.source == "mesh") {
        const auto* mr = e.try_get<ecs::MeshRenderer>();
        if (mr == nullptr) return make_error(ErrorCode::InvalidArgument, "Destructible source \"mesh\" needs a MeshRenderer.");
        auto model = im.get_or_upload_model(mr->mesh);
        if (!model) return std::unexpected(model.error());
        const Mat4 scale = glm::scale(Mat4(1.0f), Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
        for (const CachedModelInstance& inst : (*model)->instances) {
            const asset::MeshAsset& m = (*model)->meshes[inst.mesh_index].cpu_mesh;
            Mat4 node(1.0f);
            std::memcpy(&node, inst.world.data(), sizeof(node));
            const u32 base = static_cast<u32>(src.positions.size());
            for (const auto& v : m.vertices) src.positions.push_back(Vec3(scale * node * Vec4(v.position[0], v.position[1], v.position[2], 1.0f)));
            for (const u32 i : m.indices) src.indices.push_back(base + i);
        }
    } else {
        src = forensics::make_box_source(Vec3(dc.half_extents[0], dc.half_extents[1], dc.half_extents[2]));
    }
    auto fr = forensics::fracture_voronoi(src, {.pieces = (std::max)(dc.pieces, 1u),
                                                .seed = dc.seed,
                                                .impact_point = Vec3(dc.impact_point[0], dc.impact_point[1], dc.impact_point[2]),
                                                .impact_bias = dc.impact_bias});
    if (!fr) return std::unexpected(fr.error());
    rhi::IRhiDevice& dev = *im.device;
    auto vb = dev.create_buffer({.size_bytes = fr->vertices.size() * sizeof(asset::Vertex), .vertex_buffer = true,
                                 .debug_name = "forensic_shards_vb"});
    if (!vb) return std::unexpected(vb.error());
    auto ib = dev.create_buffer({.size_bytes = fr->indices.size() * sizeof(u32), .index_buffer = true,
                                 .debug_name = "forensic_shards_ib"});
    if (!ib) {
        dev.destroy_buffer(*vb);
        return std::unexpected(ib.error());
    }
    d.vb = *vb;
    d.ib = *ib;
    if (auto r = dev.upload_buffer(d.vb, {reinterpret_cast<const u8*>(fr->vertices.data()), fr->vertices.size() * sizeof(asset::Vertex)}); !r) return r;
    if (auto r = dev.upload_buffer(d.ib, {reinterpret_cast<const u8*>(fr->indices.data()), fr->indices.size() * sizeof(u32)}); !r) return r;
    d.shape_prefix = std::format("forensic://{}/{:016x}/", e.id(), std::hash<std::string>{}(d.signature));
    d.shapes_ready = false;
    d.fracture = std::move(*fr);
    if (im.physics_initialized) {
        if (auto r = ensure_shapes(im.physics_world, d); !r) return r;
    }
    d.fracture_ms = ms_since(t0);
    return {};
}

Result<f64> EngineRuntime::Impl::forensic_shatter(flecs::entity e, ecs::Destructible& dc, const ecs::Transform& tr,
                                                  std::optional<Vec3> impact_world, std::optional<Vec3> direction) {
    auto& im = *this;
    ForensicsRuntime::Destruct& d = forensics->destructs[e.id()];
    const auto t0 = Clock::now();
    if (!im.physics_initialized) return make_error(ErrorCode::InvalidArgument, "Destructible needs physics.");
    if (!d.fracture) {
        if (auto r = forensic_fracture(e, dc, tr); !r) return std::unexpected(r.error());
    }
    if (auto r = ensure_shapes(im.physics_world, d); !r) return std::unexpected(r.error());
    const forensics::FractureResult& f = *d.fracture;
    const Mat4 pane = rigid_of(ecs::world_matrix(e, tr));
    const Quat rot = glm::normalize(glm::quat_cast(Mat3(pane)));
    const Vec3 impact = impact_world.value_or(Vec3(pane * Vec4(dc.impact_point[0], dc.impact_point[1], dc.impact_point[2], 1.0f)));
    Vec3 push = direction.value_or(-Vec3(pane[2]));
    push = glm::length(push) > 1e-6f ? glm::normalize(push) : Vec3(0.0f, 0.0f, -1.0f);
    for (auto& s : d.shards) im.physics_world.destroy_body(s.body);
    d.shards.clear();
    d.shards.reserve(f.pieces.size());
    for (usize i = 0; i < f.pieces.size(); ++i) {
        const forensics::FracturePiece& p = f.pieces[i];
        const Vec3 pos = Vec3(pane * Vec4(p.center, 1.0f));
        const f32 mass = (std::max)(p.volume * dc.density_kg_m3, 1e-3f);
        physics::BodyDesc bd;
        bd.body = ecs::RigidBody{.motion_type = "dynamic", .mass = mass, .linear_damping = 0.1f, .angular_damping = 0.3f};
        bd.collider.shape = "convex";
        bd.collider.friction = 0.6f;
        bd.collider.restitution = 0.15f;
        bd.collider.group = "debris";
        bd.position = pos;
        bd.rotation = rot;
        bd.user_data = 0; // shards are not entities (queries must not resolve them to the pane)
        bd.mesh_key = d.shape_prefix + std::to_string(i);
        auto body = im.physics_world.create_body(bd);
        if (!body) return std::unexpected(body.error());
        const Vec3 radial = pos - impact;
        const f32 dist = glm::length(radial);
        const Vec3 dir = push + (dist > 1e-5f ? radial / dist : Vec3(0.0f)) * 0.6f;
        const Vec3 impulse = dir * (mass * dc.impulse / (1.0f + 3.0f * dist));
        (void)im.physics_world.add_impulse(*body, impulse, pos);
        d.shards.push_back({.body = *body});
    }
    if (auto* mr = e.try_get_mut<ecs::MeshRenderer>(); mr != nullptr && mr->visible) {
        mr->visible = false;
        d.hid_mesh = true;
    }
    d.broken = true;
    d.break_time = im.sim_time_seconds;
    d.break_ms = ms_since(t0);
    return d.break_ms;
}

Result<void> EngineRuntime::Impl::update_forensic_debris(std::vector<render::PbrDrawItem>& draws) {
    if (!forensics) return {};
    ForensicsRuntime& fr = *forensics;
    const auto t0 = Clock::now();
    fr.shards_drawn = 0;
    flecs::world& w = world.raw();
    std::optional<Error> err;
    f64 one_time_ms = 0.0; // fracture / break work, reported on its own (not in debris_ms)
    w.each([&](flecs::entity e, ecs::Destructible& dc, const ecs::Transform& tr) {
        if (err || !dc.enabled) return;
        ForensicsRuntime::Destruct& d = fr.destructs[e.id()];
        d.seen = fr.frame;
        const auto* mr = e.try_get<ecs::MeshRenderer>();
        const std::string sig = signature_of(dc, tr, mr ? mr->mesh : std::string());
        if (sig != d.signature && !d.broken) {
            fr.retire(d);
            d.fracture.reset();
            d.signature = sig;
            if (mr != nullptr) detail::apply_material_file(active_scene_dir, mr->material, d.material);
            if (!dc.material.empty()) {
                d.material = {};
                detail::apply_material_file(active_scene_dir, dc.material, d.material);
            } else if (mr == nullptr || mr->material.empty()) {
                d.material = {};
                if (dc.kind == "glass") {
                    d.material.base_color_factor = {0.78f, 0.88f, 0.92f, 0.28f};
                    d.material.roughness_factor = 0.06f;
                    d.material.metallic_factor = 0.0f;
                    d.material.transparent = true;
                }
            }
        }
        if (!d.fracture && dc.fracture == "prefracture") {
            const auto b0 = Clock::now();
            if (auto r = forensic_fracture(e, dc, tr); !r) {
                spdlog::warn("Destructible '{}' disabled: {}", e.name().c_str(), describe(r.error()));
                dc.enabled = false;
                return;
            }
            one_time_ms += ms_since(b0);
        }
        if (dc.broken && !d.broken) {
            const auto b0 = Clock::now();
            if (auto r = forensic_shatter(e, dc, tr, std::nullopt, std::nullopt); !r) {
                err = r.error();
                return;
            }
            one_time_ms += ms_since(b0);
        } else if (!dc.broken && d.broken) { // reset (editor / MCP): the pane is whole again
            for (auto& s : d.shards) physics_world.destroy_body(s.body);
            d.shards.clear();
            d.broken = false;
            if (auto* m = e.try_get_mut<ecs::MeshRenderer>(); m != nullptr && d.hid_mesh) m->visible = true;
            d.hid_mesh = false;
        }
        if (!d.broken || !d.fracture) return;
        const forensics::FractureResult& f = *d.fracture;
        for (usize i = 0; i < d.shards.size() && i < f.pieces.size(); ++i) {
            ForensicsRuntime::Shard& s = d.shards[i];
            const u64 track_id = forensics_detail::shard_track_id(e.id(), static_cast<u32>(i));
            Mat4 model(1.0f);
            bool posed = false;
            if (fr.scrubbing) {
                const auto s0 = Clock::now();
                if (const i32 t = fr.cache.find_track(track_id); t >= 0) posed = fr.cache.sample(static_cast<u32>(t), fr.sample_time, model, {});
                fr.scrub_us += std::chrono::duration<f64, std::micro>(Clock::now() - s0).count();
            }
            if (!posed) {
                auto bs = physics_world.body_state(s.body);
                if (!bs) continue;
                model = glm::translate(Mat4(1.0f), bs->position) * glm::mat4_cast(bs->rotation);
                if (fr.key_open) fr.cache.record(fr.cache.track(track_id, 0u), model);
            }
            const auto arr = to_arr(model);
            render::PbrDrawItem item{.model_matrix = arr,
                                     .prev_model_matrix = s.has_prev ? s.prev : arr,
                                     .vertex_buffer = d.vb,
                                     .index_buffer = d.ib,
                                     .index_count = f.pieces[i].index_count,
                                     .first_index = f.pieces[i].first_index,
                                     .material = d.material};
            draws.push_back(std::move(item));
            s.prev = arr;
            s.has_prev = true;
            ++fr.shards_drawn;
        }
    });
    if (err) return std::unexpected(*err);
    for (auto it = fr.destructs.begin(); it != fr.destructs.end();) {
        if (it->second.seen != fr.frame) { // entity removed (or scene rebuilt)
            for (auto& s : it->second.shards) physics_world.destroy_body(s.body);
            fr.retire(it->second);
            it = fr.destructs.erase(it);
        } else {
            ++it;
        }
    }
    fr.debris_ms = (std::max)(0.0, ms_since(t0) - one_time_ms);
    fr.debris_ms_max = (std::max)(fr.debris_ms_max, fr.debris_ms);
    return {};
}

#endif

} // namespace yr::runtime
