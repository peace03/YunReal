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

f32 length_at(const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, u32 key) {
    const f32 rel = (root.p.y - head.joint.y) / head.height;
    const f32 top = smooth((rel - 0.38f) / 0.5f);
    const f32 back = smooth((head.middle.z - root.p.z) / 0.06f);
    const f32 base = glm::mix(glm::mix(s.length_side_m, s.length_back_m, back), s.length_top_m, top);
    const f32 random = 1.0f - s.length_random * curl_unit(key, 0xB1u);
    return base * random * glm::mix(0.4f, 1.0f, root.edge); // fine short hair along the hairline
}

f32 grow_strand(const BodySdf& body, const HeadFrame& head, const HairStyleRecipe& s, const Follicle& root, f32 length, u32 key,
                std::span<Vec3, kAxisPoints> axis) {
    f32 side = 0.0f;
    if (s.parting != "whorl") {
        const f32 at = head.middle.x + (s.parting == "left" ? s.parting_offset_m : s.parting == "right" ? -s.parting_offset_m : 0.0f);
        const f32 z = root.p.z * 90.0f; // a parting drawn by hand is not a straight line
        side = root.p.x + 0.0012f * std::sin(z) + 0.0008f * std::sin(2.7f * z + 1.0f) >= at ? 1.0f : -1.0f;
    }
    // Hairs of one spot leave the skin a little differently and end up at different depths of the layer.
    const f32 depth = curl_unit(key, 0xB2u);
    const f32 lift = std::clamp(s.lift * (0.8f + 0.4f * curl_unit(key, 0xB3u)), 0.0f, 1.0f);
    const f32 cut_y = s.cut_height_m > 0.0f ? head.joint.y - s.cut_height_m + s.cut_random_m * (2.0f * curl_unit(key, 0xB4u) - 1.0f) : -1e9f;

    const u32 steps = std::clamp(static_cast<u32>(std::ceil(length / kMaxStep)), kAxisPoints, 256u);
    const f32 ds = length / static_cast<f32>(steps);
    std::array<Vec3, 257> path;
    path[0] = root.p;
    Vec3 d = unit(glm::mix(comb(head, s, root.p, root.n, side), root.n, lift), root.n);
    u32 made = 0;
    for (u32 i = 0; i < steps; ++i) {
        const Vec3 p = path[i];
        const f32 h = body.distance(p);
        const Vec3 n = i == 0 ? root.n : body.gradient(p);
        const f32 grown = ds * static_cast<f32>(i);
        // Over the skin: combed; hanging free: gravity.
        const f32 near_skin = 1.0f - smooth((h - s.thickness_m) / (std::max)(0.006f, 0.9f * BodySdf::kBand - s.thickness_m));
        const f32 slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);
        // Past the widest part of the head the comb has nothing left to lay the hair on.
        const f32 below = smooth(0.5f - (n.y + 0.15f) / 0.5f);
        const f32 hang = std::clamp(s.gravity * (0.25f + 0.75f * slope + below + 1.0f - near_skin), 0.0f, 1.0f);
        Vec3 want = unit(glm::mix(comb(head, s, p, n, side), kDown, hang), kDown);
        // Hair that lands on a shoulder slides off it to the front or to the back, not along the arm.
        const f32 shelf = near_skin * smooth((n.y - 0.2f) / 0.4f) * smooth((head.joint.y - 0.06f * head.height / 0.16f - p.y) / 0.02f);
        if (shelf > 0.0f) {
            const f32 front = root.p.z + 0.02f * (2.0f * depth - 1.0f) > head.middle.z - 0.01f ? 1.0f : -1.0f;
            const Vec3 off = Vec3(0.15f * (p.x > head.middle.x ? -1.0f : 1.0f), -0.6f, front);
            want = unit(glm::mix(want, unit(off - n * glm::dot(off, n), off), shelf), want);
        }
        const f32 room = s.clearance_m + s.thickness_m * depth * smooth(grown / 0.03f);
        if (h < room) {
            want = unit(want - n * (std::min)(0.0f, glm::dot(want, n)), want); // slide along the layer below
        } else if (near_skin > 0.0f && grown > s.lift_length_m) {
            want = unit(want - n * (std::min)(0.9f, 1.4f * (h - room) / (std::max)(s.thickness_m, 1e-3f)) * near_skin * s.gravity, want);
        }
        const f32 free = smooth((grown - 0.5f * s.lift_length_m) / (std::max)(s.lift_length_m, 1e-4f));
        d = unit(d + (want - d) * (std::min)(1.0f, free * ds / (std::max)(s.bend_length_m, 1e-3f)), want);
        Vec3 q = p + d * ds;
        const f32 at = body.distance(q);
        if (at < room) {
            const f32 give = at < s.clearance_m ? 1.0f : 0.35f; // soft inside the layer, firm at the skin
            const f32 target = at < s.clearance_m ? s.clearance_m : room;
            q += body.gradient(q) * ((target - at) * give);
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
