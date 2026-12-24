// Phase H-b lens droplets (runtime side): advances ecs::LensState by the simulation step from the
// weather rain weight, the camera pitch and an overhead cover probe, hands it to the PostFX settings
// and serves the MCP tools camera.lens (switch, settings, state) and camera.splash (water / dust).
#include "runtime_internal.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/weather.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace yr::runtime {

namespace lens_detail {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};
constexpr f32 kCoverRange = 40.0f; ///< m above the camera that still counts as a roof
constexpr u32 kProbeEverySteps = 6; ///< cover rays at ~10 Hz

struct LensParams {
    std::optional<bool> enabled;
    std::optional<f32> amount;
    std::optional<f32> size;
    std::optional<f32> refraction;
    std::optional<f32> blur;
    std::optional<f32> highlight;
    std::optional<f32> trickle;
    std::optional<f32> evaporation_s;
    bool clear = false;
};

struct SplashParams {
    std::string kind = "water";
    f32 intensity = 1.0f;
    std::array<f32, 2> uv{0.5f, 0.75f};
    std::optional<bool> enable;
};

struct LensResponse {
    bool ok = true;
    bool enabled = false;
    f32 amount = 1.0f;
    f32 size = 1.0f;
    f32 refraction = 1.0f;
    f32 blur = 1.0f;
    f32 highlight = 1.0f;
    f32 trickle = 1.0f;
    f32 evaporation_s = 6.0f;
    /// State after the last simulation step (all 0 = the lens is clean and the pass does not run).
    f32 wet = 0.0f;
    f32 splash = 0.0f;
    f32 dust = 0.0f;
    f32 indoor = 0.0f;   ///< 0 open sky .. 1 covered
    f32 exposure = 0.0f; ///< share of the rain this camera pitch catches
    std::string note;
};

} // namespace lens_detail

ecs::PostProcessVolume EngineRuntime::Impl::lens_volume() {
    ecs::PostProcessVolume vol{};
    world.raw().each([&](const ecs::PostProcessVolume& v) { vol = v; }); // the last one, as the renderer
    return vol;
}

f32 EngineRuntime::Impl::lens_cover() const {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!physics_initialized || !lens_rt.camera_valid) return 0.0f;
    constexpr f32 s = 0.5736f; // 35 degrees off vertical: slanted rain still enters under an eave
    constexpr f32 c = 0.8192f;
    const std::array<Vec3, 5> dirs{Vec3(0.0f, 1.0f, 0.0f), Vec3(s, c, 0.0f), Vec3(-s, c, 0.0f), Vec3(0.0f, c, s),
                                   Vec3(0.0f, c, -s)};
    u32 covered = 0;
    for (const Vec3& d : dirs) {
        const auto hit = physics_world.raycast(lens_rt.camera_position, d, lens_detail::kCoverRange);
        if (!hit) continue;
        if (hit->distance > 0.01f) {
            ++covered;
            continue;
        }
        // The camera sits inside a solid body (its own character capsule): look past that body.
        covered += physics_world.raycast(lens_rt.camera_position, d, lens_detail::kCoverRange,
                                         {.include_triggers = false, .ignore_user_data = hit->user_data})
                       ? 1u
                       : 0u;
    }
    return static_cast<f32>(covered) / static_cast<f32>(dirs.size());
#else
    return 0.0f;
#endif
}

void EngineRuntime::Impl::advance_lens(f32 dt) {
    const ecs::PostProcessVolume vol = lens_volume();
    if (!vol.lens_droplets_enabled) {
        lens_rt = {};
        return;
    }
    const auto weather = ecs::active_weather(world.raw());
    const f32 rain = weather ? weather->rain : 0.0f;
    if (rain > 0.0f) {
        const bool first = lens_rt.probe_steps == 0;
        if (lens_rt.probe_steps++ % lens_detail::kProbeEverySteps == 0) lens_rt.cover = lens_cover();
        lens_rt.indoor = first ? lens_rt.cover
                               : lens_rt.indoor + (lens_rt.cover - lens_rt.indoor) * (1.0f - std::exp(-dt / 0.4f));
    }
    ecs::advance_lens(lens_rt.state, vol,
                      {.rain = rain, .forward_y = lens_rt.camera_forward.y, .indoor = lens_rt.indoor}, dt);
}

void EngineRuntime::Impl::update_lens_frame(render::PostFxSettings& settings, const Vec3& cam_pos, const Vec3& cam_fwd,
                                            const Mat4& view) {
    const ecs::PostProcessVolume& vol = settings.volume;
    if (!vol.lens_droplets_enabled) return;
    lens_rt.camera_position = cam_pos;
    lens_rt.camera_forward = cam_fwd;
    lens_rt.camera_valid = true;
    // World down in the lens plane; near-vertical cameras keep the last direction (nothing runs then).
    const Vec4 down = view * Vec4(0.0f, -1.0f, 0.0f, 0.0f);
    if (std::hypot(down.x, down.y) > 0.1f) lens_rt.gravity = {down.x, -down.y};
    const ecs::LensState& s = lens_rt.state;
    const f32 runners = std::clamp(vol.lens_droplets_trickle, 0.0f, 1.0f);
    settings.lens = {.enabled = true,
                     .wet = s.wet,
                     .splash = s.splash,
                     .dust = s.dust,
                     .life_s = s.life_s,
                     .flow = s.flow,
                     .trickle = runners * (std::max)(0.85f * s.wet, 0.9f * s.splash),
                     .size = vol.lens_droplets_size,
                     .refraction = vol.lens_droplets_refraction,
                     .blur = vol.lens_droplets_blur,
                     .highlight = vol.lens_droplets_highlight,
                     .gravity = lens_rt.gravity,
                     .splash_uv = s.splash_uv,
                     .splash_seed = s.splash_count,
                     .dust_seed = s.dust_count};
}

void EngineRuntime::Impl::set_lens_volume(const std::function<void(ecs::PostProcessVolume&)>& edit) {
    flecs::entity target;
    world.raw().each([&](flecs::entity e, const ecs::PostProcessVolume&) { target = e; });
    // A scene without a volume renders with the component defaults, so adding one changes nothing else.
    if (!target.is_valid()) target = world.raw().entity("LensDroplets");
    ecs::PostProcessVolume vol = target.has<ecs::PostProcessVolume>() ? target.get<ecs::PostProcessVolume>()
                                                                      : ecs::PostProcessVolume{};
    edit(vol);
    target.set<ecs::PostProcessVolume>(vol);
}

Result<std::string> EngineRuntime::Impl::camera_lens_json(std::string_view params) {
    lens_detail::LensParams p;
    if (!params.empty() && glz::read<lens_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse camera.lens parameters.");
    }
    struct Field {
        const std::optional<f32>& value;
        f32 ecs::PostProcessVolume::*member;
        f32 lo;
        f32 hi;
        const char* name;
    };
    using V = ecs::PostProcessVolume;
    const Field fields[] = {{p.amount, &V::lens_droplets_amount, 0.0f, 2.0f, "amount"},
                            {p.size, &V::lens_droplets_size, 0.25f, 4.0f, "size"},
                            {p.refraction, &V::lens_droplets_refraction, 0.0f, 3.0f, "refraction"},
                            {p.blur, &V::lens_droplets_blur, 0.0f, 4.0f, "blur"},
                            {p.highlight, &V::lens_droplets_highlight, 0.0f, 4.0f, "highlight"},
                            {p.trickle, &V::lens_droplets_trickle, 0.0f, 4.0f, "trickle"},
                            {p.evaporation_s, &V::lens_droplets_evaporation_s, 0.1f, 600.0f, "evaporation_s"}};
    bool edit = p.enabled.has_value();
    for (const Field& f : fields) {
        if (!f.value) continue;
        edit = true;
        if (!std::isfinite(*f.value) || *f.value < f.lo || *f.value > f.hi) {
            return make_error(ErrorCode::InvalidArgument, std::string("camera.lens: ") + f.name + " must be " +
                                                              std::to_string(f.lo) + " to " + std::to_string(f.hi) + ".");
        }
    }
    if (edit) {
        set_lens_volume([&](V& vol) {
            if (p.enabled) vol.lens_droplets_enabled = *p.enabled;
            for (const Field& f : fields) {
                if (f.value) vol.*f.member = *f.value;
            }
        });
    }
    if (p.clear) lens_rt.state = {};
    return lens_status_json({});
}

Result<std::string> EngineRuntime::Impl::lens_status_json(std::string note) {
    const ecs::PostProcessVolume vol = lens_volume();
    const ecs::LensState s = vol.lens_droplets_enabled ? lens_rt.state : ecs::LensState{};
    lens_detail::LensResponse r{.enabled = vol.lens_droplets_enabled,
                                .amount = vol.lens_droplets_amount,
                                .size = vol.lens_droplets_size,
                                .refraction = vol.lens_droplets_refraction,
                                .blur = vol.lens_droplets_blur,
                                .highlight = vol.lens_droplets_highlight,
                                .trickle = vol.lens_droplets_trickle,
                                .evaporation_s = vol.lens_droplets_evaporation_s,
                                .wet = s.wet,
                                .splash = s.splash,
                                .dust = s.dust,
                                .indoor = lens_rt.indoor,
                                .exposure = ecs::lens_rain_exposure(lens_rt.camera_forward.y),
                                .note = std::move(note)};
    std::string out;
    if (glz::write_json(r, out)) return make_error(ErrorCode::ParseError, "Failed to serialize camera.lens.");
    return out;
}

Result<void> EngineRuntime::Impl::splash_camera(std::string_view kind, f32 intensity, std::array<f32, 2> uv) {
    ecs::LensSplashKind k{};
    if (!ecs::parse_lens_splash_kind(kind, k)) {
        return make_error(ErrorCode::InvalidArgument, "camera.splash: kind must be water | dust.", std::string(kind));
    }
    if (!std::isfinite(intensity) || intensity < 0.0f || intensity > 1.0f || !std::isfinite(uv[0]) ||
        !std::isfinite(uv[1]) || uv[0] < 0.0f || uv[0] > 1.0f || uv[1] < 0.0f || uv[1] > 1.0f) {
        return make_error(ErrorCode::InvalidArgument, "camera.splash: intensity and uv must be 0-1.");
    }
    // The switch is the owner's: a splash event in a scene with the effect off stays invisible.
    if (lens_volume().lens_droplets_enabled) ecs::splash_lens(lens_rt.state, k, intensity, uv);
    return {};
}

Result<std::string> EngineRuntime::Impl::camera_splash_json(std::string_view params) {
    lens_detail::SplashParams p;
    if (!params.empty() && glz::read<lens_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse camera.splash parameters.");
    }
    ecs::LensSplashKind probe{};
    if (p.enable && ecs::parse_lens_splash_kind(p.kind, probe)) {
        set_lens_volume([&](ecs::PostProcessVolume& vol) { vol.lens_droplets_enabled = *p.enable; });
    }
    if (auto r = splash_camera(p.kind, p.intensity, p.uv); !r) return std::unexpected(r.error());
    return lens_status_json(lens_volume().lens_droplets_enabled
                                ? std::string{}
                                : "lens droplets are off: pass enable = true or camera.lens {\"enabled\":true}");
}

Result<void> EngineRuntime::splash_camera(std::string_view kind, f32 intensity, std::array<f32, 2> uv) {
    if (!impl_) return make_error(ErrorCode::InvalidArgument, "Runtime is not initialized.");
    return impl_->splash_camera(kind, intensity, uv);
}

} // namespace yr::runtime
