// Interactive water ripples (shaders/pbr/water_ripple.slang): contacts of moving bodies drive a small
// camera-following height grid in fixed compute steps. Runs once per frame before deferred lighting
// (its bed light) and the water pass (its height and slope); nothing is dispatched once it is calm.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yr::render {

namespace {

constexpr f32 kWaveSpeed = 1.4f;       ///< m/s, about the speed of 0.5-1 m gravity ripples
constexpr f32 kQuietDecays = 7.0f;     ///< calm (stops computing) after this many decay times
constexpr f32 kMaxFrameSeconds = 0.25f; ///< longer frames drop the rest instead of piling up steps
constexpr f32 kPushSeconds = 0.12f;    ///< bow wave: height per m/s of horizontal speed (before spreading);
                                       ///< wading at 1.2 m/s peaks at about 5 cm (v^2 / 2g = 7 cm)
constexpr f32 kLiftSeconds = 0.10f;    ///< same for vertical speed
constexpr f32 kImpactShare = 0.50f;    ///< share of the entry speed given to the water surface
constexpr f32 kMaxContactSpeed = 3.0f; ///< m/s used for the forces

[[nodiscard]] f32 positive_or(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

struct RippleSetup {
    u32 side = 0;
    f32 cell = 0.0f;
    f32 rate_hz = 0.0f;
    f32 decay_s = 0.0f;
};

[[nodiscard]] RippleSetup ripple_setup(const PbrWaterData& w) noexcept {
    RippleSetup s;
    s.side = std::clamp(w.ripple_resolution, 64u, 1024u) / 8u * 8u;
    s.cell = positive_or(w.ripple_area_m, 1.0f, 128.0f, 16.0f) / static_cast<f32>(s.side);
    // The 9-point stencil is stable up to (c dt / cell)^2 = 0.75: the rate is the lowest multiple of
    // 60 Hz that stays at or under 0.5.
    s.rate_hz = 60.0f * std::ceil(kWaveSpeed / (s.cell * 60.0f * std::sqrt(0.5f)));
    s.decay_s = positive_or(w.ripple_decay_s, 0.1f, 30.0f, 2.5f);
    return s;
}

} // namespace

const PbrWaterData* PbrPipeline::Impl::ripple_body() const noexcept {
    const u32 i = water.ripple.frame.body;
    if (i == 0u) return water.data.has_value() ? &*water.data : nullptr;
    return i - 1u < water.extra.size() ? &water.extra[i - 1u] : nullptr;
}

Result<void> PbrPipeline::Impl::init_water_ripple(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                                  const std::filesystem::path& shader_dir) {
    using K = rhi::BindingKind;
    const rhi::ResourceBindingDesc cb{.binding = 0, .kind = K::ConstantBuffer};
    const auto srv = [](u32 b) { return rhi::ResourceBindingDesc{.binding = b, .is_texture = true, .kind = K::TextureSrv}; };
    const auto uav = [](u32 b) { return rhi::ResourceBindingDesc{.binding = b, .is_texture = true, .kind = K::TextureUav}; };
    const std::array<const char*, 4> entries{"cs_step", "cs_resolve", "cs_light_x", "cs_light_z"};
    const std::array<std::vector<rhi::ResourceBindingDesc>, 4> bindings{{
        {cb, srv(1), uav(3)}, {cb, srv(1), uav(4)}, {cb, srv(1), uav(4), uav(5)}, {cb, srv(1), srv(2), uav(4)}}};
    auto& r = water.ripple;
    for (usize i = 0; i < entries.size(); ++i) {
        auto cs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "water_ripple.slang", entries[i],
                                                 rhi::ShaderStage::Compute, entries[i], desc.reversed_z);
        if (!cs) return std::unexpected(cs.error());
        r.cs[i] = *cs;
        auto pso = device.create_compute_pipeline(
            {.compute_shader = r.cs[i], .bindings = bindings[i], .debug_name = entries[i]});
        if (!pso) return std::unexpected(pso.error());
        r.pso[i] = *pso;
    }
    return {};
}

void PbrPipeline::Impl::destroy_water_ripple(rhi::IRhiDevice& device) {
    auto& r = water.ripple;
    for (auto& p : r.pso) {
        if (p.is_valid()) device.destroy_compute_pipeline(p);
    }
    for (auto& s : r.cs) {
        if (s.is_valid()) device.destroy_shader(s);
    }
    for (rhi::TextureHandle* t : {&r.state[0], &r.state[1], &r.field, &r.sums[0], &r.sums[1], &r.light}) {
        if (t->is_valid()) device.destroy_texture(*t);
    }
    r = {};
}

Result<void> PbrPipeline::Impl::update_water_ripple(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                    const PbrCameraData& camera, const PbrLightData& lights) {
    auto& r = water.ripple;
    if (!r.pending) return {};
    r.pending = false;
    r.last_steps = 0;
    const PbrWaterData* body = ripple_body();
    update_water_splash(device, body, positive_or(r.frame.dt, 0.0f, kMaxFrameSeconds, 0.0f));
    if (body == nullptr || !water_body_drawable(*body) || !(positive_or(body->ripple_strength, 0.0f, 10.0f, 0.0f) > 0.0f)) {
        r.active = false;
        return {};
    }
    const PbrWaterData& w = *body;
    const f32 strength = positive_or(w.ripple_strength, 0.0f, 10.0f, 0.0f);
    const RippleSetup s = ripple_setup(w);

    if (r.side != s.side) {
        // First use, or a live edit of the resolution (then the old textures may still be in flight).
        for (rhi::TextureHandle* t : {&r.state[0], &r.state[1], &r.field, &r.sums[0], &r.sums[1], &r.light}) {
            if (t->is_valid()) retired_scene_copies.push_back({*t, device.completed_submission_count() + 2u});
            *t = {};
        }
        r.side = 0;
        r.active = false;
        for (auto [t, format, name] : {std::tuple{&r.state[0], rhi::Format::RG32_FLOAT, "pbr_water_ripple_state0"},
                                       std::tuple{&r.state[1], rhi::Format::RG32_FLOAT, "pbr_water_ripple_state1"},
                                       std::tuple{&r.field, rhi::Format::RGBA16_FLOAT, "pbr_water_ripple_field"},
                                       std::tuple{&r.sums[0], rhi::Format::RGBA16_FLOAT, "pbr_water_ripple_sums0"},
                                       std::tuple{&r.sums[1], rhi::Format::RGBA16_FLOAT, "pbr_water_ripple_sums1"},
                                       std::tuple{&r.light, rhi::Format::RGBA16_FLOAT, "pbr_water_ripple_light"}}) {
            auto tex = device.create_texture({.width = s.side, .height = s.side, .format = format, .uav = true, .debug_name = name});
            if (!tex) return std::unexpected(tex.error());
            *t = *tex;
        }
        r.side = s.side;
    }
    if (r.cell != s.cell || r.level != w.sea_level_y || r.stepped_body != r.frame.body) r.active = false; // another surface
    r.cell = s.cell;
    r.level = w.sea_level_y;
    r.stepped_body = r.frame.body;

    // The grid sits a little ahead of the camera, on whole cells of the world.
    const Mat4 view = pbr_detail::mat4_from_array(camera.view);
    const f32 area = s.cell * static_cast<f32>(s.side);
    const Vec2 focus = Vec2(camera.position[0], camera.position[2]) - Vec2(view[0][2], view[2][2]) * (0.3f * area);
    if (!std::isfinite(focus.x) || !std::isfinite(focus.y)) return {};
    const std::array<i64, 2> corner{static_cast<i64>(std::floor((focus.x - 0.5f * area) / s.cell)),
                                    static_cast<i64>(std::floor((focus.y - 0.5f * area) / s.cell))};
    const auto world = [&](i64 c) { return static_cast<f32>(static_cast<f64>(c) * static_cast<f64>(s.cell)); };

    // Contacts on the grid, nearest to its middle first when there are too many.
    const f32 dt = positive_or(r.frame.dt, 0.0f, kMaxFrameSeconds, 0.0f);
    std::vector<WaterRippleContact>& contacts = r.frame.contacts;
    const Vec2 middle(world(corner[0]) + 0.5f * area, world(corner[1]) + 0.5f * area);
    const auto off_middle = [&](const WaterRippleContact& c) {
        return std::max(std::abs(c.to[0] - middle.x), std::abs(c.to[2] - middle.y));
    };
    std::erase_if(contacts, [&](const WaterRippleContact& c) {
        const f32 sum = c.from[0] + c.from[1] + c.from[2] + c.to[0] + c.to[1] + c.to[2] + c.radius + c.impact_mps;
        return !std::isfinite(sum) || off_middle(c) > 0.5f * area;
    });
    if (contacts.size() > pbr_detail::kMaxRippleContacts) {
        std::ranges::stable_sort(contacts, {}, off_middle);
        contacts.resize(pbr_detail::kMaxRippleContacts);
    }

    if (!contacts.empty() && dt > 0.0f) {
        if (!r.active) { // wakes up from still water
            r.active = true;
            r.reset = true;
            r.ready = false;
            r.step_debt = 0.0f;
        }
        r.quiet_s = 0.0f;
    } else {
        r.quiet_s += dt;
    }
    if (r.active && r.quiet_s > kQuietDecays * s.decay_s) r.active = false;
    if (!r.active) return {};

    r.step_debt += dt * s.rate_hz;
    const u32 steps = static_cast<u32>(std::max(r.step_debt + 1e-3f, 0.0f));
    r.step_debt -= static_cast<f32>(steps);
    if (steps == 0u) return {}; // the last field still holds (it is anchored in the world)

    Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    sun_ray = std::isfinite(sun_len) && sun_len > 1e-5f ? sun_ray / sun_len : Vec3(0.0f, -1.0f, 0.0f);
    const bool light = sun_ray.y < -0.02f && positive_or(w.ripple_caustics, 0.0f, 4.0f, 0.0f) > 0.0f;

    const f32 step_s = 1.0f / s.rate_hz;
    const auto region = pbr_detail::water_region(w);
    pbr_detail::WaterRippleConstantsGpu c{
        .shift_count = {static_cast<i32>(std::clamp<i64>(corner[0] - r.corner[0], -65536, 65536)),
                        static_cast<i32>(std::clamp<i64>(corner[1] - r.corner[1], -65536, 65536)),
                        static_cast<i32>(contacts.size()), r.reset ? 1 : 0},
        .grid = {world(corner[0]), world(corner[1]), s.cell, static_cast<f32>(s.side)},
        // Together the two keeps shrink a free wave by exp(-t / decay) and let any net volume drain.
        .sim = {(kWaveSpeed / s.cell) * (kWaveSpeed / s.cell), step_s, std::exp(-1.5f * step_s / s.decay_s),
                std::exp(-0.5f * step_s / s.decay_s)},
        .look = {std::clamp(kQuietDecays - r.quiet_s / s.decay_s, 0.0f, 1.0f),
                 positive_or(w.ripple_caustics_depth_m, 0.05f, 20.0f, 1.0f), 0.0f, 0.0f},
        .sun_ray = {sun_ray.x, sun_ray.y, sun_ray.z, 0.0f},
        .rect = region[0],
        .disc = region[1],
    };
    r.corner = corner;
    r.reset = false;

    const u32 groups = s.side / 8u;
    const auto bind_constants = [&]() -> Result<void> {
        auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
        if (!cb) return std::unexpected(cb.error());
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        return {};
    };
    for (u32 i = 0; i < steps; ++i) {
        const f32 t = static_cast<f32>(i + 1u) / static_cast<f32>(steps);
        for (usize k = 0; k < contacts.size(); ++k) {
            const WaterRippleContact& q = contacts[k];
            const Vec3 from(q.from[0], q.from[1], q.from[2]);
            const Vec3 to(q.to[0], q.to[1], q.to[2]);
            Vec3 v = (to - from) / dt;
            const f32 speed = glm::length(v);
            if (speed > kMaxContactSpeed) v *= kMaxContactSpeed / speed;
            const Vec3 p = from + (to - from) * t;
            // The kernel (3 cells or more, or it would alias) peaks near the body's waterline.
            const f32 radius = std::max(1.3f * q.radius, 3.0f * s.cell);
            const f32 spread = strength * (kWaveSpeed / radius) * (kWaveSpeed / radius);
            c.contacts[2u * k] = {p.x, p.z, radius,
                                  i == 0u ? -strength * kImpactShare * std::clamp(q.impact_mps, 0.0f, 8.0f) : 0.0f};
            c.contacts[2u * k + 1u] = {v.x * kPushSeconds * spread, v.z * kPushSeconds * spread, v.y * kLiftSeconds * spread, 0.0f};
        }
        cmd_list.set_compute_pipeline(r.pso[0]);
        if (auto b = bind_constants(); !b) return b;
        cmd_list.set_texture(0, 1, r.state[r.current]);
        cmd_list.set_storage_texture(0, 3, r.state[r.current ^ 1u]);
        cmd_list.dispatch(groups, groups, 1u, "pbr_water_ripple_step");
        r.current ^= 1u;
        c.shift_count[0] = c.shift_count[1] = c.shift_count[3] = 0; // later steps read the moved grid
    }
    cmd_list.set_compute_pipeline(r.pso[1]);
    if (auto b = bind_constants(); !b) return b;
    cmd_list.set_texture(0, 1, r.state[r.current]);
    cmd_list.set_storage_texture(0, 4, r.field);
    cmd_list.dispatch(groups, groups, 1u, "pbr_water_ripple_resolve");
    r.light_ready = light;
    if (light) {
        cmd_list.set_compute_pipeline(r.pso[2]);
        if (auto b = bind_constants(); !b) return b;
        cmd_list.set_texture(0, 1, r.field);
        cmd_list.set_storage_texture(0, 4, r.sums[0]);
        cmd_list.set_storage_texture(0, 5, r.sums[1]);
        cmd_list.dispatch(groups, groups, 1u, "pbr_water_ripple_light_x");
        cmd_list.set_compute_pipeline(r.pso[3]);
        if (auto b = bind_constants(); !b) return b;
        cmd_list.set_texture(0, 1, r.sums[0]);
        cmd_list.set_texture(0, 2, r.sums[1]);
        cmd_list.set_storage_texture(0, 4, r.light);
        cmd_list.dispatch(groups, groups, 1u, "pbr_water_ripple_light_z");
        // Metres the flat-water refracted sun moves sideways per metre of depth.
        const Vec3 ray = glm::refract(sun_ray, Vec3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
        r.slant = Vec2(ray.x, ray.z) / std::max(-ray.y, 0.1f);
    }
    r.ready = true;
    r.last_steps = steps;
    r.total_steps += steps;
    return {};
}

void PbrPipeline::set_water_ripples(PbrWaterRippleFrame frame) {
    impl_->water.ripple.frame = std::move(frame);
    impl_->water.ripple.pending = true;
}

PbrWaterRippleInfo PbrPipeline::water_ripple_info() const noexcept {
    if (!impl_) return {};
    const auto& r = impl_->water.ripple;
    return {.active = r.active && r.ready,
            .last_steps = r.last_steps,
            .total_steps = r.total_steps,
            .field = r.field,
            .light = r.light,
            .origin_xz = {static_cast<f32>(static_cast<f64>(r.corner[0]) * r.cell),
                          static_cast<f32>(static_cast<f64>(r.corner[1]) * r.cell)},
            .cell_m = r.cell,
            .resolution = r.side};
}

} // namespace yr::render
