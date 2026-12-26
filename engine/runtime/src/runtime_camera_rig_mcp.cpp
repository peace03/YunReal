// Phase K: MCP camera.rig, camera.impulse, camera.optics, camera.comfort. camera.lens was taken by the
// lens droplets (Phase H-b), so the physical lens is camera.optics.
#include "runtime_camera_rig.hpp"

#include <glaze/glaze.hpp>

#include <cmath>

namespace yr::runtime {

namespace rig_json {

struct RigParams {
    std::string entity;
    ecs::CameraRig rig;
};

struct OpticsParams {
    std::string entity;
    std::optional<bool> enabled;
    ecs::CameraLens lens;
};

struct EntityOnly {
    std::string entity;
};
constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct ImpulseParams {
    f32 trauma = 0.0f;
    std::array<f32, 3> rotation_deg{};
    std::array<f32, 3> position_m{};
    f32 fov_deg = 0.0f;
    f32 omega = 18.0f;
    std::optional<std::array<f32, 3>> from;
    f32 strength_deg = 3.0f;
};

struct RigStatus {
    bool ok = true;
    std::string entity;
    bool has_rig = false;
    ecs::CameraRig rig;
    f32 trauma = 0.0f;
    std::array<f32, 3> offset_position_m{};
    std::array<f32, 3> offset_rotation_deg{};
    f32 offset_fov_deg = 0.0f;
    f32 walker_speed_mps = 0.0f;
    f32 fov_deg = 0.0f;
    f32 speed_vignette = 0.0f;
    std::string faded_entity;
    f32 fade = 0.0f;
};

struct OpticsStatus {
    bool ok = true;
    std::string entity;
    ecs::CameraLens lens;
    f32 aspect = 0.0f;
    f32 sensor_height_mm = 0.0f;
    f32 horizontal_fov_deg = 0.0f;
    f32 vertical_fov_deg = 0.0f;
    f32 focus_now_m = 0.0f;
    bool pulling = false;
    f32 sharp_near_m = 0.0f;
    f32 sharp_far_m = 0.0f;              ///< 1e9 = infinity
    f32 hyperfocal_m = 0.0f;
    f32 exposure_s_at_24fps = 0.0f;
    std::array<f32, 5> primes_mm = camera::kPrimeLensesMm;
};

struct ComfortStatus {
    bool ok = true;
    camera::Comfort comfort;
};

template <typename T>
[[nodiscard]] Result<std::string> write(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the camera state.");
    return out;
}

/// Reads over `value`: keys that are not given keep what they are. Unknown keys fail.
template <typename T>
[[nodiscard]] Result<void> merge(T& value, std::string_view params, const char* tool) {
    if (params.empty()) return {};
    if (auto e = glz::read_json(value, params)) return make_error(ErrorCode::ParseError, std::string(tool) + ": " + glz::format_error(e, params));
    return {};
}

} // namespace rig_json

} // namespace yr::runtime

#define YR_RIG_FIELD(name) #name, [](auto&& s) -> auto& { return s.rig.name; }
#define YR_LENS_FIELD(name) #name, [](auto&& s) -> auto& { return s.lens.name; }
template <>
struct glz::meta<yr::runtime::rig_json::RigParams> {
    using T = yr::runtime::rig_json::RigParams;
    static constexpr auto value = glz::object(
        "entity", &T::entity, YR_RIG_FIELD(enabled), YR_RIG_FIELD(clock), YR_RIG_FIELD(move), YR_RIG_FIELD(move_strength),
        YR_RIG_FIELD(dutch_deg), YR_RIG_FIELD(head_bob), YR_RIG_FIELD(walker), YR_RIG_FIELD(vibration_deg),
        YR_RIG_FIELD(vibration_hz), YR_RIG_FIELD(dash_fov_deg), YR_RIG_FIELD(dash_speed_mps), YR_RIG_FIELD(aim),
        YR_RIG_FIELD(aim_fov_deg), YR_RIG_FIELD(shake_decay), YR_RIG_FIELD(shake_hz), YR_RIG_FIELD(shake_rotation_deg),
        YR_RIG_FIELD(shake_position_m), YR_RIG_FIELD(lens));
};
template <>
struct glz::meta<yr::runtime::rig_json::OpticsParams> {
    using T = yr::runtime::rig_json::OpticsParams;
    static constexpr auto value = glz::object(
        "entity", &T::entity, "enabled", &T::enabled, YR_LENS_FIELD(focal_mm), YR_LENS_FIELD(f_stop), YR_LENS_FIELD(focus_m),
        YR_LENS_FIELD(focus_entity), YR_LENS_FIELD(focus_pull_s), YR_LENS_FIELD(shutter_angle_deg), YR_LENS_FIELD(depth_of_field));
};
#undef YR_RIG_FIELD
#undef YR_LENS_FIELD

namespace yr::runtime {

using namespace rig_json;

namespace {

/// "{}" and "{\"entity\":...}" only ask.
[[nodiscard]] bool has_edit(std::string_view params) {
    glz::generic j;
    if (params.empty() || glz::read_json(j, params) || !j.is_object()) return false;
    const auto& o = j.get_object();
    return o.size() > (o.contains("entity") ? 1u : 0u);
}

} // namespace

Result<flecs::entity> EngineRuntime::Impl::rig_entity(std::string_view params, const char* tool) {
    EntityOnly p;
    if (!params.empty() && glz::read<kLenient>(p, params)) return make_error(ErrorCode::ParseError, std::string(tool) + ": parameters must be a JSON object");
    const flecs::entity e = p.entity.empty() ? live_camera()
                                             : flecs::entity(world.raw(), detail::find_scene_entity<ecs::Camera>(world, p.entity));
    if (!e.is_valid()) return make_error(ErrorCode::NotFound, std::string(tool) + ": no such camera", p.entity);
    return e;
}

Result<std::string> EngineRuntime::Impl::camera_rig_json(std::string_view params) {
    auto e = rig_entity(params, "camera.rig");
    if (!e) return std::unexpected(e.error());
    const ecs::CameraRig* now = e->try_get<ecs::CameraRig>();
    if (has_edit(params)) {
        RigParams p{.entity = {}, .rig = now != nullptr ? *now : ecs::CameraRig{}};
        if (auto r = merge(p, params, "camera.rig"); !r) return std::unexpected(r.error());
        camera::Move move{};
        if (!camera::parse_move(p.rig.move, move)) {
            return make_error(ErrorCode::InvalidArgument, "camera.rig: move must be locked | handheld | steadicam | crane", p.rig.move);
        }
        if (p.rig.clock != "game" && p.rig.clock != "real") {
            return make_error(ErrorCode::InvalidArgument, "camera.rig: clock must be game | real", p.rig.clock);
        }
        e->set<ecs::CameraRig>(sanitize_rig(std::move(p.rig)));
        now = e->try_get<ecs::CameraRig>();
    }
    RigStatus out{.entity = e->name().c_str(), .has_rig = now != nullptr, .rig = now != nullptr ? *now : ecs::CameraRig{}};
    if (camera_rig_rt) {
        const CameraRigRuntime& rt = *camera_rig_rt;
        if (const auto it = rt.states.find(out.entity); it != rt.states.end()) {
            out.trauma = it->second.shake.trauma();
            out.walker_speed_mps = it->second.walker_speed;
        }
        if (rt.live == out.entity) {
            out.offset_position_m = {rt.last.position.x, rt.last.position.y, rt.last.position.z};
            out.offset_rotation_deg = {rt.last.rotation_deg.x, rt.last.rotation_deg.y, rt.last.rotation_deg.z};
            out.offset_fov_deg = rt.last.fov_deg;
            out.fov_deg = rt.fov_deg;
            out.speed_vignette = rt.vignette;
        }
        out.faded_entity = rt.faded;
        if (const flecs::entity f(world.raw(), rt.faded.empty() ? 0 : detail::find_scene_entity<ecs::CameraFade>(world, rt.faded)); f.is_valid()) {
            out.fade = f.get<ecs::CameraFade>().amount;
        }
    }
    return write(out);
}

Result<std::string> EngineRuntime::Impl::camera_impulse_json(std::string_view params) {
    ImpulseParams p;
    if (auto r = merge(p, params, "camera.impulse"); !r) return std::unexpected(r.error());
    const flecs::entity e = live_camera();
    if (!e.is_valid()) return make_error(ErrorCode::NotFound, "camera.impulse: the scene has no camera");
    camera::Impulse i{.trauma = p.trauma,
                      .kick = {.position = {p.position_m[0], p.position_m[1], p.position_m[2]},
                               .rotation_deg = {p.rotation_deg[0], p.rotation_deg[1], p.rotation_deg[2]},
                               .fov_deg = p.fov_deg},
                      .kick_omega = p.omega};
    if (p.from) {
        const auto& tr = e.get<ecs::Transform>();
        const Vec3 away = Vec3(tr.position[0] - (*p.from)[0], tr.position[1] - (*p.from)[1], tr.position[2] - (*p.from)[2]);
        i.kick += camera::directional_kick(away, tr.rotation_euler_deg[1], p.strength_deg);
    }
    add_camera_impulse(i);
    return camera_rig_json({});
}

Result<std::string> EngineRuntime::Impl::camera_optics_json(std::string_view params) {
    auto e = rig_entity(params, "camera.optics");
    if (!e) return std::unexpected(e.error());
    ecs::CameraRig rig = e->has<ecs::CameraRig>() ? e->get<ecs::CameraRig>() : ecs::CameraRig{};
    if (has_edit(params)) {
        OpticsParams p{.entity = {}, .enabled = {}, .lens = rig.lens};
        if (auto r = merge(p, params, "camera.optics"); !r) return std::unexpected(r.error());
        rig.lens = sanitize_lens(std::move(p.lens));
        rig.lens.enabled = p.enabled.value_or(true); // choosing a lens mounts it
        e->set<ecs::CameraRig>(rig);
    }
    OpticsStatus out{.entity = e->name().c_str(), .lens = rig.lens};
    out.aspect = config.height > 0u ? static_cast<f32>(config.width) / static_cast<f32>(config.height) : 16.0f / 9.0f;
    out.sensor_height_mm = camera::sensor_height_mm(out.aspect);
    out.horizontal_fov_deg = camera::horizontal_fov_deg(rig.lens.focal_mm, out.aspect);
    out.vertical_fov_deg = camera::vertical_fov_deg(rig.lens.focal_mm, out.aspect);
    out.focus_now_m = rig.lens.focus_m;
    if (camera_rig_rt) {
        if (const auto it = camera_rig_rt->states.find(out.entity); it != camera_rig_rt->states.end() && !it->second.focus_key.empty()) {
            out.focus_now_m = it->second.focus.distance_m();
            out.pulling = it->second.focus.pulling();
        }
    }
    // A new focus_m reaches focus_now_m on the next frame: report the range of what was asked for.
    const f32 focus_m = rig.lens.focus_entity.empty() ? rig.lens.focus_m : out.focus_now_m;
    const camera::DepthOfField d = camera::depth_of_field(rig.lens.focal_mm, rig.lens.f_stop, focus_m);
    out.sharp_near_m = d.near_m;
    out.sharp_far_m = d.far_m;
    out.hyperfocal_m = d.hyperfocal_m;
    out.exposure_s_at_24fps = camera::exposure_time_s(rig.lens.shutter_angle_deg, 24.0f);
    return write(out);
}

Result<std::string> EngineRuntime::Impl::camera_comfort_json(std::string_view params) {
    camera::Comfort c = camera_comfort;
    if (auto r = merge(c, params, "camera.comfort"); !r) return std::unexpected(r.error());
    camera_comfort = camera::sanitize(c);
    return write(ComfortStatus{.comfort = camera_comfort});
}

void EngineRuntime::Impl::register_camera_rig_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool({.name = "camera.rig",
                            .description = "How a camera (default: the live one) is carried: handheld / steadicam / crane texture, dutch angle, head bob, "
                                           "vibration, dash and aim field of view, trauma shake limits. Moves the picture only, never the aim. Given keys "
                                           "are changed, the rest stays; no keys = status. Stored as CameraRig in the scene.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"entity":{"type":"string"},"enabled":{"type":"boolean"},"clock":{"type":"string","enum":["game","real"],"description":"game: slow motion slows the shake"},"move":{"type":"string","enum":["locked","handheld","steadicam","crane"]},"move_strength":{"type":"number","minimum":0,"maximum":4},"dutch_deg":{"type":"number","minimum":-45,"maximum":45,"description":"2-8 reads as unease"},"head_bob":{"type":"number","minimum":0,"maximum":1},"walker":{"type":"string","description":"entity whose ground speed drives bob and dash, \"\" = the director target"},"vibration_deg":{"type":"number","minimum":0,"maximum":5},"vibration_hz":{"type":"number","minimum":0.1,"maximum":60},"dash_fov_deg":{"type":"number","minimum":0,"maximum":40},"dash_speed_mps":{"type":"number","minimum":0.1,"maximum":200},"aim":{"type":"boolean"},"aim_fov_deg":{"type":"number","minimum":-60,"maximum":0},"shake_decay":{"type":"number","minimum":0.05,"maximum":20,"description":"trauma lost per second"},"shake_hz":{"type":"number","minimum":0.1,"maximum":60},"shake_rotation_deg":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"pitch, yaw, roll at trauma 1"},"shake_position_m":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"lens":{"type":"object","description":"see camera.optics"}}})J"},
                           [this](std::string_view p) { return camera_rig_json(p); });
    registry.register_tool({.name = "camera.impulse",
                            .description = "One hit, step or shot on the live camera. trauma (0-1, adds up, amplitude = trauma^3): 0.2 light, 0.5 heavy, 0.8 "
                                           "explosion. rotation_deg [pitch, yaw, roll]: directional kick, e.g. [1.5, 0.3, 0] recoil. from [x,y,z] + "
                                           "strength_deg: kick away from a world position. The aim does not move.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"trauma":{"type":"number","minimum":0,"maximum":1},"rotation_deg":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"position_m":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fov_deg":{"type":"number","minimum":-40,"maximum":40},"omega":{"type":"number","minimum":1,"maximum":200,"description":"the kick peaks after 1/omega seconds"},"from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"strength_deg":{"type":"number","minimum":0,"maximum":45}}})J"},
                           [this](std::string_view p) { return camera_impulse_json(p); });
    registry.register_tool({.name = "camera.optics",
                            .description = "Physical full-frame (36x24 mm) lens of a camera: focal length (24, 35, 50, 85, 135 mm), f-stop, focus distance or "
                                           "entity with a timed focus pull, shutter angle (180 = film). Sets the field of view, depth of field and motion "
                                           "blur. Returns the angles, the sharp range and the hyperfocal distance. No keys = status; enabled=false removes "
                                           "the lens.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"entity":{"type":"string"},"enabled":{"type":"boolean"},"focal_mm":{"type":"number","minimum":8,"maximum":800},"f_stop":{"type":"number","minimum":0.7,"maximum":64},"focus_m":{"type":"number","minimum":0.05,"maximum":10000},"focus_entity":{"type":"string","description":"follow focus, \"\" = focus_m"},"focus_pull_s":{"type":"number","minimum":0,"maximum":30,"description":"time of a focus change"},"shutter_angle_deg":{"type":"number","minimum":0,"maximum":360},"depth_of_field":{"type":"boolean"}}})J"},
                           [this](std::string_view p) { return camera_optics_json(p); });
    registry.register_tool({.name = "camera.comfort",
                            .description = "The player's motion comfort settings (what the settings screen writes): shake and head_bob 0-1, horizon_lock, "
                                           "reticle, speed_vignette 0-1, fov_deg (0 = the scene's own), fov_kick_cap_deg. No keys = status.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"shake":{"type":"number","minimum":0,"maximum":1},"head_bob":{"type":"number","minimum":0,"maximum":1},"horizon_lock":{"type":"boolean"},"reticle":{"type":"boolean"},"speed_vignette":{"type":"number","minimum":0,"maximum":1},"fov_deg":{"type":"number","minimum":0,"maximum":110},"fov_kick_cap_deg":{"type":"number","minimum":0,"maximum":30}}})J"},
                           [this](std::string_view p) { return camera_comfort_json(p); });
}

} // namespace yr::runtime
