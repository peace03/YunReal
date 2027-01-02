// Studio light rig and per-frame scene constants of "Nobody" (EddizEge/nobody, MIT).
#include "portrait_optics.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::render::portrait {
namespace {

constexpr D3 kHeadCentre{0.0, -0.01, 0.05};
constexpr D3 kShadowCentre{0.0, -0.05, -0.01};
constexpr f64 kShadowRadius = 0.245;
constexpr f64 kRestYaw = -7.0; ///< head turn (degrees) the rim-light gobo was set for
constexpr f64 kRestPitch = 5.0;

f64 radians(f64 degrees) { return degrees * std::numbers::pi / 180.0; }

/// Irradiance / radiance at the point straight in front of a w x h rectangle at distance d.
f64 facing_form_factor(f64 w, f64 h, f64 d) {
    const f64 x = w / 2.0 / d, y = h / 2.0 / d;
    const f64 p = std::sqrt(1.0 + x * x), q = std::sqrt(1.0 + y * y);
    return 2.0 * (x / p * std::atan(y / p) + y / q * std::atan(x / q));
}

/// Soft box at `yaw`/`pitch` degrees around the head. `irradiance` is what it gives a surface facing it.
AreaLight soft_box(f64 w, f64 h, f64 distance, f64 yaw, f64 pitch, f64 irradiance, f64 kelvin, u32 tiles_x, u32 tiles_y) {
    const f64 y = radians(yaw), p = radians(pitch);
    const D3 d(std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p));
    const D3 u = glm::normalize(glm::cross(D3(0.0, 1.0, 0.0), d));
    const D3 v = glm::cross(d, u);
    // The middle 55 % of the box is brighter.
    const f64 form = 0.65 * facing_form_factor(w, h, distance) + 0.35 * facing_form_factor(0.55 * w, 0.55 * h, distance);
    return {.centre = kHeadCentre + d * distance, .half_u = u * (w / 2.0), .half_v = v * (h / 2.0),
            .radiance = black_body_colour(kelvin) * (irradiance / form), .tiles_x = tiles_x, .tiles_y = tiles_y};
}

/// Turns the light around the head centre: pitch first, then yaw (degrees).
void orbit(AreaLight& light, f64 yaw, f64 pitch) {
    const f64 c = std::cos(radians(pitch)), s = std::sin(radians(pitch));
    const f64 C = std::cos(radians(yaw)), S = std::sin(radians(yaw));
    const auto turn = [&](D3 p) {
        const f64 q = p.z * c - p.y * s;
        return D3(p.x * C + q * S, p.y * c + p.z * s, q * C - p.x * S);
    };
    light.centre = kHeadCentre + turn(light.centre - kHeadCentre);
    light.half_u = turn(light.half_u);
    light.half_v = turn(light.half_v);
}

struct Camera {
    D3 eye, right, up, forward;
};
Camera camera_axes(const PortraitView& view) {
    const D3 forward = glm::normalize(D3(view.forward));
    const D3 right = glm::normalize(glm::cross(forward, D3(0.0, 1.0, 0.0)));
    return {D3(view.eye), right, glm::cross(right, forward), forward};
}

/// Reversed-z, infinite far plane, near 5 cm; jitter in clip units.
Mat4 view_projection(const PortraitView& view, f64 aspect, f64 jitter_x, f64 jitter_y) {
    const Camera c = camera_axes(view);
    const f64 b = 1.0 / view.tan_half_fov;
    const D3 x = c.right * (b / aspect) + c.forward * jitter_x;
    const D3 y = c.up * b + c.forward * jitter_y;
    glm::dmat4 m(0.0);
    for (int i = 0; i < 3; ++i) {
        m[i][0] = x[i];
        m[i][1] = y[i];
        m[i][3] = c.forward[i];
    }
    m[3] = {-glm::dot(x, c.eye), -glm::dot(y, c.eye), 0.05, -glm::dot(c.forward, c.eye)};
    return Mat4(m);
}

f64 halton(u32 index, u32 base) {
    f64 f = 1.0, r = 0.0;
    for (u32 i = index + 1; i > 0; i /= base) {
        f /= base;
        r += f * (i % base);
    }
    return r;
}

/// Head rotation of the rest pose (yaw then pitch).
glm::dmat3 rest_rotation() {
    const f64 cy = std::cos(radians(kRestYaw)), sy = std::sin(radians(kRestYaw));
    const f64 cx = std::cos(radians(kRestPitch)), sx = std::sin(radians(kRestPitch));
    return glm::transpose(glm::dmat3(cy, -sy * sx, sy * cx, 0.0, cx, sx, -sy, -cy * sx, cy * cx)); // written row by row
}

} // namespace

AtlasTile shadow_atlas_tile(u32 i) noexcept {
    constexpr u32 half = kShadowTile / 2;
    if (i < 16) return {(i % 4) * kShadowTile, (i / 4) * kShadowTile, kShadowTile};
    return {((i - 16) % 8) * half, 4 * kShadowTile + ((i - 16) / 8) * half, half};
}

std::array<AreaLight, 3> studio_lights(const PortraitView& view) {
    constexpr f64 kPi = std::numbers::pi;
    const D3 back = -glm::normalize(D3(view.forward));
    const f64 yaw = std::atan2(back.x, back.z) * 180.0 / kPi;
    const f64 pitch = std::atan2(back.y, std::hypot(back.x, back.z)) * 180.0 / kPi;
    std::array<AreaLight, 3> lights{soft_box(1.25, 2.1, 1.3, view.key_yaw, view.key_pitch, kPi * view.key_level, 5600.0, 4, 4),
                                    soft_box(3.6, 2.4, 1.7, view.fill_yaw, view.fill_pitch, kPi * 0.13 * view.fill_level, 5600.0, 4, 2),
                                    soft_box(0.3, 1.4, 1.4, 129.0, 27.0, kPi * 0.14 * view.rim_level, 5450.0, 2, 4)};
    orbit(lights[0], 0.8 * yaw, 0.2 * pitch);
    orbit(lights[1], 0.85 * yaw, 0.5 * pitch);
    orbit(lights[2], yaw > 0.0 ? yaw - 20.0 * std::min(1.0, yaw / 30.0) : 0.825 * yaw + 0.35 * std::min(0.0, yaw + 60.0), pitch);
    lights[0].radiance *= D3(view.key_tint);
    // The rim gobo keeps its place on the face when the head turns.
    const glm::dmat4 pose(view.head_pose);
    const D3 moved = D3(pose * glm::dvec4(glm::transpose(rest_rotation()) * kHeadCentre, 1.0)) - kHeadCentre;
    lights[2].gobo = 0.052 + 0.0008 * std::max(0.0, -yaw) - glm::dot(glm::normalize(lights[2].half_u), moved);
    return lights;
}

} // namespace yr::render::portrait

namespace yr::render {

void set_main_light(PortraitView& view, const Vec3& to_light, const Vec3& colour, f32 lux) {
    const Vec3 d = glm::normalize(to_light);
    const Vec3 back = -glm::normalize(view.forward);
    const auto yaw = [](const Vec3& v) { return glm::degrees(std::atan2(v.x, v.z)); };
    const auto pitch = [](const Vec3& v) { return glm::degrees(std::asin(std::clamp(v.y, -1.0f, 1.0f))); };
    // studio_lights() turns the key box by 0.8 of the camera's yaw and 0.2 of its pitch; taken out here.
    view.key_yaw = yaw(d) - 0.8f * yaw(back);
    view.key_pitch = pitch(d) - 0.2f * pitch(back);
    view.key_level = std::clamp(lux / 95000.0f, 0.0f, 4.0f);
    view.key_tint = colour;
    view.rim_level = 0.0f;
}

} // namespace yr::render

namespace yr::render::portrait {

constexpr f32 kCheckerHalfHeight = 0.03f; ///< metres from the centre to the top of the picture at the face

void update_scene_constants(SceneConstants& s, const PortraitView& view, const FrameClock& clock, u32 width, u32 height) {
    const f64 aspect = static_cast<f64>(width) / height;
    const Camera camera = camera_axes(view);
    const f64 jx = halton(clock.frame % 16, 2) - 0.5, jy = halton(clock.frame % 16, 3) - 0.5;
    const Vec2 jitter(-jx, jy);
    const Mat4 vp = view_projection(view, aspect, 2.0 * jx / width, 2.0 * jy / height);
    s.previous_view_projection = clock.frame == 0 ? vp : s.view_projection;
    s.previous_jitter = clock.frame == 0 ? jitter : s.jitter;
    s.view_projection = vp;
    s.jitter = jitter;
    s.eye = view.eye;
    s.right = Vec3(camera.right);
    s.up = Vec3(camera.up);
    s.forward = Vec3(camera.forward);
    s.frame = s.debug_frame = s.counter = static_cast<f32>(clock.frame);
    s.tan_half_fov = view.tan_half_fov;
    s.aspect = static_cast<f32>(aspect);
    s.portrait = 0.0f;
    s.screen = Vec2(width, height);
    s.exposure = view.exposure;
    s.backdrop = view.backdrop / view.exposure;
    s.debug_view = 0.0f;
    s.debug_scale = 1.0f;
    s.sharpen = 0.6f;
    // The visibility history grows from 8 to 40 frames once the lights rest.
    const u32 longest = 8u + std::min(32u, clock.light_age > 24u ? clock.light_age - 24u : 0u);
    s.history_weight = 1.0f / static_cast<f32>(std::min(clock.uv_age + 1u, longest));
    s.accumulate = 0.0f;
    s.fuzz = 0.02f;
    s.scatter_weight = 1.0f;
    s.pay = 0.2f;
    s.focus_distance = view.focus_distance;
    s.aperture = view.aperture;
    s.oil = 0.5f;
    s.relief = 1.0f;
    // Close-ups spend most of the frame in the skin shader: shade every other pixel, alternating with the frame.
    s.checkerboard = view.tan_half_fov * view.focus_distance < kCheckerHalfHeight ? static_cast<f32>(1u + (clock.frame & 1u)) : 0.0f;
    s.still_frames = static_cast<f32>(std::min(clock.camera_age, 10000u)) + (clock.uv_age > 20u ? 0.5f : 0.0f);

    const auto lights = studio_lights(view);
    const f64 h2 = halton(clock.frame, 2), h3 = halton(clock.frame, 3);
    u32 tile = 0;
    for (usize l = 0; l < lights.size(); ++l) {
        const AreaLight& a = lights[l];
        s.lights[l] = {.centre = Vec3(a.centre), .area = static_cast<f32>(4.0 * glm::length(a.half_u) * glm::length(a.half_v)),
                       .half_u = Vec3(a.half_u), .first_tile = static_cast<f32>(tile), .half_v = Vec3(a.half_v),
                       .tile_count = static_cast<f32>(a.tiles_x * a.tiles_y), .radiance = Vec3(a.radiance), .tile_step = 1.0f};
        for (u32 y = 0; y < a.tiles_y; ++y) {
            for (u32 x = 0; x < a.tiles_x; ++x, ++tile) {
                // The sample moves every frame, a quarter step apart between rows (Kensler 2013).
                const f64 p = 2.0 * (x + std::fmod(h2 + static_cast<f64>(y) / a.tiles_y, 1.0)) / a.tiles_x - 1.0;
                const f64 q = 2.0 * (y + std::fmod(h3 + static_cast<f64>(x) / a.tiles_x, 1.0)) / a.tiles_y - 1.0;
                const D3 origin = a.centre + a.half_u * p + a.half_v * q;
                const D3 forward = glm::normalize(kShadowCentre - origin);
                const f64 distance = glm::length(kShadowCentre - origin);
                const f64 spread = std::tan(std::asin(kShadowRadius / distance));
                const D3 right = glm::normalize(glm::cross(forward, D3(0.0, 1.0, 0.0)));
                const D3 up = glm::cross(right, forward);
                const AtlasTile r = shadow_atlas_tile(tile);
                constexpr f32 kW = 4.0f * kShadowTile, kH = 5.0f * kShadowTile;
                s.tiles[tile] = {.origin = Vec3(origin), .near_plane = static_cast<f32>(distance - kShadowRadius),
                                 .right = Vec3(right / spread), .extent = static_cast<f32>(2.0 * kShadowRadius),
                                 .up = Vec3(up / spread), .weight = std::abs(p) < 0.55 && std::abs(q) < 0.55 ? 1.0f : 0.65f,
                                 .forward = Vec3(forward), .gobo = a.gobo > 0.0 ? static_cast<f32>(1.0 + a.gobo) : 0.0f,
                                 .atlas_rect = Vec4(static_cast<f32>(r.x) / kW, static_cast<f32>(r.y) / kH,
                                                    static_cast<f32>(r.size) / kW, static_cast<f32>(r.size) / kH)};
            }
        }
    }
}

Mat4 unjittered_view_projection(const PortraitView& view, u32 width, u32 height) {
    return view_projection(view, static_cast<f64>(width) / height, 0.0, 0.0);
}

f32 eyelid_patch_weight(const PortraitView& view, const std::array<Vec3, 2>& eyes, u32 width, u32 height) {
    const f32 aspect = static_cast<f32>(width) / static_cast<f32>(height);
    const Mat4 vp = view_projection(view, aspect, 0.0, 0.0);
    const bool visible = std::ranges::any_of(eyes, [&](Vec3 centre) {
        const Vec4 c = vp * (view.head_pose * Vec4(centre, 1.0f));
        const f32 margin = 0.03f / std::max(1e-3f, view.tan_half_fov * c.w);
        return c.w > 0.0f && std::abs(c.x) < c.w * (1.0f + margin / std::max(0.2f, aspect)) && std::abs(c.y) < c.w * (1.0f + margin);
    });
    if (!visible) return 0.0f;
    const f32 pixel_mm = 2000.0f * view.tan_half_fov * view.focus_distance / static_cast<f32>(height);
    const f32 t = std::clamp((0.115f - pixel_mm) / 0.045f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace yr::render::portrait
