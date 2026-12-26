// Phase I-4 per-frame side of the shader effects: packs ecs::SurfaceFx for the PBR passes, ecs::ScreenFx,
// shockwaves and transitions for the screen pass, and advances their clocks. See runtime_fx.hpp.
#include "runtime_fx.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/world_stream/transition.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/gtc/type_ptr.hpp>

namespace yr::runtime {

namespace {

constexpr f32 kMaxRingShift = 0.09f; ///< screen heights at strength 1
constexpr f32 kCharacterCenterM = 0.9f;

[[nodiscard]] u32 index_of(std::string_view v, std::initializer_list<std::string_view> names) {
    const auto it = std::ranges::find(names, v);
    return it == names.end() ? 0u : static_cast<u32>(it - names.begin());
}

[[nodiscard]] f32 smooth(f32 t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// Rotation and position of an entity without its scale: noise sizes stay in metres.
[[nodiscard]] Mat4 rigid_inverse(const Mat4& m) {
    Mat4 r(1.0f);
    for (int c = 0; c < 3; ++c) {
        const Vec3 axis(m[c]);
        const f32 len = glm::length(axis);
        r[c] = Vec4(len > 1e-8f ? axis / len : Vec3(c == 0, c == 1, c == 2), 0.0f);
    }
    // A mirrored entity keeps an invertible (left-handed) frame.
    r[3] = Vec4(Vec3(m[3]), 1.0f);
    return glm::inverse(r);
}

struct Range {
    f32 lo = 0.0f;
    f32 hi = 1.0f;
};

/// Values a sweep / radial mask takes over a box, so progress 0..1 always spans the whole object.
[[nodiscard]] Range mask_range(const std::array<f32, 6>& b, const ecs::DissolveFx& d, const Vec3& axis) {
    if (d.mask == "sweep") {
        Range r{.lo = 1e30f, .hi = -1e30f};
        for (int c = 0; c < 8; ++c) {
            const f32 v = glm::dot(Vec3(b[(c & 1) ? 3 : 0], b[(c & 2) ? 4 : 1], b[(c & 4) ? 5 : 2]), axis);
            r.lo = (std::min)(r.lo, v);
            r.hi = (std::max)(r.hi, v);
        }
        return r;
    }
    const Vec3 lo(b[0], b[1], b[2]);
    const Vec3 hi(b[3], b[4], b[5]);
    const Vec3 far = glm::max(glm::abs(lo - axis), glm::abs(hi - axis));
    // An origin inside the object: the surface starts at the nearest side, not at distance 0.
    const Vec3 side = glm::min(axis - lo, hi - axis);
    const f32 inside = (std::max)((std::min)({side.x, side.y, side.z}), 0.0f);
    return {.lo = (std::max)(inside, glm::length(axis - glm::clamp(axis, lo, hi))), .hi = glm::length(far)};
}

[[nodiscard]] std::array<f32, 6> grown_box(const std::array<f32, 6>& local, const Mat4& m) {
    Vec3 lo(1e30f);
    Vec3 hi(-1e30f);
    for (int c = 0; c < 8; ++c) {
        const Vec3 p(m * Vec4(local[(c & 1) ? 3 : 0], local[(c & 2) ? 4 : 1], local[(c & 4) ? 5 : 2], 1.0f));
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    return {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z};
}

[[nodiscard]] render::FluidTextureDesc fluid_desc(const std::string& source, f32 viscosity, u32 resolution, u32 seed) {
    return {.source = source, .viscosity = viscosity, .resolution = resolution, .seed = seed};
}

} // namespace

void EngineRuntime::Impl::FxRuntimeDeleter::operator()(FxRuntime* p) const noexcept { delete p; }

EngineRuntime::Impl::FxRuntime& EngineRuntime::Impl::ensure_fx() {
    if (!fx_rt) fx_rt.reset(new FxRuntime());
    return *fx_rt;
}

EngineRuntime::Impl::FxRuntime::Phase& EngineRuntime::Impl::FxRuntime::advance_phase(u64 key, f32 fps, f32 speed,
                                                                                      const std::array<f32, 2>& scroll_per_s) {
    const auto [it, fresh] = phases.try_emplace(key);
    Phase& p = it->second;
    const f64 dt = fresh ? clock_s : clock_s - p.clock_s;
    p.clock_s = clock_s;
    p.frame = static_cast<f32>(std::fmod(static_cast<f64>(p.frame) + dt * fps * speed, f64{render::kFluidTextureFrames}));
    for (usize i = 0; i < 2; ++i) {
        const f64 s = static_cast<f64>(p.scroll[i]) + dt * scroll_per_s[i];
        p.scroll[i] = static_cast<f32>(s - std::floor(s)); // the texture repeats
    }
    return p;
}

void EngineRuntime::Impl::advance_fx(f32 sim_dt, f32 real_dt) {
    if (!fx_rt) return;
    FxRuntime& fx = *fx_rt;
    fx.clock_s += real_dt;
    for (FxShockwave& w : fx.waves) w.age_s += real_dt;
    std::erase_if(fx.waves, [](const FxShockwave& w) { return !w.progress && w.age_s >= w.duration_s; });
    for (FxRuntime::Tween& t : fx.tweens) {
        t.elapsed_s += t.entity.empty() ? real_dt : sim_dt; // objects follow the game clock
        const f32 k = t.duration_s > 0.0f ? smooth(t.elapsed_s / t.duration_s) : 1.0f;
        const f32 value = t.from + (t.to - t.from) * k;
        if (t.entity.empty()) {
            world.raw().each([&](ecs::ScreenFx& s) { s.reveal.progress = value; });
        } else if (const u64 id = detail::find_scene_entity<ecs::SurfaceFx>(world, t.entity); id != 0) {
            flecs::entity(world.raw(), id).get_mut<ecs::SurfaceFx>().dissolve.progress = value;
        } else {
            t.elapsed_s = t.duration_s; // the entity is gone
        }
    }
    std::erase_if(fx.tweens, [](const FxRuntime::Tween& t) { return t.elapsed_s >= t.duration_s; });
    fx.charge += (fx.hold - fx.charge) * (1.0f - std::exp(-real_dt * 14.0f));
    if (fx.hold <= 0.0f && fx.charge < 1.0e-3f) fx.charge = 0.0f;
    if (auto& t = fx.transition; t.active && !t.waiting) {
        t.progress = t.held ? *t.held : t.progress + real_dt / (std::max)(t.look.duration_s, 0.01f);
        if (!t.held && t.progress >= 1.0f) t = {};
    }
}

std::optional<ecs::ScreenFx> EngineRuntime::Impl::screen_fx() {
    std::optional<ecs::ScreenFx> found;
    world.raw().each([&](const ecs::ScreenFx& s) {
        if (!found) found = s;
    });
    return found;
}

Result<void> EngineRuntime::Impl::fx_snapshot(bool may_render) {
    if (!device) return make_error(ErrorCode::RhiError, "Screen effects need a GPU device.");
    rhi::TextureHandle lit = resolve_aov_texture("lit");
    if (!lit.is_valid()) { // nothing was rendered yet (or the render size just changed)
        if (!may_render) return make_error(ErrorCode::NotFound, "No rendered image to freeze yet.");
        if (auto r = render_frame_internal({}); !r) return std::unexpected(r.error());
        lit = resolve_aov_texture("lit");
    }
    auto cmd = device->create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    if (auto r = ensure_fx().scene_pass.capture_snapshot(*device, **cmd, lit); !r) return r;
    (*cmd)->end();
    return device->submit_async(**cmd);
}

Result<void> EngineRuntime::Impl::start_fx_transition(const ecs::FxTransition& look, std::string source, bool may_render) {
    if (auto r = fx_snapshot(may_render); !r) return r;
    ensure_fx().transition = {.active = true, .look = look, .source = std::move(source)};
    return {};
}

/// A scene transition (world.transition, flow UI, scripts) seen with ScreenFx.transition enabled in the
/// old or the new level: its last frame is frozen before the first frame of the new level and dissolves
/// once that level is warm.
void EngineRuntime::Impl::follow_scene_transition(const std::optional<ecs::ScreenFx>& settings) {
    using Phase = world_stream::TransitionPhase;
    const world_stream::TransitionStatus st = scene_transition_status();
    if (st.id == 0) return;
    if (st.phase == Phase::Loading || st.phase == Phase::Covering) {
        // The old level is still live: remember its look, the component leaves with it.
        if (settings && settings->transition.enabled) {
            FxRuntime& fx = ensure_fx();
            fx.transition.scene_id = st.id;
            fx.transition.look = settings->transition;
        }
        return;
    }
    if (!fx_rt) {
        if (!settings || !settings->transition.enabled) return;
    }
    FxRuntime& fx = ensure_fx();
    if (fx.seen_scene_id != st.id && st.phase != Phase::Failed && st.phase != Phase::Cancelled) {
        fx.seen_scene_id = st.id;
        const bool remembered = fx.transition.scene_id == st.id;
        if (!remembered && !(settings && settings->transition.enabled)) return;
        const ecs::FxTransition look = remembered ? fx.transition.look : settings->transition;
        if (auto r = start_fx_transition(look, "scene", false); !r) {
            log_warn("Transition effect skipped: " + r.error().message);
            fx.transition = {};
            return;
        }
        fx.transition.scene_id = st.id;
        fx.transition.waiting = true;
    }
    if (fx.transition.waiting && fx.transition.scene_id == st.id && (st.phase == Phase::Revealing || !st.active)) {
        fx.transition.waiting = false;
    }
}

Result<void> EngineRuntime::Impl::begin_fx_frame(const Mat4& view_proj, f32 proj_y, f32 near_plane, f32 far_plane, bool wait) {
    const std::optional<ecs::ScreenFx> settings = screen_fx();
    follow_scene_transition(settings);
    if (!settings && !fx_rt) return {};
    if (settings && !fx_rt) {
        const bool used = settings->reveal.enabled || settings->distortion.enabled || settings->backdrop.enabled;
        if (!used) return {};
    }
    FxRuntime& fx = ensure_fx();
    fx.scene_frame = {};
    fx.ui_frame = {};
    fx.screen_fluid = {};
    render::ScreenFxFrame f{.near_plane = near_plane, .far_plane = far_plane};
    render::ScreenFxFrame ui = f;
    const ecs::ScreenFx s = settings.value_or(ecs::ScreenFx{});
    if (auto r = ecs::validate_screen_fx(s); !r) {
        if (fx.warned.insert(r.error().message).second) log_warn("ScreenFx ignored: " + r.error().message);
        return {};
    }
    const auto fill_reveal = [](render::ScreenFxFrame::Reveal& out, const ecs::RevealFx& r) {
        const ecs::FxThreshold t = ecs::fx_threshold(r.progress, r.edge_width);
        out = {.enabled = r.enabled && r.progress < 1.0f,
               .threshold = t.t,
               .band = t.band,
               .mask = index_of(r.mask, {"noise", "fluid", "sweep", "radial"}),
               .cover = index_of(r.cover, {"color", "snapshot", "fluid", "scan"}),
               .invert = r.invert,
               .cover_color = r.cover_color,
               .noise_scale = r.noise_scale,
               .noise_amount = r.noise_amount,
               .angle_deg = r.angle_deg,
               .center = r.center,
               .edge_color = r.edge_color,
               .edge_intensity = r.edge_intensity,
               .seed = r.seed};
    };
    fill_reveal(s.reveal.layer == "ui" ? ui.reveal : f.reveal, s.reveal);

    const ecs::DistortionFx& d = s.distortion;
    if (d.enabled && (d.strength > 0.0f || d.tint_amount > 0.0f)) {
        (d.layer == "all" ? ui : f).distortion = {
            .enabled = true,
            .kind = index_of(d.kind, {"heat", "underwater", "glass"}),
            .strength = d.strength,
            .scale = d.scale,
            .dispersion = d.dispersion,
            .time = static_cast<f32>(std::fmod(fx.clock_s * d.speed, 3600.0)),
            .rect = d.rect,
            .softness = d.softness,
            .tint = d.tint,
            .tint_amount = d.tint_amount};
    }

    if (fx.transition.active) {
        const ecs::FxTransition& look = fx.transition.look;
        const f32 p = std::clamp(fx.transition.progress, 0.0f, 1.0f);
        fill_reveal(f.reveal, {.enabled = true, .progress = p, .mask = look.mask, .cover = "snapshot",
                               .noise_amount = look.noise_amount, .center = look.center, .edge_width = look.edge_width,
                               .edge_color = look.edge_color, .edge_intensity = look.edge_intensity});
        f.lens_center = look.center;
        f.lens = look.refraction * std::sin(std::numbers::pi_v<f32> * p);
    }
    if (fx.charge > 0.0f) {
        f.lens_center = s.transition.center;
        f.charge = fx.charge * s.transition.refraction;
    }

    const auto uses_fluid = [](const render::ScreenFxFrame::Reveal& r) { return r.enabled && (r.mask == 1u || r.cover == 2u); };
    const ecs::FluidBackdropFx& b = s.backdrop;
    f.backdrop.enabled = b.enabled && b.opacity > 0.0f;
    if (f.backdrop.enabled || uses_fluid(f.reveal) || uses_fluid(ui.reveal)) {
        auto tex = fx.fluids.acquire(*device, fluid_desc(b.source, b.viscosity, b.resolution, b.seed), wait);
        if (!tex) return std::unexpected(tex.error());
        if (tex->texture.is_valid()) {
            fx.screen_fluid = tex->texture;
            const auto& phase = fx.advance_phase(0, tex->frames_per_second, b.speed, {0.0f, 0.0f});
            f.backdrop = {.enabled = f.backdrop.enabled,
                          .plume = b.source != "ink",
                          .opacity = b.opacity,
                          .tiling = b.tiling,
                          .softness = b.softness,
                          .frame = phase.frame,
                          .rect = b.rect,
                          .color_a = b.color_a,
                          .color_b = b.color_b};
        } else { // still baking: the image without it, a fluid mask runs as noise
            f.backdrop.enabled = false;
            if (f.reveal.mask == 1u) f.reveal.mask = 0u;
            if (ui.reveal.mask == 1u) ui.reveal.mask = 0u;
        }
        ui.backdrop = f.backdrop;
        ui.backdrop.enabled = false;
    }

    for (const FxShockwave& w : fx.waves) {
        if (f.ring_count >= render::kScreenFxMaxRings) break;
        const f32 p = std::clamp(w.progress ? *w.progress : w.age_s / (std::max)(w.duration_s, 0.01f), 0.0f, 1.0f);
        render::ScreenFxRing ring{.center = {w.center[0], w.center[1]}};
        f32 radius = w.radius;
        if (w.world) {
            const Vec4 clip = view_proj * Vec4(w.center[0], w.center[1], w.center[2], 1.0f);
            if (clip.w <= near_plane) continue; // behind the camera
            ring.center = {clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f};
            radius = (std::min)(w.radius * proj_y / (2.0f * clip.w), 4.0f);
        }
        const f32 grow = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p); // fast at first, like a blast
        const f32 fade = (1.0f - p) * (1.0f - p) * smooth(p * 12.0f);
        ring.radius = radius * grow;
        ring.width = (std::max)(radius * w.width, 0.01f);
        ring.strength = kMaxRingShift * w.strength * fade;
        ring.dispersion = w.dispersion;
        ring.glow = w.glow * fade;
        if (ring.strength > 0.0f || ring.glow > 0.0f) f.rings[f.ring_count++] = ring;
    }
    fx.scene_frame = f;
    fx.ui_frame = ui;
    return {};
}

Result<void> EngineRuntime::Impl::register_fx_pass(render::RenderGraph& graph) {
    if (!fx_rt || !fx_rt->scene_frame.active()) return {};
    const bool scan = fx_rt->scene_frame.reveal.enabled && fx_rt->scene_frame.reveal.cover == 3u;
    render::RdgPassDesc pass{.name = "screen_fx", .type = render::RdgPassType::Graphics, .reads = {"final_ldr"},
                             .writes = {"final_ldr"}};
    if (scan) pass.reads.insert(pass.reads.end(), {"depth", "gbuffer_normal"});
    return graph.add_pass(pass, [this, scan](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
        FxRuntime& fx = *fx_rt;
        const render::ScreenFxInputs in{.target = ctx.texture("final_ldr"),
                                        .depth = scan ? ctx.texture("depth") : rhi::TextureHandle{},
                                        .normal = scan ? ctx.texture("gbuffer_normal") : rhi::TextureHandle{},
                                        .fluid = fx.screen_fluid};
        return fx.scene_pass.record(*ctx.device, cmd, fx.scene_frame, in, true);
    });
}

SurfaceFxDraw EngineRuntime::Impl::surface_fx_for(flecs::entity e, const Mat4& entity_world, const std::array<f32, 6>& local_box,
                                                  const Vec3& camera, bool wait) {
    const ecs::SurfaceFx* s = e.try_get<ecs::SurfaceFx>();
    const ecs::CameraFade* fade = e.try_get<ecs::CameraFade>();
    // Phase K: a character too close to the camera is dithered out. Its own effect, if any, goes first.
    if (fade != nullptr && fade->amount > 0.0f && (s == nullptr || !(s->dissolve.enabled || s->fluid.enabled || s->see_through.enabled))) {
        auto surface = std::make_shared<render::PbrSurfaceFx>();
        auto& c = surface->constants;
        c.mask = {fade->amount >= 1.0f ? 2.0f : fade->amount, 1.0e-4f, 5.0f, 2.0f}; // kind 5: screen-space dither
        c.edge = {0.0f, 0.0f, 0.0f, 1.0f};
        surface->cuts_shadow = false; // the shadow stays: the player still sees where the character stands
        SurfaceFxDraw out;
        out.surface = std::move(surface);
        return out;
    }
    if (s == nullptr || !(s->dissolve.enabled || s->fluid.enabled || s->see_through.enabled)) return {};
    if (auto r = ecs::validate_surface_fx(*s); !r) {
        if (ensure_fx().warned.insert(std::string(e.name().c_str()) + r.error().message).second) {
            log_warn("SurfaceFx of '" + std::string(e.name().c_str()) + "' ignored: " + r.error().message);
        }
        return {};
    }
    const ecs::DissolveFx& d = s->dissolve;
    const ecs::FluidSurfaceFx& f = s->fluid;
    const bool cutaway = d.enabled && d.mask == "cutaway";
    const bool dissolving = d.enabled && d.progress > 0.0f;
    if (!dissolving && !f.enabled && !s->see_through.enabled) return {};
    FxRuntime& fx = ensure_fx();
    auto surface = std::make_shared<render::PbrSurfaceFx>();
    auto& c = surface->constants;
    const Mat4 inverse = rigid_inverse(entity_world);
    std::copy_n(glm::value_ptr(inverse), 16, c.object_from_world.begin());

    // Fluid layer; the "fluid" mask reads the same texture even with the layer off.
    const bool fluid_mask = dissolving && d.mask == "fluid";
    if (f.enabled || fluid_mask) {
        auto tex = fx.fluids.acquire(*device, fluid_desc(f.source, f.viscosity, f.resolution, f.seed), wait);
        if (!tex) {
            fx.last_error = tex.error().message;
        } else if (tex->texture.is_valid()) {
            const auto& phase = fx.advance_phase(e.id(), tex->frames_per_second, f.speed, f.scroll);
            surface->fluid = tex->texture;
            c.fluid = {phase.frame, f.intensity, f.enabled ? f.opacity : 0.0f, f.fresnel};
            c.fluid_uv = {f.tiling[0], f.tiling[1], phase.scroll[0], phase.scroll[1]};
            c.fluid_mode = {1.0f, static_cast<f32>(index_of(f.space, {"uv", "object", "world"})), f.source == "ink" ? 0.0f : 1.0f, 0.0f};
        }
    }
    c.color_a = {f.color_a[0], f.color_a[1], f.color_a[2], d.stealth};
    c.color_b = {f.color_b[0], f.color_b[1], f.color_b[2], d.stealth_refraction};

    SurfaceFxDraw out;
    if (dissolving) {
        const u32 space = index_of(d.space, {"uv", "object", "world"});
        u32 kind = index_of(d.mask, {"noise", "fluid", "sweep", "radial", "cutaway"});
        if (kind == 1u && !surface->fluid.is_valid()) kind = 0u; // the bake is still running
        const ecs::FxThreshold t = ecs::fx_threshold(d.progress, d.edge_width);
        c.mask = {t.t, t.band, static_cast<f32>(kind), static_cast<f32>(space)};
        c.noise = {1.0f / d.noise_scale_m, d.noise_amount, d.invert ? 1.0f : 0.0f, static_cast<f32>(d.seed % 65536u)};
        c.eye = {camera.x, camera.y, camera.z, 1.0f};
        c.edge = {d.edge_color[0] * d.edge_intensity, d.edge_color[1] * d.edge_intensity, d.edge_color[2] * d.edge_intensity, 1.0f};
        if (cutaway) {
            Vec3 target(0.0f);
            f32 radius = 0.0f; // no target: no hole
            if (const u64 id = d.target.empty() ? 0u : detail::find_scene_entity<ecs::Transform>(world, d.target); id != 0) {
                const flecs::entity te(world.raw(), id);
                target = Vec3(ecs::world_matrix(te, te.get<ecs::Transform>())[3]);
                if (te.has<ecs::SkinnedCharacter>()) target.y += kCharacterCenterM; // feet -> body
                radius = d.radius_m * d.progress;
            }
            c.axis = {target.x, target.y, target.z, radius};
            c.mask[0] = 1.0f; // inside the radius is gone, the band outside it glows
        } else if (kind >= 2u) {
            const std::array<f32, 6> unit_uv{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f};
            const std::array<f32, 6> box = space == 0u ? unit_uv
                                                       : grown_box(local_box, space == 1u ? inverse * entity_world : entity_world);
            Vec3 axis = kind == 2u ? Vec3(d.direction[0], d.direction[1], d.direction[2]) : Vec3(d.origin[0], d.origin[1], d.origin[2]);
            if (kind == 2u) axis = glm::length(axis) > 1e-6f ? glm::normalize(axis) : Vec3(0.0f, 1.0f, 0.0f);
            const Range range = mask_range(box, d, axis);
            c.axis = {axis.x, axis.y, axis.z, range.lo};
            c.eye[3] = 1.0f / (std::max)(range.hi - range.lo, 1e-4f);
        }
        surface->cuts_shadow = d.cut_shadow && !cutaway;
        if (d.progress >= 1.0f && !cutaway) {
            c.mask[0] = 1.0e4f; // nothing survives; the draw itself is only needed for a kept shadow
            out.hidden = d.cut_shadow;
        }
        if (d.stealth > 0.0f) {
            auto cloak = std::make_shared<render::PbrSurfaceFx>(*surface);
            cloak->constants.mode[0] = static_cast<u32>(render::PbrSurfaceFx::Mode::Cloak);
            out.cloak = std::move(cloak);
        }
    }
    if (s->see_through.enabled && s->see_through.opacity > 0.0f && !out.hidden) {
        const ecs::SeeThroughFx& x = s->see_through;
        auto see = std::make_shared<render::PbrSurfaceFx>(*surface);
        see->constants.mode[0] = static_cast<u32>(render::PbrSurfaceFx::Mode::SeeThrough);
        see->constants.see = {x.color[0] * x.intensity, x.color[1] * x.intensity, x.color[2] * x.intensity, x.opacity};
        see->constants.see_window = {x.center[0], x.center[1], x.radius,
                                     static_cast<f32>(render_width) / static_cast<f32>((std::max)(render_height, 1u))};
        out.see_through = std::move(see);
    }
    if (dissolving || (f.enabled && surface->fluid.is_valid())) out.surface = std::move(surface);
    return out;
}

void EngineRuntime::Impl::release_fx() {
    if (!fx_rt) return;
    if (device) {
        fx_rt->fluids.destroy(*device);
        fx_rt->scene_pass.destroy(*device);
        fx_rt->ui_pass.destroy(*device);
    }
    fx_rt.reset();
}

// ---------------------------------------------------------------- public API

std::string EngineRuntime::fx_hold_action() const {
    if (!impl_) return {};
    const auto s = impl_->screen_fx();
    return s && s->transition.enabled ? s->transition.hold_action : std::string{};
}

void EngineRuntime::set_fx_hold(f32 progress) {
    if (!impl_ || !std::isfinite(progress)) return;
    progress = std::clamp(progress, 0.0f, 1.0f);
    if (!impl_->fx_rt && progress <= 0.0f) return;
    Impl::FxRuntime& fx = impl_->ensure_fx();
    if (progress <= 0.0f) fx.hold_fired = false;
    if (progress >= 1.0f && !fx.hold_fired) {
        fx.hold_fired = true;
        const ecs::FxTransition look = impl_->screen_fx().value_or(ecs::ScreenFx{}).transition;
        fx.charge = 0.0f;
        fx.waves.push_back({.center = {look.center[0], look.center[1], 0.0f}, .strength = look.refraction, .radius = 1.2f,
                            .duration_s = (std::min)(look.duration_s, 1.0f)});
    }
    fx.hold = fx.hold_fired ? 0.0f : progress;
}

bool EngineRuntime::ui_fx_active() const noexcept {
    return impl_ && impl_->fx_rt && impl_->device && impl_->fx_rt->ui_frame.active();
}

Result<void> EngineRuntime::draw_ui_layer(rhi::TextureHandle target, bool has_ui, const std::function<Result<void>()>& draw_ui) {
    if (!ui_fx_active()) return draw_ui();
    Impl::FxRuntime& fx = *impl_->fx_rt;
    rhi::IRhiDevice& device = *impl_->device;
    render::ScreenFxFrame frame = fx.ui_frame;
    frame.reveal.enabled = frame.reveal.enabled && has_ui;
    if (!frame.active()) return draw_ui();
    rhi::TextureHandle under{};
    if (frame.reveal.enabled) {
        auto cmd = device.create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        auto copy = fx.ui_pass.copy_under(device, **cmd, target);
        if (!copy) return std::unexpected(copy.error());
        under = *copy;
        (*cmd)->end();
        if (auto r = device.submit_async(**cmd); !r) return r;
    }
    if (auto r = draw_ui(); !r) return r;
    auto cmd = device.create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    if (auto r = fx.ui_pass.record(device, **cmd, frame, {.target = target, .under = under, .fluid = fx.screen_fluid}, true, "ui_fx"); !r) {
        return r;
    }
    (*cmd)->end();
    return device.submit_async(**cmd);
}

} // namespace yr::runtime
