// Terrain recipe height operations (terrain.generate): validation, noise, mountains, flatten,
// basins, paths, smoothing, thermal erosion and the .r16 encoding. Hydraulic erosion lives in
// terrain_gen_erode.cpp, the splat / macro maps in terrain_gen_maps.cpp.
#include "terrain_gen_internal.hpp"

#include <span>
#include <string_view>

namespace yr::asset {

namespace {

using namespace terrain_gen_detail;

constexpr std::array<std::string_view, 8> kOpTypes{"noise", "mountain", "erode", "thermal",
                                                   "smooth", "flatten", "basin", "path"};

[[nodiscard]] bool finite_all(std::initializer_list<f32> values) {
    return std::ranges::all_of(values, [](f32 v) { return std::isfinite(v); });
}

[[nodiscard]] Result<void> check_spec(const TerrainGenSpec& s) {
    if (s.width < 2 || s.height < 2 || s.width > kTerrainGenMaxSamples || s.height > kTerrainGenMaxSamples) {
        return make_error(ErrorCode::InvalidArgument,
                          "terrain width / height must be 2.." + std::to_string(kTerrainGenMaxSamples) + " samples.");
    }
    if (!(s.sample_spacing_m > 0.0f) || !finite_all({s.sample_spacing_m, s.origin[0], s.origin[1], s.base_height_m})) {
        return make_error(ErrorCode::InvalidArgument, "terrain sample_spacing_m must be > 0 and origin finite.");
    }
    if (s.ops.size() > kTerrainGenMaxOps || s.layers.size() > kTerrainGenMaxLayers) {
        return make_error(ErrorCode::InvalidArgument, "terrain recipe has too many ops (max " +
                                                          std::to_string(kTerrainGenMaxOps) + ") or layers (max " +
                                                          std::to_string(kTerrainGenMaxLayers) + ").");
    }
    if (s.map_size > 8192u) {
        return make_error(ErrorCode::InvalidArgument, "terrain map_size must be <= 8192.");
    }
    for (usize i = 0; i < s.ops.size(); ++i) {
        const TerrainGenOp& op = s.ops[i];
        const std::string where = "terrain op " + std::to_string(i) + " ('" + op.type + "')";
        if (std::ranges::find(kOpTypes, op.type) == kOpTypes.end()) {
            return make_error(ErrorCode::InvalidArgument,
                              where + ": type must be noise, mountain, erode, thermal, smooth, flatten, basin or path.");
        }
        if (!finite_all({op.center[0], op.center[1], op.inner_m, op.outer_m, op.amplitude_m, op.feature_size_m,
                         op.persistence, op.lacunarity, op.ridged, op.warp_m, op.bias, op.radius_m, op.height_m, op.falloff_m,
                         op.depth_m, op.width_m, op.erosion, op.deposition, op.evaporation, op.inertia, op.capacity,
                         op.talus_deg}) ||
            !std::isfinite(op.outside_blend_m) ||
            std::ranges::any_of(op.points, [](const auto& p) { return !finite_all({p[0], p[1]}); }) ||
            op.outside.size() > 16u ||
            std::ranges::any_of(op.outside, [](const auto& poly) {
                return poly.size() < 3u || poly.size() > 256u ||
                       std::ranges::any_of(poly, [](const auto& p) { return !finite_all({p[0], p[1]}); });
            })) {
            return make_error(ErrorCode::InvalidArgument, where + ": every number must be finite.");
        }
        if (op.octaves > 12u || op.points.size() > 1024u || op.iterations > 1000u || op.max_steps > 1024u ||
            op.droplets > kTerrainGenMaxDroplets) {
            return make_error(ErrorCode::InvalidArgument,
                              where + ": octaves <= 12, points <= 1024, iterations <= 1000, max_steps <= 1024, "
                                      "droplets <= " + std::to_string(kTerrainGenMaxDroplets) + ".");
        }
        if (((op.type == "noise" || op.type == "mountain") || op.warp_m != 0.0f) && !(op.feature_size_m > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, where + ": feature_size_m must be > 0.");
        }
        if (op.type == "mountain" && !(op.radius_m > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, where + ": radius_m must be > 0.");
        }
        if ((op.type == "flatten" || op.type == "basin") && op.points.size() < 3u && !(op.radius_m > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, where + ": needs a points polygon (>= 3) or radius_m > 0.");
        }
        if (op.type == "path" && (op.points.size() < 2u || !(op.width_m > 0.0f))) {
            return make_error(ErrorCode::InvalidArgument, where + ": needs >= 2 points and width_m > 0.");
        }
    }
    for (const TerrainLayerRule& r : s.layers) {
        for (const auto* regions : {&r.inside, &r.outside}) {
            if (regions->size() > 16u ||
                std::ranges::any_of(*regions, [](const auto& poly) {
                    return poly.size() < 3u || poly.size() > 256u ||
                           std::ranges::any_of(poly, [](const auto& p) { return !finite_all({p[0], p[1]}); });
                })) {
                return make_error(ErrorCode::InvalidArgument,
                                  "terrain layer rule inside / outside: at most 16 polygons of 3-256 finite points.");
            }
        }
        if (r.layer > 7u || !std::isfinite(r.region_blend_m) || !finite_all({r.weight, r.height_blend_m, r.min_slope_deg, r.max_slope_deg, r.slope_blend_deg,
                                         r.min_distance_m, r.distance_blend_m, r.flow, r.noise, r.noise_size_m,
                                         r.color[0], r.color[1], r.color[2], r.color_noise, r.color_noise_size_m,
                                         r.bump_m, r.bump_size_m}) ||
            !(r.noise_size_m > 0.0f) || !(r.color_noise_size_m > 0.0f) || !(r.bump_size_m > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument,
                              "terrain layer rule: layer must be 0-7, numbers finite and *_size_m > 0.");
        }
    }
    return {};
}

/// Lake-mask factor of TerrainGenOp::outside at (x, z): 0 inside a polygon, 1 past outside_blend_m.
[[nodiscard]] f32 outside_factor(const TerrainGenOp& op, f32 x, f32 z) {
    f32 f = 1.0f;
    for (const auto& poly : op.outside) {
        const f32 sd = polygon_signed_distance(poly, x, z);
        f = std::min(f, sd <= 0.0f ? 0.0f : smooth01(sd / std::max(op.outside_blend_m, 1e-3f)));
    }
    return f;
}

struct Segment {
    f32 dist = 0.0f; ///< distance to the polyline
    usize seg = 0;   ///< closest segment
    f32 t = 0.0f;    ///< parameter along it
};

[[nodiscard]] Segment polyline_distance(std::span<const std::array<f32, 2>> pts, f32 x, f32 z) {
    Segment best{.dist = std::numeric_limits<f32>::max()};
    for (usize i = 0; i + 1 < pts.size(); ++i) {
        const f32 ax = pts[i][0], az = pts[i][1];
        const f32 bx = pts[i + 1][0] - ax, bz = pts[i + 1][1] - az;
        const f32 len2 = bx * bx + bz * bz;
        const f32 t = len2 > 0.0f ? saturate(((x - ax) * bx + (z - az) * bz) / len2) : 0.0f;
        const f32 d = std::hypot(x - (ax + bx * t), z - (az + bz * t));
        if (d < best.dist) best = {.dist = d, .seg = i, .t = t};
    }
    return best;
}

/// Signed distance to the polygon (negative inside, even-odd rule) or to the radius circle,
/// roughened by warp_m of noise at feature_size_m.
[[nodiscard]] f32 region_distance(const TerrainGenOp& op, f32 x, f32 z, u32 seed = 0) {
    const f32 d = op.points.size() < 3u ? std::hypot(x - op.center[0], z - op.center[1]) - op.radius_m
                                        : polygon_signed_distance(op.points, x, z);
    if (op.warp_m == 0.0f) return d;
    const f32 inv = 1.0f / op.feature_size_m;
    return d + op.warp_m * fbm(x * inv, z * inv, 4, 0.5f, 2.0f, 0.0f, seed + 53u);
}

/// Sample-index box of world XZ [lo, hi] (clamped; empty when outside).
struct Box {
    u32 x0 = 0, x1 = 0, z0 = 0, z1 = 0; // inclusive-exclusive
};

[[nodiscard]] Box sample_box(const TerrainHeightField& f, f32 lox, f32 loz, f32 hix, f32 hiz) {
    auto to = [&](f32 w, f32 o, u32 n, bool up) {
        const f32 s = (w - o) / f.sample_spacing_m;
        const f32 c = up ? std::ceil(s) + 1.0f : std::floor(s);
        return static_cast<u32>(std::clamp(c, 0.0f, static_cast<f32>(n)));
    };
    return {to(lox, f.origin[0], f.width, false), to(hix, f.origin[0], f.width, true),
            to(loz, f.origin[1], f.height, false), to(hiz, f.origin[1], f.height, true)};
}

[[nodiscard]] Box op_box(const TerrainHeightField& f, const TerrainGenOp& op, f32 margin) {
    if (op.points.empty()) {
        const f32 r = op.radius_m + margin;
        return sample_box(f, op.center[0] - r, op.center[1] - r, op.center[0] + r, op.center[1] + r);
    }
    f32 lox = op.points[0][0], hix = lox, loz = op.points[0][1], hiz = loz;
    for (const auto& p : op.points) {
        lox = std::min(lox, p[0]);
        hix = std::max(hix, p[0]);
        loz = std::min(loz, p[1]);
        hiz = std::max(hiz, p[1]);
    }
    return sample_box(f, lox - margin, loz - margin, hix + margin, hiz + margin);
}

/// fn(x, z, h&) over the samples of `box` (row-parallel).
template <class Fn>
void for_box(TerrainHeightField& f, const Box& box, Fn&& fn) {
    if (box.x1 <= box.x0 || box.z1 <= box.z0) return;
    parallel_rows(box.z1 - box.z0, [&](u32 r) {
        const u32 z = box.z0 + r;
        const f32 wz = f.origin[1] + static_cast<f32>(z) * f.sample_spacing_m;
        for (u32 x = box.x0; x < box.x1; ++x) {
            fn(f.origin[0] + static_cast<f32>(x) * f.sample_spacing_m, wz, f.heights[static_cast<usize>(z) * f.width + x]);
        }
    });
}

[[nodiscard]] Box full_box(const TerrainHeightField& f) {
    return {0, f.width, 0, f.height};
}

void apply_noise(TerrainHeightField& f, const TerrainGenOp& op, u32 seed) {
    const f32 inv = 1.0f / op.feature_size_m;
    for_box(f, full_box(f), [&](f32 x, f32 z, f32& h) {
        const f32 ramp = distance_ramp(op, x, z) * outside_factor(op, x, z);
        if (ramp <= 0.0f) return;
        f32 px = x * inv, pz = z * inv;
        if (op.warp_m != 0.0f) {
            const f32 w = op.warp_m * inv;
            px += w * fbm(px * 0.5f + 5.2f, pz * 0.5f + 1.3f, 3, 0.5f, 2.0f, 0.0f, seed + 77u);
            pz += w * fbm(px * 0.5f + 9.7f, pz * 0.5f + 2.8f, 3, 0.5f, 2.0f, 0.0f, seed + 91u);
        }
        h += op.amplitude_m * ramp * (fbm(px, pz, op.octaves, op.persistence, op.lacunarity, op.ridged, seed) + op.bias);
    });
}

void apply_mountain(TerrainHeightField& f, const TerrainGenOp& op, u32 seed) {
    const f32 inv = 1.0f / op.feature_size_m;
    const Box box = op_box(f, op, op.radius_m + std::abs(op.warp_m));
    for_box(f, box, [&](f32 x, f32 z, f32& h) {
        f32 d = op.points.size() >= 2u ? polyline_distance(op.points, x, z).dist
                                       : std::hypot(x - op.center[0], z - op.center[1]);
        if (op.warp_m != 0.0f) d += op.warp_m * fbm(x * inv * 0.5f, z * inv * 0.5f, 3, 0.5f, 2.0f, 0.0f, seed + 31u);
        const f32 bell = smooth01(1.0f - d / op.radius_m) * outside_factor(op, x, z);
        if (bell <= 0.0f) return;
        f32 shape = 1.0f;
        if (op.ridged > 0.0f) {
            const f32 crest = 0.5f + 0.5f * fbm(x * inv, z * inv, std::max(op.octaves, 1u), op.persistence,
                                                 op.lacunarity, 1.0f, seed);
            shape = 1.0f - op.ridged + op.ridged * crest;
        }
        h += op.height_m * bell * shape;
    });
}

void apply_flatten(TerrainHeightField& f, const TerrainGenOp& op, u32 seed) {
    const f32 falloff = std::max(op.falloff_m, 0.0f);
    for_box(f, op_box(f, op, falloff + std::abs(op.warp_m)), [&](f32 x, f32 z, f32& h) {
        const f32 sd = region_distance(op, x, z, seed);
        const f32 w = sd <= 0.0f ? 1.0f : (falloff > 0.0f ? 1.0f - smooth01(sd / falloff) : 0.0f);
        h += (op.height_m - h) * w;
    });
}

void apply_basin(TerrainHeightField& f, const TerrainGenOp& op, u32 seed) {
    const f32 falloff = std::max(op.falloff_m, 1e-3f);
    const f32 shore = std::max(op.width_m, 0.0f);
    for_box(f, op_box(f, op, shore + std::abs(op.warp_m)), [&](f32 x, f32 z, f32& h) {
        const f32 sd = region_distance(op, x, z, seed);
        if (sd <= 0.0f) {
            h = std::min(h, op.height_m - op.depth_m * smooth01(-sd / falloff));
        } else if (sd < shore) {
            const f32 s = sd / shore;
            h += (op.height_m - h) * (1.0f - s) * (1.0f - s);
        }
    });
}

void apply_path(TerrainHeightField& f, const TerrainGenOp& op) {
    // The line's own height at its points (before this op), linearly between them.
    std::vector<f32> point_h;
    for (const auto& p : op.points) {
        point_h.push_back(bilinear(f.heights, f.width, f.height, (p[0] - f.origin[0]) / f.sample_spacing_m,
                                   (p[1] - f.origin[1]) / f.sample_spacing_m));
    }
    const f32 half = op.width_m * 0.5f;
    const f32 falloff = std::max(op.falloff_m, 0.0f);
    for_box(f, op_box(f, op, half + falloff), [&](f32 x, f32 z, f32& h) {
        const Segment s = polyline_distance(op.points, x, z);
        const f32 d = s.dist - half;
        const f32 w = d <= 0.0f ? 1.0f : (falloff > 0.0f ? 1.0f - smooth01(d / falloff) : 0.0f);
        if (w <= 0.0f) return;
        const f32 target = point_h[s.seg] + (point_h[s.seg + 1] - point_h[s.seg]) * s.t - op.depth_m;
        h += (target - h) * w;
    });
}

void apply_smooth(TerrainHeightField& f, const TerrainGenOp& op) {
    const u32 w = f.width, hgt = f.height;
    std::vector<f32> next(f.heights.size());
    for (u32 it = 0; it < std::max(op.iterations, 1u); ++it) {
        parallel_rows(hgt, [&](u32 z) {
            for (u32 x = 0; x < w; ++x) {
                const usize i = static_cast<usize>(z) * w + x;
                f32 weight = 1.0f;
                if (op.radius_m > 0.0f) {
                    const f32 wx = f.origin[0] + static_cast<f32>(x) * f.sample_spacing_m;
                    const f32 wz = f.origin[1] + static_cast<f32>(z) * f.sample_spacing_m;
                    const f32 d = std::hypot(wx - op.center[0], wz - op.center[1]) - op.radius_m;
                    weight = d <= 0.0f ? 1.0f : (op.falloff_m > 0.0f ? 1.0f - smooth01(d / op.falloff_m) : 0.0f);
                }
                if (weight <= 0.0f) {
                    next[i] = f.heights[i];
                    continue;
                }
                f32 sum = 0.0f;
                for (i32 dz = -1; dz <= 1; ++dz) {
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const u32 sx = static_cast<u32>(std::clamp(static_cast<i32>(x) + dx, 0, static_cast<i32>(w) - 1));
                        const u32 sz = static_cast<u32>(std::clamp(static_cast<i32>(z) + dz, 0, static_cast<i32>(hgt) - 1));
                        sum += f.heights[static_cast<usize>(sz) * w + sx];
                    }
                }
                next[i] = f.heights[i] + (sum / 9.0f - f.heights[i]) * weight;
            }
        });
        f.heights.swap(next);
    }
}

/// Mass-conserving talus relaxation: each neighbor pair steeper than talus_deg exchanges 1/8 of
/// the excess per iteration.
void apply_thermal(TerrainHeightField& f, const TerrainGenOp& op) {
    const u32 w = f.width, hgt = f.height;
    const f32 talus = std::tan(std::clamp(op.talus_deg, 1.0f, 89.0f) * 0.017453292f) * f.sample_spacing_m;
    std::vector<f32> next(f.heights.size());
    for (u32 it = 0; it < op.iterations; ++it) {
        parallel_rows(hgt, [&](u32 z) {
            for (u32 x = 0; x < w; ++x) {
                const usize i = static_cast<usize>(z) * w + x;
                const f32 hi = f.heights[i];
                f32 delta = 0.0f;
                auto pair = [&](usize j) {
                    const f32 d = f.heights[j] - hi;
                    if (d > talus) delta += 0.125f * (d - talus);
                    else if (-d > talus) delta -= 0.125f * (-d - talus);
                };
                if (x > 0) pair(i - 1);
                if (x + 1 < w) pair(i + 1);
                if (z > 0) pair(i - w);
                if (z + 1 < hgt) pair(i + w);
                next[i] = hi + delta;
            }
        });
        f.heights.swap(next);
    }
}

} // namespace

Result<TerrainHeightField> generate_terrain_heights(const TerrainGenSpec& spec) {
    if (auto r = check_spec(spec); !r) return std::unexpected(r.error());
    TerrainHeightField f{.width = spec.width,
                         .height = spec.height,
                         .sample_spacing_m = spec.sample_spacing_m,
                         .origin = spec.origin};
    const usize n = static_cast<usize>(spec.width) * spec.height;
    f.heights.assign(n, spec.base_height_m);
    f.flow.assign(n, 0.0f);
    for (usize i = 0; i < spec.ops.size(); ++i) {
        const TerrainGenOp& op = spec.ops[i];
        const u32 seed = spec.seed * 7919u + static_cast<u32>(i) * 104729u;
        if (op.type == "noise") apply_noise(f, op, seed);
        else if (op.type == "mountain") apply_mountain(f, op, seed);
        else if (op.type == "erode") erode(f, op, seed);
        else if (op.type == "thermal") apply_thermal(f, op);
        else if (op.type == "smooth") apply_smooth(f, op);
        else if (op.type == "flatten") apply_flatten(f, op, seed);
        else if (op.type == "basin") apply_basin(f, op, seed);
        else if (op.type == "path") apply_path(f, op);
    }
    // Flow: log-compressed visit counts, 0..1.
    const f32 max_flow = *std::ranges::max_element(f.flow);
    if (max_flow > 0.0f) {
        const f32 inv = 1.0f / std::log1p(max_flow);
        for (f32& v : f.flow) v = std::log1p(v) * inv;
    }
    const auto [lo, hi] = std::ranges::minmax_element(f.heights);
    f.min_height_m = *lo;
    f.max_height_m = *hi;
    if (!std::isfinite(f.min_height_m) || !std::isfinite(f.max_height_m)) {
        return make_error(ErrorCode::InvalidArgument, "terrain recipe produced non-finite heights.");
    }
    return f;
}

TerrainR16 encode_terrain_r16(const TerrainHeightField& field) {
    TerrainR16 out;
    out.height_offset = field.min_height_m;
    out.height_scale = std::max(field.max_height_m - field.min_height_m, 1e-3f);
    out.bytes.resize(field.heights.size() * 2u);
    const f32 inv = 1.0f / out.height_scale;
    for (usize i = 0; i < field.heights.size(); ++i) {
        const f32 t = saturate((field.heights[i] - out.height_offset) * inv);
        const u32 q = static_cast<u32>(std::lround(t * 65535.0f));
        out.bytes[2 * i] = static_cast<u8>(q & 0xffu);
        out.bytes[2 * i + 1] = static_cast<u8>(q >> 8u);
    }
    return out;
}

} // namespace yr::asset
