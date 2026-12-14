// Terrain recipe maps (terrain.generate): splat weights and far-field macro albedo from the layer
// rules (height / slope / distance / flow / noise windows), a hollow AO folded into the albedo, a
// canopy detail normal from the rules' bump noise, and a shaded relief preview.
#include "terrain_gen_internal.hpp"

namespace yr::asset {

namespace {

using namespace terrain_gen_detail;

[[nodiscard]] f32 srgb_to_linear(f32 c) noexcept {
    c = saturate(c);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] u8 linear_to_srgb8(f32 c) noexcept {
    c = saturate(c);
    const f32 s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::lround(saturate(s) * 255.0f));
}

[[nodiscard]] u8 unorm8(f32 v) noexcept {
    return static_cast<u8>(std::lround(saturate(v) * 255.0f));
}

/// Separable box blur (radius in texels, clamped edges) of an n x n grid.
[[nodiscard]] std::vector<f32> box_blur(const std::vector<f32>& src, u32 n, u32 radius) {
    std::vector<f32> tmp(src.size());
    std::vector<f32> out(src.size());
    const i32 r = static_cast<i32>(radius);
    const i32 last = static_cast<i32>(n) - 1;
    const f32 inv = 1.0f / static_cast<f32>(2 * r + 1);
    parallel_rows(n, [&](u32 z) {
        const usize row = static_cast<usize>(z) * n;
        f32 sum = 0.0f;
        for (i32 k = -r; k <= r; ++k) sum += src[row + static_cast<usize>(std::clamp(k, 0, last))];
        for (i32 x = 0; x <= last; ++x) {
            tmp[row + static_cast<usize>(x)] = sum * inv;
            sum += src[row + static_cast<usize>(std::min(x + r + 1, last))] -
                   src[row + static_cast<usize>(std::max(x - r, 0))];
        }
    });
    parallel_rows(n, [&](u32 x) {
        f32 sum = 0.0f;
        for (i32 k = -r; k <= r; ++k) sum += tmp[static_cast<usize>(std::clamp(k, 0, last)) * n + x];
        for (i32 z = 0; z <= last; ++z) {
            out[static_cast<usize>(z) * n + x] = sum * inv;
            sum += tmp[static_cast<usize>(std::min(z + r + 1, last)) * n + x] -
                   tmp[static_cast<usize>(std::max(z - r, 0)) * n + x];
        }
    });
    return out;
}

} // namespace

Result<TerrainMaps> build_terrain_maps(const TerrainGenSpec& spec, const TerrainHeightField& f, u32 preview_size) {
    if (f.width < 2 || f.height < 2 || f.heights.size() != static_cast<usize>(f.width) * f.height) {
        return make_error(ErrorCode::InvalidArgument, "terrain maps need a generated height field.");
    }
    const u32 n = spec.map_size != 0u ? spec.map_size : std::min(f.width, 4096u);
    if (n < 2u || n > 8192u || preview_size > 2048u) {
        return make_error(ErrorCode::InvalidArgument, "terrain map_size must be 2..8192 and preview <= 2048.");
    }
    const f32 extent_x = static_cast<f32>(f.width - 1u) * f.sample_spacing_m;
    const f32 extent_z = static_cast<f32>(f.height - 1u) * f.sample_spacing_m;
    const f32 texel_x = extent_x / static_cast<f32>(n);
    const f32 texel_z = extent_z / static_cast<f32>(n);
    const usize count = static_cast<usize>(n) * n;
    auto sample_coord = [&](f32 world, f32 origin) { return (world - origin) / f.sample_spacing_m; };

    // Heights on the map grid, then the hollow AO from their ao_radius_m average.
    std::vector<f32> hmap(count);
    parallel_rows(n, [&](u32 j) {
        for (u32 i = 0; i < n; ++i) {
            const f32 wx = f.origin[0] + (static_cast<f32>(i) + 0.5f) * texel_x;
            const f32 wz = f.origin[1] + (static_cast<f32>(j) + 0.5f) * texel_z;
            hmap[static_cast<usize>(j) * n + i] =
                bilinear(f.heights, f.width, f.height, sample_coord(wx, f.origin[0]), sample_coord(wz, f.origin[1]));
        }
    });
    std::vector<f32> ao(count, 1.0f);
    if (spec.ao_strength > 0.0f) {
        const u32 radius = std::clamp(static_cast<u32>(spec.ao_radius_m / std::max(texel_x, 1e-3f)), 1u, n / 2u);
        const std::vector<f32> avg = box_blur(hmap, n, radius);
        const f32 depth = std::max(spec.ao_depth_m, 1e-3f);
        for (usize k = 0; k < count; ++k) {
            ao[k] = 1.0f - saturate(spec.ao_strength) * smooth01((avg[k] - hmap[k]) / depth);
        }
    }

    TerrainMaps maps;
    const bool two_maps = std::ranges::any_of(spec.layers, [](const TerrainLayerRule& r) { return r.layer >= 4u; });
    maps.splatmaps.resize(two_maps ? 2u : 1u);
    for (ImageRgba8& s : maps.splatmaps) s = {n, n, std::vector<u8>(count * 4u, 0u)};
    maps.macro_albedo = {n, n, std::vector<u8>(count * 4u, 255u)};
    maps.macro_normal = {n, n, std::vector<u8>(count * 4u, 255u)};
    std::vector<std::array<f32, 3>> rule_linear;
    for (const TerrainLayerRule& r : spec.layers) {
        rule_linear.push_back({srgb_to_linear(r.color[0]), srgb_to_linear(r.color[1]), srgb_to_linear(r.color[2])});
    }
    std::vector<std::array<f64, 8>> row_coverage(n);
    std::vector<f32> shade(count, 1.0f);

    parallel_rows(n, [&](u32 j) {
        std::vector<f32> rule_w(spec.layers.size());
        for (u32 i = 0; i < n; ++i) {
            const usize k = static_cast<usize>(j) * n + i;
            const f32 wx = f.origin[0] + (static_cast<f32>(i) + 0.5f) * texel_x;
            const f32 wz = f.origin[1] + (static_cast<f32>(j) + 0.5f) * texel_z;
            const f32 sx = sample_coord(wx, f.origin[0]);
            const f32 sz = sample_coord(wz, f.origin[1]);
            const f32 h = hmap[k];
            const f32 gx = (bilinear(f.heights, f.width, f.height, sx + 1.0f, sz) -
                            bilinear(f.heights, f.width, f.height, sx - 1.0f, sz)) / (2.0f * f.sample_spacing_m);
            const f32 gz = (bilinear(f.heights, f.width, f.height, sx, sz + 1.0f) -
                            bilinear(f.heights, f.width, f.height, sx, sz - 1.0f)) / (2.0f * f.sample_spacing_m);
            const f32 slope_deg = std::atan(std::sqrt(gx * gx + gz * gz)) * 57.29578f;
            const f32 flow = f.flow.empty() ? 0.0f : bilinear(f.flow, f.width, f.height, sx, sz);
            const f32 dist = std::hypot(wx - spec.center[0], wz - spec.center[1]);
            // Lambert relief for the preview (light from the north-west, 45 degrees up).
            shade[k] = saturate((-gx * -0.5f + 1.0f * 0.7071f + -gz * -0.5f) / std::sqrt(gx * gx + 1.0f + gz * gz));

            f32 total = 0.0f;
            for (usize r = 0; r < spec.layers.size(); ++r) {
                const TerrainLayerRule& rule = spec.layers[r];
                f32 w = std::max(rule.weight, 0.0f) * window(h, rule.min_height_m, rule.max_height_m, rule.height_blend_m) *
                        window(slope_deg, rule.min_slope_deg, rule.max_slope_deg, rule.slope_blend_deg) *
                        window(dist, rule.min_distance_m, rule.max_distance_m, rule.distance_blend_m);
                if (w > 0.0f && !rule.inside.empty()) {
                    f32 best = std::numeric_limits<f32>::max();
                    for (const auto& poly : rule.inside) best = std::min(best, polygon_signed_distance(poly, wx, wz));
                    w *= 1.0f - smooth01(best / std::max(rule.region_blend_m, 1e-3f) + 0.5f);
                }
                for (const auto& poly : rule.outside) {
                    if (w <= 0.0f) break;
                    w *= smooth01(polygon_signed_distance(poly, wx, wz) / std::max(rule.region_blend_m, 1e-3f) + 0.5f);
                }
                if (rule.flow > 0.0f) w *= 1.0f + (flow - 1.0f) * saturate(rule.flow);
                else if (rule.flow < 0.0f) w *= 1.0f - flow * saturate(-rule.flow);
                if (w > 0.0f && rule.noise > 0.0f) {
                    const f32 nz = fbm(wx / rule.noise_size_m, wz / rule.noise_size_m, 3, 0.5f, 2.0f, 0.0f,
                                       spec.seed * 31u + static_cast<u32>(r) * 977u);
                    w *= saturate(1.0f + rule.noise * nz * 2.0f);
                }
                rule_w[r] = w;
                total += w;
            }
            std::array<f32, 8> layer_w{};
            std::array<f32, 3> color{0.0f, 0.0f, 0.0f};
            f32 bump_dx = 0.0f, bump_dz = 0.0f;
            if (total <= 1e-6f) {
                layer_w[0] = 1.0f;
                color = rule_linear.empty() ? std::array<f32, 3>{0.2f, 0.2f, 0.2f} : rule_linear[0];
            } else {
                for (usize r = 0; r < spec.layers.size(); ++r) {
                    const f32 w = rule_w[r] / total;
                    if (w <= 0.0f) continue;
                    const TerrainLayerRule& rule = spec.layers[r];
                    layer_w[rule.layer] += w;
                    const u32 cs = spec.seed * 131u + static_cast<u32>(r) * 4099u;
                    const f32 var = 1.0f + rule.color_noise *
                                               fbm(wx / rule.color_noise_size_m, wz / rule.color_noise_size_m, 4,
                                                   0.55f, 2.0f, 0.0f, cs);
                    for (int c = 0; c < 3; ++c) color[c] += w * rule_linear[r][c] * std::max(var, 0.0f);
                    if (rule.bump_m != 0.0f) {
                        // Central difference of the canopy noise over one texel.
                        const f32 inv = 1.0f / rule.bump_size_m;
                        const u32 bs = cs + 17u;
                        auto b = [&](f32 x, f32 z) { return fbm(x * inv, z * inv, 3, 0.5f, 2.0f, 0.3f, bs); };
                        bump_dx += w * rule.bump_m * (b(wx + 0.5f * texel_x, wz) - b(wx - 0.5f * texel_x, wz)) / texel_x;
                        bump_dz += w * rule.bump_m * (b(wx, wz + 0.5f * texel_z) - b(wx, wz - 0.5f * texel_z)) / texel_z;
                    }
                }
            }
            for (u32 l = 0; l < 8u; ++l) {
                row_coverage[j][l] += layer_w[l];
                if (layer_w[l] > 0.0f) maps.splatmaps[l / 4u].pixels[k * 4u + (l % 4u)] = unorm8(layer_w[l]);
            }
            for (int c = 0; c < 3; ++c) maps.macro_albedo.pixels[k * 4u + static_cast<usize>(c)] = linear_to_srgb8(color[c] * ao[k]);
            const f32 nl = std::sqrt(bump_dx * bump_dx + bump_dz * bump_dz + 1.0f);
            maps.macro_normal.pixels[k * 4u + 0u] = unorm8(-bump_dx / nl * 0.5f + 0.5f);
            maps.macro_normal.pixels[k * 4u + 1u] = unorm8(-bump_dz / nl * 0.5f + 0.5f);
            maps.macro_normal.pixels[k * 4u + 2u] = unorm8(1.0f / nl * 0.5f + 0.5f);
        }
    });
    for (u32 l = 0; l < 8u; ++l) {
        f64 sum = 0.0;
        for (const auto& row : row_coverage) sum += row[l];
        maps.layer_coverage[l] = static_cast<f32>(sum / static_cast<f64>(count));
    }
    if (preview_size > 0u) {
        maps.preview = {preview_size, preview_size, std::vector<u8>(static_cast<usize>(preview_size) * preview_size * 4u, 255u)};
        for (u32 j = 0; j < preview_size; ++j) {
            for (u32 i = 0; i < preview_size; ++i) {
                const usize src = static_cast<usize>(std::min(j * n / preview_size, n - 1u)) * n +
                                  std::min(i * n / preview_size, n - 1u);
                const usize dst = (static_cast<usize>(j) * preview_size + i) * 4u;
                const f32 light = 0.35f + 0.65f * shade[src];
                for (usize c = 0; c < 3u; ++c) {
                    maps.preview.pixels[dst + c] =
                        static_cast<u8>(std::lround(static_cast<f32>(maps.macro_albedo.pixels[src * 4u + c]) * light));
                }
            }
        }
    }
    return maps;
}

} // namespace yr::asset
