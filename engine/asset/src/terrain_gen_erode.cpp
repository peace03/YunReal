// Hydraulic droplet erosion of terrain recipes (terrain.generate "erode" op): each droplet runs
// downhill with inertia, picks sediment up where it speeds up and drops it where it slows down or
// the capacity falls. Heights are worked in cell units (meters / spacing) so the parameters do not
// depend on the sample spacing. Deterministic for a given seed (droplets run in order).
#include "terrain_gen_internal.hpp"

namespace yr::asset::terrain_gen_detail {

namespace {

struct SplitMix {
    u64 state;
    [[nodiscard]] u64 next() noexcept {
        u64 z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27u)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31u);
    }
    [[nodiscard]] f32 unit() noexcept { return static_cast<f32>(next() >> 40u) / static_cast<f32>(1u << 24u); }
};

struct BrushTap {
    i32 dx = 0;
    i32 dz = 0;
    f32 weight = 0.0f;
};

[[nodiscard]] std::vector<BrushTap> make_brush(i32 radius) {
    std::vector<BrushTap> taps;
    f32 sum = 0.0f;
    for (i32 dz = -radius; dz <= radius; ++dz) {
        for (i32 dx = -radius; dx <= radius; ++dx) {
            const f32 w = static_cast<f32>(radius) - std::sqrt(static_cast<f32>(dx * dx + dz * dz));
            if (w > 0.0f) {
                taps.push_back({dx, dz, w});
                sum += w;
            }
        }
    }
    for (BrushTap& t : taps) t.weight /= sum;
    return taps;
}

} // namespace

void erode(TerrainHeightField& field, const TerrainGenOp& op, u32 seed) {
    const i32 w = static_cast<i32>(field.width);
    const i32 h = static_cast<i32>(field.height);
    if (op.droplets == 0u || w < 4 || h < 4) return;
    std::vector<f32>& hm = field.heights;
    const f32 to_cells = 1.0f / field.sample_spacing_m;
    for (f32& v : hm) v *= to_cells;
    const i32 radius = op.radius_m > 0.0f
                           ? std::clamp(static_cast<i32>(std::lround(op.radius_m * to_cells)), 1, 16)
                           : 3;
    const std::vector<BrushTap> brush = make_brush(radius);
    const f32 inertia = saturate(op.inertia);
    const f32 erosion = saturate(op.erosion);
    const f32 deposition = saturate(op.deposition);
    const f32 evaporation = saturate(op.evaporation);
    const f32 capacity = std::max(op.capacity, 0.0f);
    constexpr f32 kMinCapacity = 0.01f;
    constexpr f32 kGravity = 4.0f;
    SplitMix rng{(static_cast<u64>(seed) << 32u) | 0x5eedu};

    auto gradient = [&](f32 x, f32 z, f32& gx, f32& gz) {
        const i32 cx = static_cast<i32>(x);
        const i32 cz = static_cast<i32>(z);
        const f32 u = x - static_cast<f32>(cx);
        const f32 v = z - static_cast<f32>(cz);
        const usize i = static_cast<usize>(cz) * static_cast<usize>(w) + static_cast<usize>(cx);
        const f32 h00 = hm[i], h10 = hm[i + 1], h01 = hm[i + static_cast<usize>(w)],
                  h11 = hm[i + static_cast<usize>(w) + 1];
        gx = (h10 - h00) * (1.0f - v) + (h11 - h01) * v;
        gz = (h01 - h00) * (1.0f - u) + (h11 - h10) * u;
        return h00 * (1.0f - u) * (1.0f - v) + h10 * u * (1.0f - v) + h01 * (1.0f - u) * v + h11 * u * v;
    };

    for (u32 d = 0; d < op.droplets; ++d) {
        f32 x = rng.unit() * static_cast<f32>(w - 2);
        f32 z = rng.unit() * static_cast<f32>(h - 2);
        f32 dir_x = 0.0f, dir_z = 0.0f, speed = 1.0f, water = 1.0f, sediment = 0.0f;
        for (u32 step = 0; step < op.max_steps; ++step) {
            const i32 cx = static_cast<i32>(x);
            const i32 cz = static_cast<i32>(z);
            const f32 u = x - static_cast<f32>(cx);
            const f32 v = z - static_cast<f32>(cz);
            const usize cell = static_cast<usize>(cz) * static_cast<usize>(w) + static_cast<usize>(cx);
            f32 gx = 0.0f, gz = 0.0f;
            const f32 height_old = gradient(x, z, gx, gz);
            dir_x = dir_x * inertia - gx * (1.0f - inertia);
            dir_z = dir_z * inertia - gz * (1.0f - inertia);
            const f32 len = std::sqrt(dir_x * dir_x + dir_z * dir_z);
            if (len < 1e-6f) break; // a flat pit: the droplet stops
            dir_x /= len;
            dir_z /= len;
            x += dir_x;
            z += dir_z;
            if (x < 0.0f || z < 0.0f || x >= static_cast<f32>(w - 1) || z >= static_cast<f32>(h - 1)) break;
            field.flow[cell] += water;
            f32 ngx = 0.0f, ngz = 0.0f;
            const f32 dh = gradient(x, z, ngx, ngz) - height_old;
            const f32 cap = std::max(-dh * speed * water * capacity, kMinCapacity);
            if (sediment > cap || dh > 0.0f) {
                const f32 amount = dh > 0.0f ? std::min(dh, sediment) : (sediment - cap) * deposition;
                sediment -= amount;
                hm[cell] += amount * (1.0f - u) * (1.0f - v);
                hm[cell + 1] += amount * u * (1.0f - v);
                hm[cell + static_cast<usize>(w)] += amount * (1.0f - u) * v;
                hm[cell + static_cast<usize>(w) + 1] += amount * u * v;
            } else {
                const f32 amount = std::min((cap - sediment) * erosion, -dh);
                for (const BrushTap& t : brush) {
                    const i32 bx = cx + t.dx;
                    const i32 bz = cz + t.dz;
                    if (bx < 0 || bz < 0 || bx >= w || bz >= h) continue;
                    hm[static_cast<usize>(bz) * static_cast<usize>(w) + static_cast<usize>(bx)] -= amount * t.weight;
                }
                sediment += amount;
            }
            speed = std::sqrt(std::max(speed * speed - dh * kGravity, 0.0f));
            water *= 1.0f - evaporation;
        }
    }
    for (f32& v : hm) v *= field.sample_spacing_m;
}

} // namespace yr::asset::terrain_gen_detail
