// Phase J-1: voxel density of a groom and its ambient visibility (hair_groom.hpp HairVolume). The renderer
// marches the density towards the lights each frame; the ambient part does not change while the groom is
// rigid to the head, so it is baked here once.

#include "hair_internal.hpp"

#include <atomic>

namespace yr::animation::hair_detail {

namespace {
/// Share of the light a fibre crossing removes from the ambient beam: fibres scatter forward strongly.
constexpr f32 kAmbientExtinction = 0.35f;
constexpr u32 kMaxAxisCells = 112;
} // namespace

HairVolume build_volume(const HairGroom& g, const BodySdf& body) {
    HairVolume v;
    const Vec3 lo = g.bounds_min - 0.012f, hi = g.bounds_max + 0.012f;
    const Vec3 extent = hi - lo;
    v.cell_m = (std::max)(0.004f, (std::max)({extent.x, extent.y, extent.z}) / static_cast<f32>(kMaxAxisCells - 2u));
    v.origin = lo;
    v.size = UVec3(glm::ceil(extent / v.cell_m)) + 1u;
    const usize count = static_cast<usize>(v.size.x) * v.size.y * v.size.z;
    const auto index = [&](const UVec3& c) { return c.x + static_cast<usize>(v.size.x) * (c.y + static_cast<usize>(v.size.y) * c.z); };

    // Projected fibre area per voxel, in units of 1e-10 m^2 so the sum is exact and order independent.
    std::vector<std::atomic<u64>> area(count);
    const f32 diameter = g.look.diameter_mm * 1e-3f;
    parallel_for(g.strands.size(), 256, [&](usize i) {
        for (u32 q = 0; q + 1u < g.points; ++q) {
            const Vec3 a = g.positions[i * g.points + q], b = g.positions[i * g.points + q + 1u];
            const f32 t = (static_cast<f32>(q) + 0.5f) / static_cast<f32>(g.points - 1u);
            const f32 s = glm::length(b - a) * diameter * g.strands[i].width_scale * glm::mix(1.0f, g.look.tip_taper, t);
            const u32 parts = (std::min)(4u, 1u + static_cast<u32>(glm::length(b - a) / v.cell_m));
            for (u32 k = 0; k < parts; ++k) {
                const Vec3 p = glm::mix(a, b, (static_cast<f32>(k) + 0.5f) / static_cast<f32>(parts));
                const UVec3 c = glm::min(UVec3((p - v.origin) / v.cell_m), v.size - 1u);
                area[index(c)].fetch_add(static_cast<u64>(s / static_cast<f32>(parts) * 1.0e10f), std::memory_order_relaxed);
            }
        }
    });
    v.density.resize(count);
    v.visibility.assign(count, Vec4(0.0f, 1.0f, 0.0f, 1.0f));
    const f32 to_density = 1.0e-10f / (v.cell_m * v.cell_m * v.cell_m) * 0.785398f; // mean sine of a random direction
    parallel_for(v.size.z, 1, [&](usize z) {
        for (u32 y = 0; y < v.size.y; ++y) {
            for (u32 x = 0; x < v.size.x; ++x) {
                const UVec3 c(x, y, static_cast<u32>(z));
                const Vec3 p = v.origin + (Vec3(c) + 0.5f) * v.cell_m;
                const f32 h = body.distance(p);
                v.density[index(c)] = h < -0.6f * v.cell_m ? kHairSolid
                                                           : static_cast<f32>(area[index(c)].load(std::memory_order_relaxed)) * to_density;
            }
        }
    });

    std::array<Vec3, 26> dirs;
    usize nd = 0;
    for (int z = -1; z <= 1; ++z) {
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                if (x != 0 || y != 0 || z != 0) dirs[nd++] = glm::normalize(Vec3(x, y, z));
            }
        }
    }
    parallel_for(v.size.z, 1, [&](usize z) {
        for (u32 y = 0; y < v.size.y; ++y) {
            for (u32 x = 0; x < v.size.x; ++x) {
                const UVec3 c(x, y, static_cast<u32>(z));
                const f32 here = v.density[index(c)];
                const Vec3 at = v.origin + (Vec3(c) + 0.5f) * v.cell_m;
                if (here <= 0.0f && body.distance(at) > 4.0f * v.cell_m) { // no hair or skin near: never sampled
                    bool any = false;
                    for (int k = 0; k < 27 && !any; ++k) {
                        const glm::ivec3 q = glm::ivec3(c) + glm::ivec3(k % 3 - 1, (k / 3) % 3 - 1, k / 9 - 1);
                        if (glm::all(glm::greaterThanEqual(q, glm::ivec3(0))) && glm::all(glm::lessThan(q, glm::ivec3(v.size)))) {
                            any = v.density[index(UVec3(q))] > 0.0f;
                        }
                    }
                    if (!any) continue;
                }
                Vec3 bent(0.0f);
                f32 open = 0.0f;
                for (const Vec3& d : dirs) {
                    f32 tau = 0.0f;
                    f32 step = v.cell_m;
                    Vec3 p = Vec3(c) + 0.5f + d * 1.2f;
                    for (int s = 0; s < 22 && tau < 12.0f; ++s) {
                        const glm::ivec3 q(glm::floor(p));
                        if (glm::any(glm::lessThan(q, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(q, glm::ivec3(v.size)))) break;
                        tau += (std::min)(v.density[index(UVec3(q))], kHairSolid) * step;
                        const f32 grow = s < 6 ? 1.0f : 2.0f; // coarser away from the voxel
                        step = v.cell_m * grow;
                        p += d * grow;
                    }
                    const f32 seen = std::exp(-kAmbientExtinction * tau);
                    bent += d * seen;
                    open += seen;
                }
                v.visibility[index(c)] = Vec4(unit(bent, Vec3(0.0f, 1.0f, 0.0f)), open / static_cast<f32>(dirs.size()));
            }
        }
    });
    return v;
}

} // namespace yr::animation::hair_detail
