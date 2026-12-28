// Interactive water ripples and splashes: finds what moves through the surface this frame (rigid bodies, character
// capsules, the legs of skinned characters) and hands it to the PBR ripple grid and splashes
// (water_ripple.cpp, water_splash.cpp).
#ifdef YR_RUNTIME_HAS_PHASE3
#include "runtime_character_state.hpp"
#endif
#include "runtime_internal.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::runtime {

namespace {

using Tracker = WaterRippleTracker;

constexpr f32 kTeleportMps = 25.0f; ///< faster than this = placed somewhere else, not moved there
constexpr f32 kStillMps = 0.015f;   ///< slower contacts make no ripple (and let the grid go calm)

/// The horizontal cut of an oriented body as a row of circles along its longer side.
struct Cut {
    u32 count = 0;
    f32 radius = 0.0f;
    Vec3 first{0.0f}; ///< centre of the first circle, on the body's axis at the body's own height
    Vec3 step{0.0f};
};

/// `axes`: half extents as world vectors.
[[nodiscard]] Cut cut_of(const Vec3& center, const Mat3& axes) noexcept {
    f32 xx = 0.0f, zz = 0.0f, xz = 0.0f;
    for (int i = 0; i < 3; ++i) {
        xx += axes[i].x * axes[i].x;
        zz += axes[i].z * axes[i].z;
        xz += axes[i].x * axes[i].z;
    }
    const f32 mean = 0.5f * (xx + zz);
    const f32 spread = std::sqrt(0.25f * (xx - zz) * (xx - zz) + xz * xz);
    const f32 half_long = std::sqrt(std::max(mean + spread, 0.0f));
    const f32 half_short = std::max(std::sqrt(std::max(mean - spread, 0.0f)), 0.02f);
    const f32 angle = 0.5f * std::atan2(2.0f * xz, xx - zz);
    const Vec3 dir(std::cos(angle), 0.0f, std::sin(angle));
    Cut cut{.count = static_cast<u32>(std::clamp(std::round(half_long / half_short), 1.0f, 4.0f)), .radius = half_short};
    const f32 reach = std::max(half_long - half_short, 0.0f);
    if (cut.count == 1u) {
        cut.radius = std::sqrt(half_long * half_short);
        cut.first = center;
    } else {
        cut.first = center - dir * reach;
        cut.step = dir * (2.0f * reach / static_cast<f32>(cut.count - 1u));
    }
    return cut;
}

/// Adds the contact of a point of a body that moved `from` -> `to` and is cut by the surface, or just
/// went through it (`entered`: above it a frame ago).
void add_contact(std::vector<render::WaterRippleContact>& out, const Vec3& from, const Vec3& to, f32 radius, bool entered, f32 dt,
                 u64 body) {
    const Vec3 v = (to - from) / dt;
    const f32 speed = glm::length(v);
    if (!std::isfinite(speed) || speed > kTeleportMps || (speed < kStillMps && !entered)) return;
    out.push_back({.from = {from.x, from.y, from.z},
                   .to = {to.x, to.y, to.z},
                   .radius = radius,
                   .impact_mps = entered ? std::max(-v.y, 0.0f) : 0.0f,
                   .body = body});
}

/// One tracked upright or oriented solid. `model`: rigid world matrix (it carries last frame's points).
void track_solid(Tracker::Solid& t, const Mat4& model, const Mat3& axes, const Vec3& center, f32 level, f32 dt,
                 u64 body, std::vector<render::WaterRippleContact>& out) {
    const f32 half_y = std::abs(axes[0].y) + std::abs(axes[1].y) + std::abs(axes[2].y);
    const bool above = center.y - half_y > level;
    const bool crossing = !above && center.y + half_y > level;
    const bool entered = t.seen && t.above && !above;
    if (t.seen && (crossing || entered)) {
        const Cut cut = cut_of(center, axes);
        const Mat4 back = t.model * glm::inverse(model);
        for (u32 i = 0; i < cut.count; ++i) {
            const Vec3 q = cut.first + cut.step * static_cast<f32>(i);
            add_contact(out, Vec3(back * Vec4(q, 1.0f)), q, cut.radius, entered, dt, body);
        }
    }
    t.model = model;
    t.above = above;
    t.seen = true;
}

[[nodiscard]] Mat4 without_scale(const Mat4& m) noexcept {
    Mat4 r = m;
    for (int i = 0; i < 3; ++i) {
        const f32 len = glm::length(Vec3(m[i]));
        if (len > 1e-6f) r[i] = Vec4(Vec3(m[i]) / len, 0.0f);
    }
    return r;
}

} // namespace

void EngineRuntime::Impl::update_water_ripples(const std::vector<render::PbrWaterData>& bodies, const Vec3& camera) {
    // One grid: the closest water body that wants ripples or splashes.
    const auto distance = [&](const render::PbrWaterData& w) {
        f32 dx = 0.0f, dz = 0.0f;
        if (w.bounds_xz[2] > w.bounds_xz[0] && w.bounds_xz[3] > w.bounds_xz[1]) {
            dx = std::max({w.bounds_xz[0] - camera.x, camera.x - w.bounds_xz[2], 0.0f});
            dz = std::max({w.bounds_xz[1] - camera.z, camera.z - w.bounds_xz[3], 0.0f});
        }
        f32 d = std::hypot(dx, dz);
        if (w.disc_xz_radius[2] > 0.0f) {
            d = std::max(d, std::hypot(camera.x - w.disc_xz_radius[0], camera.z - w.disc_xz_radius[1]) - w.disc_xz_radius[2]);
        }
        return std::hypot(d, camera.y - w.sea_level_y);
    };
    usize best = bodies.size();
    f32 best_distance = 0.0f;
    for (usize i = 0; i < bodies.size(); ++i) {
        if (!(bodies[i].ripple_strength > 0.0f || bodies[i].splash_strength > 0.0f)) continue;
        const f32 d = distance(bodies[i]);
        if (best == bodies.size() || d < best_distance) {
            best = i;
            best_distance = d;
        }
    }
    WaterRippleTracker& t = water_ripples;
    if (best == bodies.size()) {
        if (t.running) {
            t = {};
            pbr_pipeline.set_water_ripples({}); // lets the grid go to sleep
        }
        return;
    }
    const f32 level = bodies[best].sea_level_y;
    const f32 elapsed = t.running ? sim_time_seconds - t.last_time : 0.0f;
    if (!t.running || elapsed < 0.0f || t.level != level) t = {.running = true, .level = level}; // first frame, new scene, other water
    t.last_time = sim_time_seconds;
    render::PbrWaterRippleFrame frame{.dt = std::max(elapsed, 0.0f), .body = static_cast<u32>(best)};
    if (elapsed > 0.0f || t.solids.empty()) {
        ++t.frame;
        collect_water_contacts(level, elapsed, frame.contacts);
    }
    pbr_pipeline.set_water_ripples(std::move(frame));
}

void EngineRuntime::Impl::collect_water_contacts(f32 level, f32 dt, std::vector<render::WaterRippleContact>& out) {
    WaterRippleTracker& t = water_ripples;
    if (!(dt > 0.0f)) dt = config.fixed_dt; // first sight: only remembers where everything is
    const auto solid = [&](u64 id) -> WaterRippleTracker::Solid& {
        auto& s = t.solids[id];
        if (s.frame + 1u != t.frame) s.seen = false; // was gone for a while
        s.frame = t.frame;
        return s;
    };
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::RigidBody& rb, const ecs::Collider& c) {
        if (c.is_trigger || rb.motion_type == "static") return;
        const Mat4 m = ecs::world_matrix(e, tr);
        const Mat4 rigid = without_scale(m);
        Vec3 half(c.half_extents[0], c.half_extents[1], c.half_extents[2]);
        Vec3 local(c.center[0], c.center[1], c.center[2]);
        Mat4 frame = rigid;
        if (c.shape == "sphere") {
            // The cut circle of the sphere (its axes only need the right height and width).
            const Vec3 center(rigid * Vec4(local, 1.0f));
            const f32 dy = std::clamp(center.y - level, -c.radius, c.radius);
            const f32 cut = std::max(std::sqrt(std::max(c.radius * c.radius - dy * dy, 0.0f)), 0.35f * c.radius);
            Mat3 axes(0.0f);
            axes[0] = Vec3(cut, 0.0f, 0.0f);
            axes[1] = Vec3(0.0f, c.radius, 0.0f);
            axes[2] = Vec3(0.0f, 0.0f, cut);
            track_solid(solid(e.id()), rigid, axes, center, level, dt, e.id(), out);
            return;
        }
        if (c.shape == "capsule") {
            half = {c.radius, 0.5f * c.height + c.radius, c.radius};
        } else if (c.shape != "box") { // mesh / convex: the model's bounds
            const ecs::MeshRenderer* mr = e.try_get<ecs::MeshRenderer>();
            const std::string& key = !c.mesh.empty() ? c.mesh : mr != nullptr ? mr->mesh : c.mesh;
            if (key.empty()) return;
            auto model = get_or_upload_model(key);
            if (!model || (*model)->meshes.empty()) return;
            const auto& b = (*model)->meshes.front().local_bounds;
            half = 0.5f * Vec3(b[3] - b[0], b[4] - b[1], b[5] - b[2]);
            local += 0.5f * Vec3(b[3] + b[0], b[4] + b[1], b[5] + b[2]);
            frame = m;
        }
        const Mat3 axes(Vec3(frame[0]) * half.x, Vec3(frame[1]) * half.y, Vec3(frame[2]) * half.z);
        track_solid(solid(e.id()), rigid, axes, Vec3(frame * Vec4(local, 1.0f)), level, dt, e.id(), out);
    });
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::CharacterController& c) {
        if (!c.enabled || e.has<ecs::SkinnedCharacter>()) return;
        Mat4 m(1.0f);
        m[3] = Vec4(tr.position[0], tr.position[1] - c.eye_height + 0.5f * c.height, tr.position[2], 1.0f);
        // Two legs displace less water than the capsule around the whole body.
        const f32 r = 0.6f * c.radius;
        const Mat3 axes(Vec3(r, 0.0f, 0.0f), Vec3(0.0f, 0.5f * c.height, 0.0f), Vec3(0.0f, 0.0f, r));
        track_solid(solid(e.id()), m, axes, Vec3(m[3]), level, dt, e.id(), out);
    });
#ifdef YR_RUNTIME_HAS_PHASE3
    if (characters && !characters->failed) {
        for (const auto& [id, inst] : characters->instances) {
            const flecs::entity e(world.raw(), id);
            if (!inst.anim || inst.anim_graph || inst.seen != characters->frame || !e.is_alive()) continue;
            const auto it = std::ranges::find_if(characters->assets, [&](const auto& a) {
                return a.second.asset && a.second.asset->path == inst.key;
            });
            if (it == characters->assets.end()) continue;
            const animation::CharacterRig& rig = it->second.asset->crig;
            const auto palette = inst.anim->palette();
            const Mat4 model = ecs::world_matrix(e, e.get<ecs::Transform>());
            const auto joint = [&](u32 j) {
                return Vec3(model * palette[j] * Vec4(Vec3(rig.rest_model()[j][3]), 1.0f));
            };
            if (palette.size() < rig.joint_count()) continue;
            const f32 size = rig.desc().height_m / 1.75f;
            const Vec3 pelvis = joint(rig.pelvis());
            if (pelvis.y < level) { // waist-deep or more: one body instead of two legs
                Mat4 m(1.0f);
                m[3] = Vec4(pelvis.x, pelvis.y + 0.35f * size, pelvis.z, 1.0f);
                const Mat3 axes(Vec3(0.17f * size, 0.0f, 0.0f), Vec3(0.0f, 0.4f * size, 0.0f), Vec3(0.0f, 0.0f, 0.17f * size));
                track_solid(solid(id), m, axes, Vec3(m[3]), level, dt, id, out);
                continue;
            }
            auto& legs = t.legs[id];
            legs.resize(rig.feet().size());
            for (usize i = 0; i < legs.size(); ++i) {
                const auto& f = rig.feet()[i];
                // Where the leg goes through the surface: thigh, calf, then foot.
                const std::array<Vec3, 4> chain{joint(f.thigh), joint(f.calf), joint(f.foot), joint(f.ball)};
                constexpr std::array<f32, 3> kRadius{0.085f, 0.06f, 0.055f};
                WaterRippleTracker::Leg& leg = legs[i];
                const bool known = leg.frame + 1u == t.frame;
                std::optional<Vec3> hit;
                f32 radius = 0.0f;
                for (usize k = 0; k < kRadius.size() && !hit; ++k) {
                    if (chain[k].y > level && chain[k + 1u].y <= level) {
                        hit = glm::mix(chain[k], chain[k + 1u], (chain[k].y - level) / (chain[k].y - chain[k + 1u].y));
                        radius = kRadius[k] * size;
                    }
                }
                const Vec3 foot = chain[2];
                if (hit && known) {
                    // Sideways: the cut itself; up and down: the foot under it.
                    const Vec3 to(hit->x, foot.y, hit->z);
                    const Vec3 from = leg.wet ? Vec3(leg.cut.x, leg.foot.y, leg.cut.z) : to - (foot - leg.foot);
                    add_contact(out, from, to, radius, !leg.wet, dt, id ^ (static_cast<u64>(i + 1u) << 56u)); // each leg on its own
                }
                leg = {.foot = foot, .cut = hit.value_or(foot), .wet = hit.has_value(), .frame = t.frame};
            }
        }
    }
#endif
    std::erase_if(t.solids, [&](const auto& s) { return s.second.frame != t.frame; });
    std::erase_if(t.legs, [&](const auto& l) { return l.second.empty() || l.second.front().frame != t.frame; });
}

} // namespace yr::runtime
