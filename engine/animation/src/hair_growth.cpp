// SPDX-License-Identifier: Apache-2.0
// Phase J-1: grows one strand through the combing field.
// The field near the scalp (`comb`: a fan with a swirl of 0.24 round the crown whorl, or away from the parting
// with a backward share, projected on the skin) and the idea of re-seating a strand at its clearance over an
// explicit head are adapted from AnyHair v1.3.0 (commit 77e1a58f20c695d42f1124364e97740c1180e09f), Copyright
// 2026 baitouwuya, https://github.com/baitouwuya/any-hair: native/src/geodesic_and_clumps.cpp (scalp_flow)
// and native/src/spatial_and_manifold.cpp (head_clearance_offset, available_solid_room).
// Changes by the YunReal authors (2026): rewritten for a Y-up glm frame; the fan blends into the parting
// behind the crown; clearance reads a signed distance grid instead of a BVH; the growth itself (stiffness,
// gravity, layer depth, cut) is new - AnyHair fits strands to an input hair mesh, this has none.

#include "hair_internal.hpp"

namespace yr::animation::hair_detail {

namespace {

constexpr Vec3 kDown{0.0f, -1.0f, 0.0f};
constexpr f32 kMaxStep = 0.004f;

[[nodiscard]] Vec3 comb(const HeadFrame& head, const HairStyleRecipe& s, const Vec3& p, const Vec3& n, f32 side) {
    const Vec3 whorl(head.middle.x + s.whorl[0], head.joint.y + head.height, head.middle.z + s.whorl[1]);
    const Vec3 radial = p - whorl; // with its height: behind the crown the fan runs down the skull
    Vec3 dir = unit(radial + glm::cross(Vec3(0.0f, 1.0f, 0.0f), radial) * s.whorl_swirl, Vec3(0.0f, 0.0f, 1.0f));
    if (side != 0.0f) {
        const f32 ahead = smooth((p.z - whorl.z + 0.02f) / 0.05f); // the parting ends at the whorl
        dir = unit(glm::mix(dir, Vec3(side, 0.0f, 0.0f), ahead), Vec3(side, 0.0f, 0.0f));
    }
    dir += Vec3(0.0f, 0.0f, -s.sweep_back);
    return unit(dir - n * glm::dot(dir, n), kDown);
}

} // namespace

bool in_bangs(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) noexcept {
    if (!(s.bangs_length_m > 0.0f)) return false;
    const f32 x = std::abs(root.p.x - head.middle.x) / s.bangs_width_m;
    if (x > 1.0f || root.p.z < head.front - s.bangs_depth_m - 0.25f * s.bangs_width_m * x * x) return false;
    if (s.bangs_wisps > 0u) return root.p.z > head.front - (s.bangs_depth_m + 0.25f * s.bangs_width_m * x * x) * (0.45f + 0.55f * curl_unit(key, 0xBCu)); // no sharp edge behind it
    const f32 back = (head.front - root.p.z) / (s.bangs_depth_m + 0.25f * s.bangs_width_m * x * x);
    return curl_unit(key, 0xB5u) < s.bangs_density * (1.0f - 0.35f * x * x) * (1.0f - 0.85f * smooth(1.6f * back - 0.6f));
}

f32 parting_side(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) noexcept {
    if (s.parting == "whorl") return 0.0f;
    const f32 at = head.middle.x + (s.parting == "left" ? s.parting_offset_m : s.parting == "right" ? -s.parting_offset_m : 0.0f);
    const f32 z = root.p.z * 90.0f; // a parting drawn by hand is not a straight line
    const f32 astray = s.parting_jitter_m > 0.0f ? s.parting_jitter_m * (curl_unit(key, 0xB7u) + curl_unit(key, 0xB8u) - 1.0f) : 0.0f;
    return root.p.x + astray + 0.0012f * std::sin(z) + 0.0008f * std::sin(2.7f * z + 1.0f) >= at ? 1.0f : -1.0f;
}

u32 wisp_index(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) noexcept {
    const f32 n = static_cast<f32>(s.bangs_wisps), wide = 2.0f * s.bangs_width_m / n;
    const f32 pick = (root.p.x - head.middle.x + s.bangs_width_m) / wide + 0.5f * (curl_unit(key, 0xB9u) - 0.5f);
    return static_cast<u32>(std::clamp(pick, 0.0f, n - 1.0f));
}

namespace {
/// The wisp of a fringe hair: where it hangs (x from the middle of the head) after the share t of its length.
struct Wisp {
    f32 centre = 0.0f, own = 0.0f, swing = 0.0f, longer = 1.0f;
    [[nodiscard]] f32 at(f32 t) const { return centre + own * glm::mix(1.0f, 0.24f, smooth(1.35f * t)) + swing * t * t; }
};
[[nodiscard]] Wisp wisp_of(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) {
    const f32 n = static_cast<f32>(s.bangs_wisps), wide = 2.0f * s.bangs_width_m / n, x = root.p.x - head.middle.x;
    const u32 k = wisp_index(head, s, root, key);
    const u32 h = curl_hash(0x515Bu + k);
    Wisp w;
    w.centre = -s.bangs_width_m + wide * (static_cast<f32>(k) + 0.5f + 0.35f * (curl_unit(h, 1u) - 0.5f));
    const bool loose = curl_unit(key, 0xBAu) < 0.28f; // single hairs between the wisps
    w.own = (x - w.centre) * (loose ? 3.0f : 1.0f);
    const f32 lean = w.centre / s.bangs_width_m;
    w.centre *= 1.0f + 0.25f * s.bangs_side * std::abs(lean);
    w.swing = s.bangs_curve_m * ((lean < 0.0f ? -1.0f : 1.0f) * (0.35f + 0.9f * std::abs(lean)) + 0.4f * (curl_unit(h, 2u) - 0.5f)) * (0.75f + 0.5f * curl_unit(key, 0xBBu));
    w.longer = 0.84f + 0.24f * curl_unit(h, 3u);
    return w;
}
} // namespace

f32 length_at(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) {
    if (in_bangs(head, s, root, key)) {
        const f32 x = std::abs(root.p.x - head.middle.x) / s.bangs_width_m;
        return (s.bangs_length_m * (1.0f + 0.9f * s.bangs_side * x * x) + (head.front - root.p.z)) * (1.0f - 0.7f * s.length_random * curl_unit(key, 0xB1u)) *
               (s.bangs_wisps > 0u ? wisp_of(head, s, root, key).longer : 1.0f);
    }
    const f32 rel = (root.p.y - head.joint.y) / head.height;
    const f32 top = smooth((rel - 0.38f) / 0.5f);
    const f32 back = smooth((head.middle.z - root.p.z) / 0.06f);
    const f32 base = glm::mix(glm::mix(s.length_side_m, s.length_back_m, back), s.length_top_m, top);
    const f32 random = 1.0f - s.length_random * curl_unit(key, 0xB1u);
    return base * random * glm::mix(0.4f, 1.0f, root.edge); // fine short hair along the hairline
}

f32 grow_strand(const BodySdf& body, const BodySdf& outer, const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, f32 length, u32 key,
                std::span<Vec3, kAxisPoints> axis) {
    f32 side = parting_side(head, s, root, key);
    // Hairs of one spot leave the skin a little differently and end up at different depths of the layer.
    const f32 depth = curl_unit(key, 0xB2u);
    const f32 lift = std::clamp(s.lift * (0.8f + 0.4f * curl_unit(key, 0xB3u)), 0.0f, 1.0f);
    f32 cut_y = s.cut_height_m > 0.0f ? head.joint.y - s.cut_height_m + s.cut_random_m * (2.0f * curl_unit(key, 0xB4u) - 1.0f) : -1e9f;
    if (s.layer_m > 0.0f) cut_y += s.layer_m * smooth(((root.p.y - head.joint.y) / head.height - 0.45f) / 0.5f) * (0.35f + 0.65f * curl_unit(key, 0xB6u));
    const bool fringe = in_bangs(head, s, root, key);
    const f32 lean = fringe ? (root.p.x - head.middle.x) / s.bangs_width_m : 0.0f;
    if (fringe) {
        cut_y = -1e9f;
        side = 0.0f;
    }
    const bool gathered = fringe && s.bangs_wisps > 0u;
    const Wisp wisp = gathered ? wisp_of(head, s, root, key) : Wisp{};
    // Any Phase J-4 style field on: the growth fixes below. Older recipes keep every strand as it was.
    const bool styled = s.layer_m > 0.0f || s.tuck > 0.0f || s.bangs_length_m > 0.0f || s.over_ears;
    // A fringe is combed to the face, its outer hairs to the temples.
    const auto field = [&](const Vec3& p, const Vec3& n) {
        if (!fringe) {
            Vec3 way = comb(head, s, p, n, side);
            // Where the side of the head leans in, "away from the parting" along the skin points up: hair falls there.
            const f32 wall = styled ? smooth((0.45f - n.y) / 0.35f) : 0.0f;
            if (wall > 0.0f) {
                way.y = (std::min)(way.y, 0.0f);
                way = unit(glm::mix(way, unit(kDown - n * glm::dot(kDown, n), kDown), wall), kDown);
            }
            return way;
        }
        const Vec3 way(0.25f * lean + 0.9f * s.bangs_side * lean * std::abs(lean), -0.35f, 1.0f);
        return unit(way - n * glm::dot(way, n), kDown);
    };

    const bool under = root.p.y < head.joint.y + head.ear_top * head.height && outer.distance(root.p) < -0.0005f; // rooted beside a covered ear: falls in front of or behind it

    const u32 steps = std::clamp(static_cast<u32>(std::ceil(length / kMaxStep)), kAxisPoints, 256u);
    const f32 ds = length / static_cast<f32>(steps);
    std::array<Vec3, 257> path;
    path[0] = root.p;
    Vec3 d = unit(glm::mix(field(root.p, root.n), root.n, lift), root.n);
    u32 made = 0;
    for (u32 i = 0; i < steps; ++i) {
        const Vec3 p = path[i];
        const f32 grown = ds * static_cast<f32>(i);
        const BodySdf& skin = grown > 0.02f && !under ? outer : body;
        const f32 h = skin.distance(p);
        const Vec3 n = i == 0 ? root.n : skin.gradient(p);
        // Over the skin: combed; hanging free: gravity.
        const f32 near_skin = 1.0f - smooth((h - s.thickness_m) / (std::max)(0.006f, 0.9f * BodySdf::kBand - s.thickness_m));
        const f32 slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);
        // Past the widest part of the head the comb has nothing left to lay the hair on.
        const f32 below = smooth(0.5f - (n.y + 0.15f) / 0.5f);
        const f32 pull = gathered ? 0.95f * s.gravity : fringe ? 0.55f * s.gravity : s.gravity;
        const f32 hang = std::clamp(pull * (0.25f + 0.75f * slope + below + 1.0f - near_skin), 0.0f, 1.0f);
        Vec3 want = unit(glm::mix(field(p, n), kDown, hang), kDown);
        if (s.tuck > 0.0f && !fringe) { // the ends of a blunt cut curve in to the neck
            const f32 in = s.tuck * smooth((cut_y + s.tuck_length_m - p.y) / s.tuck_length_m);
            const Vec3 to(head.middle.x - p.x, 0.0f, head.middle.z - p.z);
            want = unit(want + unit(to, kDown) * (0.95f * in), want);
        }
        if (gathered) {
            const f32 ahead = 0.012f, to = head.middle.x + wisp.at((std::min)((grown + ahead) / length, 1.0f));
            want.x = 0.0f;
            want = unit(unit(want, kDown) + Vec3(std::clamp((to - p.x) / ahead, -1.6f, 1.6f), 0.0f, 0.0f), want);
        }
        // Hair that lands on a shoulder slides off it to the front or to the back, not along the arm.
        const f32 shelf = near_skin * smooth((n.y - 0.2f) / 0.4f) * smooth((head.joint.y - 0.06f * head.height / 0.16f - p.y) / 0.02f);
        if (shelf > 0.0f) {
            const f32 front = root.p.z + 0.02f * (2.0f * depth - 1.0f) > head.middle.z - 0.01f ? 1.0f : -1.0f;
            const Vec3 off = Vec3(0.15f * (p.x > head.middle.x ? -1.0f : 1.0f), -0.6f, front);
            want = unit(glm::mix(want, unit(off - n * glm::dot(off, n), off), shelf), want);
        }
        const f32 thin = s.crown_flat > 0.0f ? 1.0f - s.crown_flat * smooth((n.y - 0.55f) / 0.35f) : 1.0f;
        const f32 room = s.clearance_m + s.thickness_m * thin * depth * smooth(grown / (styled ? 0.06f : 0.03f));
        if (h < room) {
            want = unit(want - n * (std::min)(0.0f, glm::dot(want, n)), want); // slide along the layer below
        } else if (near_skin > 0.0f && grown > s.lift_length_m) {
            want = unit(want - n * (std::min)(0.9f, 1.4f * (h - room) / (std::max)(s.thickness_m, 1e-3f)) * near_skin * s.gravity, want);
        }
        const f32 free = smooth((grown - 0.5f * s.lift_length_m) / (std::max)(s.lift_length_m, 1e-4f));
        d = unit(d + (want - d) * (std::min)(1.0f, free * ds / (std::max)(gathered ? 0.45f * s.bend_length_m : s.bend_length_m, 1e-3f)), want);
        Vec3 q = p + d * ds;
        const f32 at = skin.distance(q);
        if (at < room) {
            const f32 give = at < s.clearance_m ? 1.0f : 0.35f; // soft inside the layer, firm at the skin
            const f32 target = at < s.clearance_m ? s.clearance_m : room;
            q += skin.gradient(q) * ((styled ? (std::min)(target - at, 0.6f * ds) : target - at) * give);
            d = unit(q - p, d);
            q = p + d * ds;
        }
        path[i + 1] = q;
        made = i + 1;
        if (q.y < cut_y) break;
    }
    for (u32 k = 0; k < kAxisPoints; ++k) {
        const f32 x = static_cast<f32>(k) / static_cast<f32>(kAxisPoints - 1u) * static_cast<f32>(made);
        const u32 i = (std::min)(static_cast<u32>(x), made - 1u);
        axis[k] = glm::mix(path[i], path[i + 1u], x - static_cast<f32>(i));
    }
    return ds * static_cast<f32>(made);
}

} // namespace yr::animation::hair_detail
