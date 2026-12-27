// Phase J-1: recipe -> finished groom (hair_groom.hpp): follicles, growth, locks, curls, frizz, QA.

#include "hair_internal.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <numbers>

namespace yr::animation {

using namespace hair_detail;

namespace {

constexpr u32 kMaxTotalPoints = 6'000'000; ///< 48 MB of quantised positions on the GPU

/// Reflectance of a thick layer of fibre. Pigment -> absorption: eumelanin / pheomelanin mix; absorption ->
/// colour: Chiang et al. 2016, "A Practical and Controllable Hair and Fur Model", eq. 9 at beta_n = 0.3.
[[nodiscard]] std::array<f32, 3> fibre_color(f32 melanin, f32 redness) {
    const f32 amount = -std::log((std::max)(1.0f - std::clamp(melanin, 0.0f, 1.0f), 1e-4f));
    const f32 eu = amount * (1.0f - redness), pheo = amount * redness;
    constexpr std::array<f32, 3> kEu{0.506f, 0.841f, 1.653f}, kPheo{0.343f, 0.733f, 1.924f};
    std::array<f32, 3> c{};
    for (usize k = 0; k < 3; ++k) c[k] = std::exp(-5.88f * std::sqrt(eu * kEu[k] + pheo * kPheo[k]));
    return c;
}

/// Smooth random vector along a strand (value noise, C1), each component in (-1, 1).
[[nodiscard]] Vec3 wander(u32 key, f32 x) {
    const f32 cell = std::floor(x);
    const u32 i = static_cast<u32>(cell);
    const f32 u = smooth(x - cell);
    const auto v = [&](u32 at, u32 axis) { return 2.0f * curl_unit(curl_hash(key + axis * 0x9E37u) ^ at, 0xC1u) - 1.0f; };
    return {glm::mix(v(i, 0u), v(i + 1u, 0u), u), glm::mix(v(i, 1u), v(i + 1u, 1u), u), glm::mix(v(i, 2u), v(i + 1u, 2u), u)};
}

[[nodiscard]] CurlDraw draw_of(u32 key) {
    return {curl_unit(key, 0xD1u), curl_unit(key, 0xD2u), curl_unit(key, 0xD3u), curl_unit(key, 0xD4u)};
}

[[nodiscard]] Vec3 sample(std::span<const Vec3> c, f32 t) {
    const f32 x = std::clamp(t, 0.0f, 1.0f) * static_cast<f32>(c.size() - 1);
    const usize i = (std::min)(static_cast<usize>(x), c.size() - 2);
    const f32 u = x - static_cast<f32>(i);
    const Vec3 a = c[i > 0 ? i - 1 : 0], b = c[i], d = c[i + 1], e = c[(std::min)(i + 2, c.size() - 1)];
    const Vec3 m0 = (d - a) * 0.5f, m1 = (e - b) * 0.5f; // Catmull-Rom
    const f32 u2 = u * u, u3 = u2 * u;
    return b * (2.0f * u3 - 3.0f * u2 + 1.0f) + m0 * (u3 - 2.0f * u2 + u) + d * (3.0f * u2 - 2.0f * u3) + m1 * (u3 - u2);
}

} // namespace

Result<HairRecipe> parse_hair_recipe(std::string_view json) {
    HairRecipe r{};
    const std::string text(json);
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(r, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .hair.json.", glz::format_error(ec, text));
    }
    if (auto ok = validate_hair_recipe(r); !ok) return std::unexpected(ok.error());
    return r;
}

Result<std::string> write_hair_recipe(const HairRecipe& recipe) {
    std::string out;
    if (auto ec = glz::write<glz::opts{.prettify = true}>(recipe, out); ec) {
        return make_error(ErrorCode::InvalidArgument, "Failed to write .hair.json.");
    }
    return out;
}

Result<void> validate_hair_recipe(const HairRecipe& r) {
    std::string bad;
    const auto in = [&](const char* what, f32 v, f32 lo, f32 hi) {
        if (bad.empty() && !(std::isfinite(v) && v >= lo && v <= hi)) bad = what;
    };
    const HairStyleRecipe& s = r.style;
    if (r.version != 1) bad = "version";
    if (r.scalp.strands < 200u || r.scalp.strands > 200000u) bad = "scalp.strands";
    if (r.points != 0u && (r.points < 8u || r.points > 128u)) bad = "points";
    if (s.parting != "whorl" && s.parting != "center" && s.parting != "left" && s.parting != "right") bad = "style.parting";
    if (r.curl.shape != "none" && r.curl.shape != "helix" && r.curl.shape != "wave") bad = "curl.shape";
    in("scalp.hairline_shift", r.scalp.hairline_shift, -0.3f, 0.3f);
    in("scalp.hairline_soft_m", r.scalp.hairline_soft_m, 0.0f, 0.05f);
    in("style.parting_offset_m", s.parting_offset_m, 0.0f, 0.08f);
    in("style.whorl", s.whorl[0], -0.1f, 0.1f);
    in("style.whorl", s.whorl[1], -0.1f, 0.1f);
    in("style.whorl_swirl", s.whorl_swirl, -2.0f, 2.0f);
    in("style.sweep_back", s.sweep_back, -4.0f, 4.0f);
    for (const f32 l : {s.length_top_m, s.length_side_m, s.length_back_m}) in("style.length_*_m", l, 0.002f, 1.0f);
    in("style.length_random", s.length_random, 0.0f, 0.9f);
    in("style.cut_height_m", s.cut_height_m, 0.0f, 1.0f);
    in("style.cut_random_m", s.cut_random_m, 0.0f, 0.2f);
    in("style.lift", s.lift, 0.0f, 1.0f);
    in("style.lift_length_m", s.lift_length_m, 0.0f, 0.3f);
    in("style.gravity", s.gravity, 0.0f, 1.0f);
    in("style.bend_length_m", s.bend_length_m, 0.001f, 1.0f);
    in("style.thickness_m", s.thickness_m, 0.0f, 0.03f);
    in("style.clearance_m", s.clearance_m, 0.0002f, 0.01f);
    in("style.layer_m", s.layer_m, 0.0f, 0.4f);
    in("style.tuck", s.tuck, 0.0f, 1.0f);
    in("style.tuck_length_m", s.tuck_length_m, 0.005f, 0.3f);
    in("style.bangs_length_m", s.bangs_length_m, 0.0f, 0.3f);
    in("style.bangs_width_m", s.bangs_width_m, 0.005f, 0.09f);
    in("style.bangs_depth_m", s.bangs_depth_m, 0.004f, 0.08f);
    in("style.bangs_density", s.bangs_density, 0.0f, 1.0f);
    in("style.bangs_side", s.bangs_side, 0.0f, 1.5f);
    if (s.bangs_wisps > 64u) bad = "style.bangs_wisps";
    in("style.bangs_curve_m", s.bangs_curve_m, 0.0f, 0.05f);
    in("style.parting_jitter_m", s.parting_jitter_m, 0.0f, 0.02f);
    in("style.crown_flat", s.crown_flat, 0.0f, 1.0f);
    in("clump.size_m", r.clump.size_m, 0.0f, 0.1f);
    in("clump.strength", r.clump.strength, 0.0f, 1.0f);
    in("clump.start", r.clump.start, 0.0f, 0.95f);
    in("clump.random", r.clump.random, 0.0f, 1.0f);
    if (r.clump.size_m > 0.0f) in("clump.size_m", r.clump.size_m, 0.002f, 0.1f);
    in("curl.radius_m", r.curl.radius_m, 0.0f, 0.05f);
    in("curl.turns_per_m", r.curl.turns_per_m, 0.0f, 600.0f);
    in("curl.randomness", r.curl.randomness, 0.0f, 1.0f);
    in("curl.spacing_random", r.curl.spacing_random, 0.0f, 1.0f);
    in("curl.flatness", r.curl.flatness, 0.0f, 1.0f);
    in("curl.left_handed", r.curl.left_handed, 0.0f, 1.0f);
    in("curl.start", r.curl.start, 0.0f, 1.0f);
    in("curl.tip", r.curl.tip, 0.0f, 3.0f);
    in("curl.lock_at", r.curl.lock_at, 0.0f, 1.0f);
    in("curl.lock_blend", r.curl.lock_blend, 0.0f, 1.0f);
    in("curl.switchbacks", r.curl.switchbacks, 0.0f, 1.0f);
    in("curl.weight", r.curl.weight, 0.0f, 10.0f);
    in("frizz.amplitude_m", r.frizz.amplitude_m, 0.0f, 0.03f);
    in("frizz.waves_per_m", r.frizz.waves_per_m, 0.0f, 500.0f);
    in("frizz.flyaways", r.frizz.flyaways, 0.0f, 1.0f);
    in("frizz.flyaway_lift_m", r.frizz.flyaway_lift_m, 0.0f, 0.1f);
    in("look.diameter_mm", r.look.diameter_mm, 0.02f, 0.5f);
    in("look.tip_taper", r.look.tip_taper, 0.0f, 1.0f);
    in("look.melanin", r.look.melanin, 0.0f, 1.0f);
    in("look.redness", r.look.redness, 0.0f, 1.0f);
    in("look.melanin_random", r.look.melanin_random, 0.0f, 1.0f);
    in("look.lock_random", r.look.lock_random, 0.0f, 1.0f);
    in("look.tip_lighten", r.look.tip_lighten, 0.0f, 1.0f);
    in("look.roughness", r.look.roughness, 0.05f, 1.0f);
    in("look.specular", r.look.specular, 0.0f, 4.0f);
    in("performance.min_width_px", r.performance.min_width_px, 0.0f, 2.0f);
    if (!bad.empty()) return make_error(ErrorCode::InvalidArgument, "Hair recipe value out of range: " + bad);
    return {};
}

Result<HairGroom> build_hair_groom(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind, const SkinnedMeshData& mesh,
                                   const HairRecipe& r, std::string_view joint) {
    const auto t0 = std::chrono::steady_clock::now();
    if (auto ok = validate_hair_recipe(r); !ok) return std::unexpected(ok.error());
    const auto jt = std::ranges::find_if(joints, [&](const JointDesc& j) { return j.name == joint; });
    if (jt == joints.end() || inverse_bind.size() != joints.size()) {
        return make_error(ErrorCode::NotFound, "Hair: head joint not found.", std::string(joint));
    }
    if (mesh.positions.empty() || mesh.normals.size() != mesh.positions.size() || mesh.joints.size() != mesh.positions.size() ||
        mesh.weights.size() != mesh.positions.size()) {
        return make_error(ErrorCode::InvalidArgument, "Hair: the mesh needs normals, joints and weights.");
    }
    const u32 ji = static_cast<u32>(jt - joints.begin());
    auto head = find_head(mesh, ji, Vec3(glm::inverse(inverse_bind[ji])[3]));
    if (!head) return std::unexpected(head.error());

    if (r.style.over_ears) { // ears laid close to the head (a face preset's ear_out) are still no scalp
        head->ear_side = -0.004f;
        head->ear_top = 0.47f;
        head->ear_front = 0.08f * head->height;
        head->ear_back = 0.28f * head->height;
    }

    HairGroom g;
    g.name = r.name;
    g.joint = std::string(joint);
    g.look = r.look;
    g.performance = r.performance;
    g.scalp_height = head->height;
    g.scalp_middle_z = head->middle.z;
    g.hairline_shift = r.scalp.hairline_shift;
    const std::vector<Follicle> roots = place_follicles(mesh, ji, *head, r.scalp, r.seed, g.qa.scalp_area_m2);
    if (roots.size() < r.scalp.strands) return make_error(ErrorCode::InvalidArgument, "Hair: no room for follicles on this scalp.");
    const u32 count = r.scalp.strands;
    if (r.style.bangs_length_m > 0.0f) {
        head->front = -1e9f;
        for (const Follicle& f : roots) {
            if (std::abs(f.p.x - head->middle.x) < 0.02f) head->front = (std::max)(head->front, f.p.z);
        }
    }

    // The field covers the head and as far down as the hair can hang.
    const f32 longest = (std::max)({r.style.length_top_m, r.style.length_side_m, r.style.length_back_m});
    const f32 scale = head->height / 0.16f;
    const f32 below = (std::min)(longest, r.style.cut_height_m > 0.0f ? r.style.cut_height_m + r.style.cut_random_m : longest) + 0.1f * scale;
    BodySdf body;
    body.build(mesh, Vec3(head->middle.x - 0.27f * scale, head->joint.y - below, head->middle.z - 0.27f * scale),
               Vec3(head->middle.x + 0.27f * scale, head->joint.y + head->height + 0.06f * scale, head->middle.z + 0.27f * scale),
               0.005f * scale);

    BodySdf covered;
    if (r.style.over_ears) {
        covered = body;
        (void)cover_ears(covered, mesh, ji, *head);
    }
    const BodySdf& outer = r.style.over_ears ? covered : body;

    // 1. Growth: every strand's axis (its reach shortened by the curl, which keeps the hair length).
    HairCurlRecipe curl = r.curl;
    const bool curled = curl.shape != "none" && curl.radius_m > 0.0f && curl.turns_per_m > 0.0f;
    const f32 reach = curled ? curl_reach(curl.turns_per_m, curl.radius_m) : 1.0f;
    std::vector<Vec3> axes(static_cast<usize>(count) * kAxisPoints);
    g.strands.resize(count);
    const auto key_of = [&](u32 i) { return curl_hash(r.seed * 0x9E3779B9u ^ i); };
    const auto axis_of = [&](std::vector<Vec3>& v, u32 i) { return std::span<Vec3, kAxisPoints>(v.data() + static_cast<usize>(i) * kAxisPoints, kAxisPoints); };
    parallel_for(count, 64, [&](usize i) {
        const u32 k = key_of(static_cast<u32>(i));
        const f32 len = length_at(*head, r.style, roots[i], k);
        const f32 grown = grow_strand(body, outer, *head, r.style, roots[i], len * reach, k, axis_of(axes, static_cast<u32>(i)));
        g.strands[i].length_m = grown / reach;
        g.strands[i].root_normal = roots[i].n;
    });

    // 2. Locks: a strand converges on the strand at the centre of its scalp cell. The first strands are an
    // even sample of the scalp, so they serve as centres.
    std::vector<Vec3> own_axes;
    const f32 cell = r.clump.size_m;
    const u32 centres = cell > 0.0f ? std::clamp(static_cast<u32>(g.qa.scalp_area_m2 / (cell * cell)), 1u, (std::min)(count, 20000u)) : 0u;
    if (centres > 0u) {
        own_axes = axes;
        const bool jitter_part = r.style.parting_jitter_m > 0.0f, wisps = r.style.bangs_wisps > 0u;
        const f32 part_x = head->middle.x + (r.style.parting == "left" ? r.style.parting_offset_m : r.style.parting == "right" ? -r.style.parting_offset_m : 0.0f);
        const bool parted = r.style.parting != "whorl";
        const bool bangs = r.style.bangs_length_m > 0.0f;
        const auto side_of = [&](u32 v) { return jitter_part ? parting_side(*head, r.style, roots[v], key_of(v)) > 0.0f : roots[v].p.x >= part_x; };
        std::vector<u8> fringe(bangs ? count : 0u, 0);
        for (u32 i = 0; i < fringe.size(); ++i) fringe[i] = in_bangs(*head, r.style, roots[i], key_of(i)) ? 1 : 0;
        std::vector<u32> lead(wisps ? r.style.bangs_wisps : 0u, count); // first strand of each wisp
        for (u32 i = 0; wisps && i < count; ++i) {
            if (fringe[i]) lead[wisp_index(*head, r.style, roots[i], key_of(i))] = (std::min)(lead[wisp_index(*head, r.style, roots[i], key_of(i))], i);
        }
        parallel_for(count, 64, [&](usize i) {
            const u32 k = key_of(static_cast<u32>(i));
            u32 best = 0;
            f32 best_d = 1e9f;
            const Vec3 jitter = wander(k, 0.0f) * (0.35f * cell); // ragged cell borders
            for (u32 c = 0; c < centres; ++c) {
                const Vec3 d = roots[i].p + jitter - roots[c].p;
                f32 d2 = glm::dot(d, d);
                if (parted && !(bangs && fringe[i]) && side_of(static_cast<u32>(i)) != side_of(c)) d2 += 1.0f;
                if (bangs && fringe[i] != fringe[c]) d2 += 1.0f;
                if (d2 < best_d) {
                    best_d = d2;
                    best = c;
                }
            }
            if (i < centres) best = static_cast<u32>(i);
            if (wisps && fringe[i]) { // a wisp is grown as one lock already
                g.strands[i].clump = lead[wisp_index(*head, r.style, roots[i], k)];
                return;
            }
            g.strands[i].clump = best;
            if (best == i) return;
            const bool stray = curl_unit(k, 0xE1u) < r.frizz.flyaways;
            const f32 strength = r.clump.strength * (1.0f - r.clump.random * curl_unit(k, 0xE2u)) * (stray ? 0.25f : 1.0f);
            const auto a = axis_of(axes, static_cast<u32>(i));
            const std::span<const Vec3> centre(own_axes.data() + static_cast<usize>(best) * kAxisPoints, kAxisPoints);
            const f32 ratio = g.strands[i].length_m / (std::max)(g.strands[best].length_m, 1e-4f);
            const Vec3 past = (centre[kAxisPoints - 1] - centre[kAxisPoints - 2]) * static_cast<f32>(kAxisPoints - 1u);
            for (u32 q = 1; q < kAxisPoints; ++q) {
                const f32 t = static_cast<f32>(q) / static_cast<f32>(kAxisPoints - 1u);
                const f32 tc = t * ratio;
                const Vec3 c = sample(centre, tc) + past * (std::max)(0.0f, tc - 1.0f);
                a[q] += (c - a[q]) * (strength * smooth((t - r.clump.start) / (1.0f - r.clump.start)));
            }
        });
    }

    const auto gathered = [&](usize i) { return r.style.bangs_wisps > 0u && in_bangs(*head, r.style, roots[i], key_of(static_cast<u32>(i))); };

    // 3. Points: enough for 8 a turn (a polyline of a helix keeps its look) and 11 mm on straight hair.
    f32 max_len = 0.0f;
    for (const auto& s : g.strands) max_len = (std::max)(max_len, s.length_m);
    const f32 turns = curled ? curl.turns_per_m * max_len * (1.0f + 0.5f * curl.randomness) : 0.0f;
    u32 n = r.points != 0u ? r.points : static_cast<u32>(std::ceil((std::max)(turns * 8.0f, max_len / 0.011f))) + 1u;
    n = r.points != 0u ? n : std::clamp((n + 3u) / 4u * 4u, 12u, 128u);
    n = (std::min)(n, (std::max)(8u, kMaxTotalPoints / count));
    g.points = n;
    g.positions.resize(static_cast<usize>(count) * n);
    std::vector<f32> made_turns(count, 0.0f), length_error(count, 0.0f), deepest(count, 0.0f);
    std::vector<u32> inside(count, 0u);
    parallel_for(count, 64, [&](usize i) {
        const u32 k = key_of(static_cast<u32>(i));
        HairStrandInfo& s = g.strands[i];
        const std::span<Vec3> p(g.positions.data() + i * n, n);
        const std::span<const Vec3> axis = axis_of(axes, static_cast<u32>(i));
        for (u32 q = 0; q < n; ++q) p[q] = sample(axis, static_cast<f32>(q) / static_cast<f32>(n - 1u));
        if (curled) {
            const bool wisp = gathered(i); // waves with its wisp, but keeps its own place in it
            const CurlDraw mine = draw_of(wisp ? key_of(s.clump) : k);
            const CurlDraw locks = draw_of(key_of(s.clump) ^ 0x10CCu);
            const bool together = curl.by_clump && centres > 0u && !wisp;
            const std::span<const Vec3> about = together ? std::span<const Vec3>(axis_of(axes, s.clump)) : axis;
            made_turns[i] = apply_curl(curl, about, together ? roots[s.clump].n : s.root_normal, mine, together ? &locks : nullptr, p);
        }
        f32 len = 0.0f;
        for (u32 q = 1; q < n; ++q) len += glm::length(p[q] - p[q - 1]);
        length_error[i] = std::abs(len / (std::max)(s.length_m, 1e-4f) - 1.0f);
        const bool stray = curl_unit(k, 0xE1u) < r.frizz.flyaways;
        const f32 lift = stray ? r.frizz.flyaway_lift_m * curl_unit(k, 0xE3u) : 0.0f;
        for (u32 q = 1; q < n; ++q) {
            const f32 t = static_cast<f32>(q) / static_cast<f32>(n - 1u);
            const f32 grow = smooth(t * 3.0f);
            p[q] += wander(k, t * s.length_m * r.frizz.waves_per_m + 7.0f * curl_unit(k, 0xE4u)) * (r.frizz.amplitude_m * (gathered(i) ? 0.45f : 1.0f) * grow * (stray ? 2.5f : 1.0f));
            if (lift > 0.0f) p[q] += body.gradient(p[q]) * (lift * t * t);
            for (int pass = 0; pass < 2; ++pass) { // seated on the skin after locks and curls
                const f32 h = body.distance(p[q]);
                if (h >= r.style.clearance_m) break;
                p[q] += body.gradient(p[q]) * (r.style.clearance_m - h);
            }
            const f32 h = body.distance(p[q]);
            inside[i] += h < -0.001f ? 1u : 0u;
            deepest[i] = (std::max)(deepest[i], -h);
        }
        const f32 pigment = r.look.melanin + r.look.melanin_random * (2.0f * curl_unit(k, 0xF1u) - 1.0f) +
                            r.look.lock_random * (2.0f * curl_unit(key_of(s.clump), 0xF2u) - 1.0f);
        s.color = fibre_color(pigment, r.look.redness);
        s.width_scale = 0.8f + 0.4f * curl_unit(k, 0xF3u);
    });

    g.bounds_min = Vec3(1e9f);
    g.bounds_max = Vec3(-1e9f);
    for (const Vec3& p : g.positions) {
        g.bounds_min = glm::min(g.bounds_min, p);
        g.bounds_max = glm::max(g.bounds_max, p);
    }
    g.volume = build_volume(g, body);

    HairQa& qa = g.qa;
    qa.strands = count;
    qa.points = count * n;
    qa.clumps = centres;
    qa.follicles_per_cm2 = static_cast<f32>(count) / (std::max)(qa.scalp_area_m2 * 1.0e4f, 1e-3f);
    qa.length_max_m = max_len;
    f64 sum = 0.0, sum_turns = 0.0;
    u64 in_body = 0;
    for (u32 i = 0; i < count; ++i) {
        sum += static_cast<f64>(g.strands[i].length_m);
        sum_turns += static_cast<f64>(made_turns[i]);
        in_body += inside[i];
        qa.inside_body_max_m = (std::max)(qa.inside_body_max_m, deepest[i]);
        qa.root_offset_max_m = (std::max)(qa.root_offset_max_m, std::abs(body.distance(roots[i].p)));
    }
    qa.length_mean_m = static_cast<f32>(sum / count);
    qa.curl_turns_mean = static_cast<f32>(sum_turns / count);
    qa.inside_body_pct = 100.0f * static_cast<f32>(in_body) / static_cast<f32>(qa.points);
    const auto p99 = length_error.begin() + static_cast<std::ptrdiff_t>(count * 99ull / 100ull);
    std::nth_element(length_error.begin(), p99, length_error.end());
    qa.length_error_p99 = *p99;
    qa.build_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
    qa.passed = qa.inside_body_pct < 0.5f && qa.root_offset_max_m < 0.004f && qa.length_error_p99 < 0.5f;
    return g;
}

HairShadowProxy make_hair_shadow_proxy(const HairGroom& g, u32 max_strands) {
    HairShadowProxy out;
    const u32 count = (std::min)(static_cast<u32>(g.strands.size()), (std::max)(max_strands, 1u));
    if (count == 0u || g.points < 2u) return out;
    constexpr u32 kSamples = 8;
    // Each ribbon stands for strands/count hairs: as wide as they are together, at most 6 mm.
    const f32 width = std::clamp(g.look.diameter_mm * 1e-3f * static_cast<f32>(g.strands.size()) / static_cast<f32>(count), 0.001f, 0.006f);
    for (u32 i = 0; i < count; ++i) {
        const std::span<const Vec3> p(g.positions.data() + static_cast<usize>(i) * g.points, g.points);
        const u32 first = static_cast<u32>(out.positions.size());
        for (u32 k = 0; k < kSamples; ++k) {
            const u32 q = k * (g.points - 1u) / (kSamples - 1u);
            const Vec3 t = unit(p[(std::min)(q + 1u, g.points - 1u)] - p[q > 0u ? q - 1u : 0u], Vec3(0.0f, -1.0f, 0.0f));
            const Vec3 a = unit(glm::cross(t, g.strands[i].root_normal), Vec3(1.0f, 0.0f, 0.0f));
            const f32 half = 0.5f * width * (k + 1u == kSamples ? 0.3f : 1.0f);
            for (const Vec3& off : {a * half, a * -half}) out.positions.push_back(p[q] + off);
            if (k + 1u < kSamples) {
                const u32 v = first + 2u * k;
                out.indices.insert(out.indices.end(), {v, v + 1u, v + 2u, v + 2u, v + 1u, v + 3u});
            }
        }
    }
    return out;
}

std::string to_json(const HairQa& qa) {
    std::string out;
    (void)glz::write<glz::opts{.prettify = true}>(qa, out);
    return out;
}

} // namespace yr::animation
