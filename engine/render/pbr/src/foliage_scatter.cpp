// ECR-G03 deterministic CPU scatter: a jittered grid per species over the terrain heightfield,
// filtered by height, slope and splat weight, then thinned to max_instances and sorted by
// species and 64 m chunk (spatially coherent culling lists).
#include "yunreal/core/rng.hpp"
#include "yunreal/render/foliage.hpp"
#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::foliage {

namespace {

constexpr f32 kChunkSize = 64.0f;
constexpr f32 kTwoPi = 6.28318530718f;

struct Candidate {
    FoliageInstance instance;
    u64 order = 0; ///< (chunk key << 32) | generation index: stable, deterministic sort key
};

[[nodiscard]] f32 splat_weight(std::span<const SplatView> splats, i32 layer, f32 u, f32 v) noexcept {
    const auto map = static_cast<usize>(layer / 4);
    if (layer < 0 || map >= splats.size()) return 1.0f; // no splat data: the rule cannot reject
    const SplatView& s = splats[map];
    if (s.width == 0u || s.height == 0u || s.rgba.size() < static_cast<usize>(s.width) * s.height * 4u) return 1.0f;
    const u32 px = std::min(static_cast<u32>(std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(s.width)), s.width - 1u);
    const u32 py = std::min(static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(s.height)), s.height - 1u);
    return static_cast<f32>(s.rgba[(static_cast<usize>(py) * s.width + px) * 4u + static_cast<usize>(layer % 4)]) /
           255.0f;
}

} // namespace

ScatterResult scatter_foliage(const ecs::FoliageField& field, const HeightfieldView& terrain,
                              std::span<const SplatView> splats) {
    ScatterResult out;
    const usize species_count = std::min<usize>(field.species.size(), kMaxFoliageSpecies);
    out.ranges.assign(species_count, {0u, 0u});
    if (terrain.width < 2u || terrain.depth < 2u || terrain.spacing_m <= 0.0f ||
        terrain.heights.size() < static_cast<usize>(terrain.width) * terrain.depth || field.max_instances == 0u) {
        return out;
    }
    const f32 extent_x = static_cast<f32>(terrain.width - 1u) * terrain.spacing_m;
    const f32 extent_z = static_cast<f32>(terrain.depth - 1u) * terrain.spacing_m;
    f32 x0 = 0.0f, z0 = 0.0f, x1 = extent_x, z1 = extent_z;
    if (field.area_min != field.area_max) {
        x0 = std::clamp(field.area_min[0], 0.0f, extent_x);
        z0 = std::clamp(field.area_min[1], 0.0f, extent_z);
        x1 = std::clamp(field.area_max[0], x0, extent_x);
        z1 = std::clamp(field.area_max[1], z0, extent_z);
    }
    const f32 w = x1 - x0;
    const f32 d = z1 - z0;
    if (w <= 0.0f || d <= 0.0f) return out;
    const auto height_at = [&](f32 x, f32 z) {
        return terrain::sample_heightfield(terrain.heights, terrain.width, terrain.depth, terrain.spacing_m, x, z);
    };

    std::vector<Candidate> all;
    for (usize si = 0; si < species_count; ++si) {
        const ecs::FoliageSpecies& sp = field.species[si];
        if (!(sp.density_per_m2 > 0.0f) || !std::isfinite(sp.density_per_m2)) continue;
        // ponytail: over-budget densities coarsen the grid to 4x max_instances cells (the final
        // thinning caps the count anyway); a 4 km^2 field at 100/m^2 would otherwise loop 400M times.
        const f64 cells = static_cast<f64>(w) * d * sp.density_per_m2;
        const f64 budget = 4.0 * static_cast<f64>(field.max_instances);
        const f32 cell = static_cast<f32>(std::sqrt((cells > budget ? cells / budget : 1.0) / sp.density_per_m2));
        const u32 nx = static_cast<u32>(std::ceil(w / cell));
        const u32 nz = static_cast<u32>(std::ceil(d / cell));
        Rng rng(static_cast<u64>(field.seed) * 0x9E3779B97F4A7C15ull + si + 1u);
        const f32 lo = std::min(sp.min_scale, sp.max_scale);
        const f32 hi = std::max(sp.min_scale, sp.max_scale);
        for (u32 iz = 0; iz < nz; ++iz) {
            for (u32 ix = 0; ix < nx; ++ix) {
                // Fixed draw count per cell: one rejected cell never shifts its neighbours.
                const f32 x = x0 + (static_cast<f32>(ix) + rng.next_f32()) * cell;
                const f32 z = z0 + (static_cast<f32>(iz) + rng.next_f32()) * cell;
                const f32 yaw = rng.next_f32() * kTwoPi;
                const f32 scale = rng.range_f32(lo, hi);
                const auto bits = static_cast<u32>(rng.next_u64() >> 32u);
                if (x >= x1 || z >= z1) continue;
                if (std::ranges::any_of(terrain.holes, [&](const std::array<f32, 4>& r) {
                        return x >= r[0] && z >= r[1] && x < r[2] && z < r[3];
                    })) {
                    continue;
                }
                const f32 h = height_at(x, z);
                const f32 y = terrain.origin[1] + h;
                if (y < sp.min_height_m || y > sp.max_height_m) continue;
                const f32 e = terrain.spacing_m;
                const f32 gx = (height_at(x + e, z) - height_at(x - e, z)) / (2.0f * e);
                const f32 gz = (height_at(x, z + e) - height_at(x, z - e)) / (2.0f * e);
                if (1.0f / std::sqrt(gx * gx + gz * gz + 1.0f) < sp.min_normal_y) continue;
                if (sp.splat_layer >= 0 &&
                    splat_weight(splats, sp.splat_layer, x / extent_x, z / extent_z) < sp.min_splat_weight) {
                    continue;
                }
                const f32 wx = terrain.origin[0] + x;
                const f32 wz = terrain.origin[2] + z;
                const auto cx = static_cast<u64>(static_cast<i64>(std::floor(wx / kChunkSize)) & 0xFFFF);
                const auto cz = static_cast<u64>(static_cast<i64>(std::floor(wz / kChunkSize)) & 0xFFFF);
                all.push_back({.instance = {.position = {wx, y, wz}, .scale = scale, .yaw = yaw, .seed = bits,
                                            .species = static_cast<u32>(si)},
                               .order = (((cz << 16u) | cx) << 32u) | (all.size() & 0xFFFFFFFFull)});
            }
        }
    }
    if (all.size() > field.max_instances) {
        // Uniform thinning: keep the max_instances smallest (seed, index) keys.
        std::vector<u64> keys(all.size());
        for (usize i = 0; i < all.size(); ++i) keys[i] = (static_cast<u64>(all[i].instance.seed) << 32u) | i;
        std::nth_element(keys.begin(), keys.begin() + field.max_instances, keys.end());
        keys.resize(field.max_instances);
        std::sort(keys.begin(), keys.end(), [](u64 a, u64 b) { return (a & 0xFFFFFFFFull) < (b & 0xFFFFFFFFull); });
        std::vector<Candidate> kept;
        kept.reserve(keys.size());
        for (const u64 k : keys) kept.push_back(all[k & 0xFFFFFFFFull]);
        all = std::move(kept);
    }
    std::sort(all.begin(), all.end(), [](const Candidate& a, const Candidate& b) {
        return a.instance.species != b.instance.species ? a.instance.species < b.instance.species : a.order < b.order;
    });
    out.instances.reserve(all.size());
    for (const Candidate& c : all) {
        auto& r = out.ranges[c.instance.species];
        if (r[1] == 0u) r[0] = static_cast<u32>(out.instances.size());
        ++r[1];
        out.instances.push_back(c.instance);
    }
    return out;
}

} // namespace yr::render::foliage
