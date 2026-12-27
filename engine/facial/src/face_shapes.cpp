// Item 221 (Phase F2-a): the 52 ARKit displacement fields on top of the analysed face
// (face_landmarks.cpp). Magnitudes are in metres for a 0.25 m head and scale with the head height.

#include "face_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::facial {

using detail::FaceModel;
using detail::Opening;

namespace {

[[nodiscard]] f32 smoothstep(f32 e0, f32 e1, f32 x) {
    const f32 t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] f32 gauss(const Vec3& d, const Vec3& r) {
    const Vec3 q = d / r;
    return std::exp(-glm::dot(q, q));
}

/// Field context for one vertex (head-local position q).
struct Fields {
    const FaceModel& m;
    f32 s = 1.0f;

    [[nodiscard]] f32 slit(f32 x) const { return 0.5f * (m.mouth.upper.at(x) + m.mouth.lower.at(x)); }
    /// 1 = upper lip side of the slit. The two lip edges touch (< 1 mm apart), so near the slit the
    /// surface orientation decides: the upper lip edge faces down, the lower one faces up.
    [[nodiscard]] f32 above_slit(const Vec3& q, const Vec3& nrm) const {
        const f32 dy = q.y - slit(q.x);
        if (std::abs(dy) < 0.003f * s && std::abs(q.x - m.mouth.center.x) < 1.2f * m.mouth.half_width && std::abs(nrm.y) > 0.3f) {
            return nrm.y < 0.0f ? 1.0f : 0.0f;
        }
        // Beyond the mouth corners the boundary of the moving jaw skin slopes down towards the jaw
        // angle and widens, so the cheeks blend instead of shearing along the corner height.
        const f32 ax = std::max(0.0f, std::abs(q.x - m.mouth.center.x) - m.mouth.half_width);
        const f32 width = 0.0015f * s + 0.5f * ax;
        return smoothstep(-width, width, dy + 0.45f * ax);
    }
    [[nodiscard]] f32 jaw(const Vec3& q, f32 above, f32 head) const {
        const f32 below = 1.0f - above;
        const f32 front = smoothstep(m.pivot.z - 0.005f * s, m.pivot.z + 0.045f * s, q.z);
        const f32 neck = smoothstep(m.chin.y - 0.04f * s, m.chin.y - 0.004f * s, q.y);
        // Lens-shaped opening: the lower lip near the corners stays with the upper lip and only the
        // tissue further down (chin) follows the jaw fully.
        const f32 u = std::min(1.0f, std::abs(q.x - m.mouth.center.x) / std::max(1e-4f, m.mouth.half_width));
        const f32 lens = 1.0f - u * u * u;
        const f32 depth = smoothstep(0.0f, 0.014f * s, slit(q.x) - q.y);
        return below * front * neck * std::clamp(head, 0.0f, 1.0f) * (lens + (1.0f - lens) * depth);
    }
    [[nodiscard]] f32 mouth(const Vec3& q, f32 widen = 1.0f) const {
        const Opening& o = m.mouth;
        return gauss(q - o.center, Vec3((o.half_width * 1.35f + 0.004f * s) * widen, 0.022f * s * widen, 0.03f * s));
    }
    [[nodiscard]] f32 lip_band(const Vec3& q) const {
        const Opening& o = m.mouth;
        const f32 dy = q.y - slit(q.x);
        return std::exp(-(dy * dy) / (0.0065f * s * 0.0065f * s)) *
               std::exp(-((q.x - o.center.x) * (q.x - o.center.x)) / ((o.half_width * 1.2f) * (o.half_width * 1.2f)));
    }
    [[nodiscard]] f32 corner(const Vec3& q, bool left, f32 r) const {
        return gauss(q - (left ? m.mouth.corner_left : m.mouth.corner_right), Vec3(r * s));
    }
    [[nodiscard]] f32 side(const Vec3& q, bool left) const {
        const f32 x = (q.x - m.mouth.center.x) / std::max(1e-4f, m.mouth.half_width);
        return left ? smoothstep(-0.4f, 0.6f, x) : smoothstep(-0.4f, 0.6f, -x);
    }
    /// Eyelid weights of eye e: upper lid (margin = 1, decaying towards the brow) and lower lid.
    [[nodiscard]] f32 lid(const Vec3& q, u32 e, bool upper) const {
        const Opening& o = m.eye[e];
        const f32 dx = (q.x - o.center.x) / (o.half_width * 1.15f);
        if (std::abs(dx) > 1.6f || q.z < o.center.z - 0.02f * s) return 0.0f;
        const f32 lat = std::exp(-dx * dx * dx * dx);
        const f32 up_y = o.upper.at(q.x), lo_y = o.lower.at(q.x);
        const f32 gap = std::max(0.001f * s, up_y - lo_y);
        if (upper) {
            if (q.y < 0.5f * (up_y + lo_y)) return 0.0f;
            const f32 h = std::max(0.0f, q.y - up_y);
            return lat * std::exp(-(h * h) / (0.75f * gap * 0.75f * gap));
        }
        if (q.y > 0.5f * (up_y + lo_y)) return 0.0f;
        const f32 h = std::max(0.0f, lo_y - q.y);
        return lat * std::exp(-(h * h) / (0.9f * gap * 0.9f * gap));
    }
    /// Item 225 eyeBlink: the margins meet on a closing line 7 % above the lower one, up to the eye
    /// corners; the upper lid overlaps the lower by 0.7 mm (in front of it), so no slit is left. x = weight, y = vertical travel at that weight. Near the corners the rim
    /// curves are coarser than the opening, so margin vertices up to 1.2 mm off the curve count as on it.
    [[nodiscard]] Vec2 closing(const Vec3& q, u32 e) const {
        const Opening& o = m.eye[e];
        const f32 u = std::abs(q.x - o.center.x) / o.half_width;
        if (u > 1.6f || q.z < o.center.z - 0.02f * s) return Vec2(0.0f);
        const f32 up_y = o.upper.at(q.x), lo_y = o.lower.at(q.x);
        const f32 g = std::max(0.001f * s, up_y - lo_y);
        const f32 slack = 0.0012f * s * (1.0f - smoothstep(0.003f * s, 0.006f * s, g));
        const f32 lat = 1.0f - smoothstep(1.03f, 1.55f, u);
        const bool upper = q.y >= 0.5f * (up_y + lo_y);
        const f32 line = lo_y + 0.07f * g - (upper ? 0.0007f * s * smoothstep(0.0005f * s, 0.0025f * s, g) : 0.0f);
        const f32 h = std::max(0.0f, upper ? q.y - up_y : lo_y - q.y);
        const f32 width = (upper ? 0.75f : 0.9f) * g + 2.5f * slack;
        const f32 margin = upper ? std::min(q.y, up_y + slack) : std::max(q.y, lo_y - slack);
        const f32 w = lat * std::exp(-(h * h) / (width * width));
        return Vec2(w, w * (line - margin));
    }
    [[nodiscard]] f32 gap(f32 x, u32 e) const { return std::max(0.001f * s, m.eye[e].upper.at(x) - m.eye[e].lower.at(x)); }
    [[nodiscard]] Vec3 brow(u32 e, f32 along) const { // along: 0 inner .. 1 outer
        const Opening& o = m.eye[e];
        const f32 sign = o.center.x > 0.0f ? 1.0f : -1.0f;
        const f32 x = o.center.x + sign * o.half_width * (-0.7f + 1.6f * along);
        return Vec3(x, o.upper.at(o.center.x) + 0.016f * s - 0.004f * s * along * along, o.center.z + 0.004f * s);
    }
};

[[nodiscard]] Vec3 rotate_about_x(const Vec3& p, const Vec3& pivot, f32 rad) {
    const Vec3 d = p - pivot;
    const f32 c = std::cos(rad), sn = std::sin(rad);
    return pivot + Vec3(d.x, d.y * c - d.z * sn, d.y * sn + d.z * c);
}

/// 1 inside the ellipse |d / inner| <= 1, 0 outside |d / inner| >= ratio, smooth between.
[[nodiscard]] f32 ellipse_mask(f32 dx, f32 dy, f32 rx, f32 ry, f32 ratio) {
    const f32 q = std::sqrt((dx * dx) / (rx * rx) + (dy * dy) / (ry * ry));
    return 1.0f - smoothstep(1.0f, ratio, q);
}

[[nodiscard]] FaceRegions build_regions(const FaceModel& m, const Fields& f) {
    const f32 s = m.scale;
    const usize n = m.local.size();
    FaceRegions r;
    r.lid.assign(n, Vec4(0.0f));
    r.elastic.assign(n, 0.0f);
    const f32 eye_y = 0.5f * (m.eye[0].center.y + m.eye[1].center.y);
    for (usize i = 0; i < n; ++i) {
        const Vec3 q = m.local[i];
        for (u32 e = 0; e < 2; ++e) {
            if (m.head[i] < 0.05f) break;
            const f32 w = f.closing(q, e).x;
            if (w < 1e-3f) continue;
            const Opening& o = m.eye[e];
            const f32 g = f.gap(o.center.x, e);
            r.lid[i].x = std::clamp((q.x - o.center.x) / o.half_width, -1.6f, 1.6f);
            r.lid[i].y = q.y >= 0.5f * (o.upper.at(q.x) + o.lower.at(q.x)) ? std::max(0.0f, q.y - o.upper.at(q.x)) / g : -std::max(0.0f, o.lower.at(q.x) - q.y) / g;
            r.lid[i][e == 0 ? 2 : 3] = w;
        }
        if (m.interior[i]) continue;
        const Opening& mo = m.mouth;
        f32 pin = ellipse_mask(q.x - mo.center.x, q.y - f.slit(q.x), 1.15f * mo.half_width, 0.013f * s, 1.9f);
        for (const Opening& o : m.eye) {
            pin = std::max(pin, ellipse_mask(q.x - o.center.x, q.y - o.center.y, 1.35f * o.half_width, 0.8f * o.half_width, 1.6f));
        }
        pin = std::max(pin, ellipse_mask(q.x - m.nose_tip.x, q.y - (m.nose_tip.y + 0.012f * s), 0.018f * s, 0.032f * s, 1.5f));
        const f32 below_orbit = 1.0f - smoothstep(eye_y - 0.03f * s, eye_y - 0.008f * s, q.y);
        r.elastic[i] = below_orbit * (1.0f - pin);
    }
    for (const Opening* o : {&m.mouth, &m.eye[0], &m.eye[1]}) {
        for (const u32 v : o->rim) {
            r.elastic[v] = 0.0f;
            r.pinned_rims.push_back(v);
        }
    }
    std::ranges::sort(r.pinned_rims);
    r.pinned_rims.erase(std::ranges::unique(r.pinned_rims).begin(), r.pinned_rims.end());
    return r;
}

} // namespace

Result<BlendshapeSet> build_arkit_face_shapes(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                              std::span<const f32> head_weight, const FaceBuildParams& params, FaceBuildReport* report,
                                              FaceRegions* regions) {
    const auto t0 = std::chrono::steady_clock::now();
    auto analysed = detail::analyse_face(positions, normals, indices, head_weight, params);
    if (!analysed) return std::unexpected(analysed.error());
    const FaceModel& m = *analysed;
    const Fields f{m, m.scale};
    const f32 s = m.scale * params.strength;
    const f32 jaw_rad = glm::radians(params.jaw_open_deg);
    const usize n = positions.size();
    // Phase J-4: how far forward a closing lid must be at (x, y) to stay in front of the eyeball its margins lie on.
    std::array<f32, 2> ball_z{};
    const f32 ball = params.lid_ball_m;
    const auto cap = [&](u32 e, const Vec3& q) {
        const Vec2 a(q.x - m.eye[e].center.x, q.y - m.eye[e].center.y);
        return ball * ball - glm::dot(a, a);
    };
    for (u32 e = 0; e < 2u && ball > 0.0f; ++e) {
        for (const u32 v : m.eye[e].rim) ball_z[e] += (m.local[v].z - std::sqrt((std::max)(cap(e, m.local[v]), 0.0f))) / static_cast<f32>(m.eye[e].rim.size());
    }
    const auto lid_front = [&](const Vec3& at) {
        const u32 e = at.x * m.eye[0].center.x > 0.0f ? 0u : 1u;
        const f32 c = cap(e, at);
        return c > 0.0f ? ball_z[e] + std::sqrt(c) + 0.0011f * m.scale * std::exp(-(ball * ball - c) / (0.0002f * m.scale * m.scale)) : -1.0f;
    };

    // Side of the mouth slit; a vertex added by a refinement follows its parents, or the lip edge would tear into teeth.
    std::vector<f32> above_slit(n);
    const usize source_n = n - (std::min)(n, params.refined_parents.size());
    for (usize i = 0; i < n; ++i) {
        above_slit[i] = f.above_slit(m.local[i], m.local_normal[i]);
        if (i >= source_n && std::abs(m.local[i].y - f.slit(m.local[i].x)) < 0.004f * m.scale) {
            const auto& of = params.refined_parents[i - source_n];
            above_slit[i] = 0.5f * (above_slit[of[0]] + above_slit[of[1]]);
        }
    }

    BlendshapeSet set;
    set.vertex_count = static_cast<u32>(n);
    set.targets.resize(kArkitCount);
    for (u32 c = 0; c < kArkitCount; ++c) set.targets[c].name = std::string(kArkitNames[c]);
    std::array<Vec3, kArkitCount> d{};
    for (usize i = 0; i < n; ++i) {
        if (head_weight[i] < 0.05f) continue;
        const Vec3 q = m.local[i];
        const f32 hw = std::clamp(head_weight[i], 0.0f, 1.0f);
        d.fill(Vec3(0.0f));
        // Jaw
        const f32 above = above_slit[i];
        const f32 wj = f.jaw(q, above, hw);
        const Vec3 jaw_open = wj * (rotate_about_x(q, m.pivot, jaw_rad) - q);
        d[arkit::jawOpen] = jaw_open;
        d[arkit::jawForward] = wj * Vec3(0.0f, 0.0f, 0.006f * s);
        d[arkit::jawLeft] = wj * Vec3(0.006f * s, 0.0f, 0.0f);
        d[arkit::jawRight] = wj * Vec3(-0.006f * s, 0.0f, 0.0f);
        // Lips
        const f32 wm = f.mouth(q);
        const f32 wu = wm * above, wl = wm * (1.0f - above);
        const f32 band = f.lip_band(q);
        const f32 xr = q.x - m.mouth.center.x;
        const f32 close_w = (1.0f - above) * f.mouth(q, 0.8f);
        d[arkit::mouthClose] = -close_w * jaw_open + wu * Vec3(0.0f, -0.0008f * s, 0.0f);
        d[arkit::mouthFunnel] = wm * Vec3(-0.28f * xr, 0.0f, 0.0045f * s) + band * (wu > wl ? Vec3(0.0f, 0.0022f * s, 0.0f) : Vec3(0.0f, -0.003f * s, 0.0f));
        d[arkit::mouthPucker] = f.mouth(q, 0.85f) * Vec3(-0.42f * xr, 0.0f, 0.0075f * s) + band * (wu > wl ? Vec3(0.0f, -0.0006f * s, 0.0f) : Vec3(0.0f, 0.0012f * s, 0.0f));
        const f32 wm_wide = f.mouth(q, 1.25f);
        d[arkit::mouthLeft] = wm_wide * Vec3(0.0065f * s, 0.0f, 0.0f);
        d[arkit::mouthRight] = wm_wide * Vec3(-0.0065f * s, 0.0f, 0.0f);
        d[arkit::mouthRollLower] = band * (1.0f - above) * Vec3(0.0f, 0.0016f * s, -0.004f * s);
        d[arkit::mouthRollUpper] = band * above * Vec3(0.0f, -0.0016f * s, -0.004f * s);
        d[arkit::mouthShrugLower] = wl * Vec3(0.0f, 0.003f * s, 0.0016f * s);
        d[arkit::mouthShrugUpper] = wu * Vec3(0.0f, 0.0022f * s, 0.0012f * s);
        for (u32 side = 0; side < 2; ++side) {
            const bool left = side == 0;
            const f32 sg = left ? 1.0f : -1.0f;
            const f32 wc = f.corner(q, left, 0.014f), wcb = f.corner(q, left, 0.022f);
            const f32 sd = f.side(q, left);
            d[left ? arkit::mouthSmileLeft : arkit::mouthSmileRight] = wcb * Vec3(sg * 0.0032f * s, 0.0062f * s, -0.0028f * s);
            d[left ? arkit::mouthFrownLeft : arkit::mouthFrownRight] = wc * Vec3(sg * 0.001f * s, -0.0055f * s, 0.0f);
            d[left ? arkit::mouthDimpleLeft : arkit::mouthDimpleRight] = wc * Vec3(sg * 0.002f * s, 0.0f, -0.0042f * s);
            d[left ? arkit::mouthStretchLeft : arkit::mouthStretchRight] = wcb * Vec3(sg * 0.0055f * s, -0.002f * s, -0.001f * s);
            d[left ? arkit::mouthPressLeft : arkit::mouthPressRight] =
                sd * band * (wu > wl ? Vec3(0.0f, -0.001f * s, -0.0006f * s) : Vec3(0.0f, 0.0012f * s, -0.0006f * s));
            d[left ? arkit::mouthLowerDownLeft : arkit::mouthLowerDownRight] = sd * wl * Vec3(0.0f, -0.0042f * s, 0.0006f * s);
            d[left ? arkit::mouthUpperUpLeft : arkit::mouthUpperUpRight] = sd * wu * Vec3(0.0f, 0.0042f * s, 0.0006f * s);
            // Cheeks and nose
            const Opening& eye = m.eye[side];
            const Vec3 cheek(m.mouth.center.x + sg * (m.mouth.half_width + 0.02f * s), m.mouth.center.y + 0.45f * (eye.center.y - m.mouth.center.y),
                             m.mouth.center.z - 0.026f * s);
            const Vec3 cheek_hi(eye.center.x, eye.center.y - 0.022f * s, eye.center.z - 0.004f * s);
            d[arkit::cheekPuff] += gauss(q - cheek, Vec3(0.022f * s)) * 0.006f * s * m.local_normal[i];
            d[left ? arkit::cheekSquintLeft : arkit::cheekSquintRight] = gauss(q - cheek_hi, Vec3(0.018f * s, 0.012f * s, 0.02f * s)) * Vec3(0.0f, 0.003f * s, 0.0005f * s);
            const Vec3 alar = m.nose_tip + Vec3(sg * 0.014f * s, -0.012f * s, -0.012f * s);
            d[left ? arkit::noseSneerLeft : arkit::noseSneerRight] = gauss(q - alar, Vec3(0.011f * s)) * Vec3(0.0f, 0.0032f * s, 0.0005f * s);
            // Eyelids (eye index 0 = left)
            const f32 up = f.lid(q, side, true), lo = f.lid(q, side, false);
            const f32 g = f.gap(q.x, side);
            const u32 blink = left ? arkit::eyeBlinkLeft : arkit::eyeBlinkRight;
            const Vec2 close = f.closing(q, side);
            d[blink] = Vec3(0.0f, close.y, close.y < 0.0f ? 0.0012f * s * close.x : 0.0f);
            if (params.lid_ball_m > 0.0f && close.x > 0.0f && m.interior[i] == 0) {
                const f32 round_ = cap(side, q), from_ball = q.z - ball_z[side] - (round_ > 0.0f ? std::sqrt(round_) : 0.0f);
                const f32 outside = smoothstep(-0.004f * m.scale, -0.002f * m.scale, from_ball); // the socket wall stays behind the ball
                const f32 lack = lid_front(q + d[blink]) - q.z - d[blink].z, soft = 0.0004f * m.scale * (std::min)(1.0f, 4.0f * close.x);
                if (soft > 1e-6f && lack > -12.0f * soft) d[blink].z += outside * smoothstep(0.0f, 0.25f, close.x) * soft * std::log(1.0f + std::exp((std::min)(lack / soft, 40.0f))); // a hard maximum would leave a seam
            }
            d[left ? arkit::eyeSquintLeft : arkit::eyeSquintRight] = lo * Vec3(0.0f, 0.33f * g, 0.0004f * s) + up * Vec3(0.0f, -0.14f * g, 0.0f);
            d[left ? arkit::eyeWideLeft : arkit::eyeWideRight] = up * Vec3(0.0f, 0.32f * g, 0.0f) + lo * Vec3(0.0f, -0.08f * g, 0.0f);
            d[left ? arkit::eyeLookUpLeft : arkit::eyeLookUpRight] = up * Vec3(0.0f, 0.16f * g, 0.0f) + lo * Vec3(0.0f, 0.10f * g, 0.0f);
            d[left ? arkit::eyeLookDownLeft : arkit::eyeLookDownRight] = up * Vec3(0.0f, -0.30f * g, 0.0f) + lo * Vec3(0.0f, -0.08f * g, 0.0f);
            const f32 nasal = -sg; // towards the nose
            d[left ? arkit::eyeLookInLeft : arkit::eyeLookInRight] = (up + lo) * Vec3(nasal * 0.0012f * s, 0.0f, 0.0f);
            d[left ? arkit::eyeLookOutLeft : arkit::eyeLookOutRight] = (up + lo) * Vec3(-nasal * 0.0012f * s, 0.0f, 0.0f);
            // Brows (only above the upper lid margin)
            const f32 above_eye = smoothstep(eye.upper.at(q.x) + 0.002f * s, eye.upper.at(q.x) + 0.01f * s, q.y);
            const Vec3 r_brow(0.013f * s, 0.011f * s, 0.02f * s);
            const f32 inner = gauss(q - f.brow(side, 0.0f), r_brow) * above_eye;
            const f32 midb = gauss(q - f.brow(side, 0.45f), r_brow) * above_eye;
            const f32 outer = gauss(q - f.brow(side, 1.0f), r_brow) * above_eye;
            d[left ? arkit::browDownLeft : arkit::browDownRight] = (inner + midb + 0.5f * outer) * Vec3(nasal * 0.0018f * s, -0.0042f * s, 0.0004f * s);
            d[arkit::browInnerUp] += inner * Vec3(0.0f, 0.0062f * s, 0.0f);
            d[left ? arkit::browOuterUpLeft : arkit::browOuterUpRight] = (outer + 0.4f * midb) * Vec3(0.0f, 0.0052f * s, 0.0f);
        }
        // tongueOut: the base mesh has no tongue, the target stays empty.
        for (u32 c = 0; c < kArkitCount; ++c) {
            const Vec3 local = d[c] * params.strength;
            if (glm::length(local) < params.min_delta_m) continue;
            set.targets[c].vertices.push_back(static_cast<u32>(i));
            set.targets[c].deltas.push_back(m.frame.dir_to_world(local));
        }
    }
    if (auto r = finalize_blendshapes(set); !r) return std::unexpected(r.error());

    if (regions) *regions = build_regions(m, f);

    if (report) {
        FaceBuildReport& rep = *report;
        FaceLandmarks& l = rep.landmarks;
        auto world = [&](const Vec3& q) { return m.frame.origin + m.frame.dir_to_world(q); };
        l.mouth_center = world(m.mouth.center);
        l.mouth_corner_left = world(m.mouth.corner_left);
        l.mouth_corner_right = world(m.mouth.corner_right);
        l.eye_left = world(m.eye[0].center);
        l.eye_right = world(m.eye[1].center);
        l.eye_half_width = 0.5f * (m.eye[0].half_width + m.eye[1].half_width);
        l.eye_half_height = 0.25f * (f.gap(m.eye[0].center.x, 0) + f.gap(m.eye[1].center.x, 1));
        l.nose_tip = world(m.nose_tip);
        l.chin = world(m.chin);
        l.jaw_pivot = world(m.pivot);
        l.head_height = m.head_height;
        l.mouth_rim_upper = static_cast<u32>(m.mouth.rim_upper.size());
        l.mouth_rim_lower = static_cast<u32>(m.mouth.rim_lower.size());
        l.eye_rim_left = static_cast<u32>(m.eye[0].rim.size());
        l.eye_rim_right = static_cast<u32>(m.eye[1].rim.size());
        rep.head_vertices = static_cast<u32>(std::ranges::count(m.in_head, u8{1}));
        rep.union_vertices = static_cast<u32>(set.union_vertices.size());
        rep.target_vertices.clear();
        rep.target_max_m.clear();
        rep.nonempty_targets = 0;
        rep.max_delta_m = 0.0f;
        for (const BlendshapeTarget& t : set.targets) {
            rep.target_vertices.push_back(static_cast<u32>(t.vertices.size()));
            rep.nonempty_targets += t.vertices.empty() ? 0u : 1u;
            f32 mx = 0.0f;
            for (const Vec3& dd : t.deltas) mx = std::max(mx, glm::length(dd));
            rep.target_max_m.push_back(mx);
            rep.max_delta_m = std::max(rep.max_delta_m, mx);
        }
        // Symmetry: delta of a Left target at v vs the mirrored delta of the Right target at the
        // vertex nearest to mirror(v): outwards from its height in y order, the lowest index wins a tie.
        const std::vector<u32>& uv = set.union_vertices;
        std::vector<u32> mirror(uv.size(), 0), order(uv.size());
        for (usize a = 0; a < uv.size(); ++a) order[a] = static_cast<u32>(a);
        const auto height = [&](u32 a) { return m.local[uv[a]].y; };
        std::ranges::sort(order, {}, height);
        for (usize a = 0; a < uv.size(); ++a) {
            const Vec3 mq = m.local[uv[a]] * Vec3(-1.0f, 1.0f, 1.0f);
            f32 best = 1e9f;
            const auto offer = [&](u32 b) {
                const f32 dd = glm::length(m.local[uv[b]] - mq);
                if (dd < best || (dd == best && b < mirror[a])) best = dd, mirror[a] = b;
            };
            const usize from = static_cast<usize>(std::ranges::lower_bound(order, mq.y, {}, height) - order.begin());
            for (usize k = from; k < order.size() && height(order[k]) - mq.y <= best; ++k) offer(order[k]);
            for (usize k = from; k > 0 && mq.y - height(order[k - 1]) <= best; --k) offer(order[k - 1]);
        }
        f32 sym = 0.0f;
        std::vector<Vec3> dense_l(uv.size()), dense_r(uv.size());
        for (u32 c = 0; c < kArkitCount; ++c) {
            const u32 mc = arkit_mirror(c);
            if (mc == c || c > mc) continue;
            std::ranges::fill(dense_l, Vec3(0.0f));
            std::ranges::fill(dense_r, Vec3(0.0f));
            for (usize k = 0; k < set.targets[c].local.size(); ++k) dense_l[set.targets[c].local[k]] = m.frame.to_local(m.frame.origin + set.targets[c].deltas[k]);
            for (usize k = 0; k < set.targets[mc].local.size(); ++k) dense_r[set.targets[mc].local[k]] = m.frame.to_local(m.frame.origin + set.targets[mc].deltas[k]);
            for (usize a = 0; a < uv.size(); ++a) {
                const Vec3 r = dense_r[mirror[a]] * Vec3(-1.0f, 1.0f, 1.0f);
                sym = std::max(sym, glm::length(dense_l[a] - r));
            }
        }
        rep.symmetry_error_m = sym;
        rep.build_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return set;
}

LipRims face_lip_rims(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                      std::span<const f32> head_weight, const FaceBuildParams& params) {
    LipRims r;
    auto m = detail::analyse_face(positions, normals, indices, head_weight, params);
    if (!m) return r;
    r.upper = m->mouth.rim_upper;
    r.lower = m->mouth.rim_lower;
    return r;
}

} // namespace yr::facial
