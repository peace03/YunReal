// Local fog volumes (ecs::LocalFogVolume): packed into one UBO block that the froxel inject pass
// (volumetric_fog_inject.slang) adds on top of the global height fog. Cost is bounded by the
// froxel grid (160x90x64) times kMaxLocalFogVolumes box tests; noise is only evaluated inside.
#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::postfx_detail {

namespace {

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

struct Candidate {
    f32 distance = 0.0f;
    LocalFogGpu gpu{};
};

} // namespace

LocalFogConstants pack_local_fog(std::span<const LocalFogInstance> volumes,
                                 const std::array<f32, 3>& camera_pos,
                                 f32 max_distance) {
    std::vector<Candidate> candidates;
    candidates.reserve(volumes.size());
    const Vec3 cam(camera_pos[0], camera_pos[1], camera_pos[2]);
    for (const LocalFogInstance& inst : volumes) {
        const ecs::LocalFogVolume& v = inst.volume;
        const f32 density = std::clamp(finite_or(v.density, 0.0f), 0.0f, 10.0f);
        if (!v.visible || density <= 0.0f) {
            continue;
        }
        const glm::mat3 m3(inst.world);
        const f32 det = glm::determinant(m3);
        if (!std::isfinite(det) || std::abs(det) < 1e-9f) {
            continue; // zero-size box
        }
        const Vec3 center(inst.world[3]);
        // Bounding radius: half the longest scaled diagonal of the unit box.
        const f32 radius = 0.5f * (glm::length(m3[0]) + glm::length(m3[1]) + glm::length(m3[2]));
        const f32 distance = std::max(glm::length(center - cam) - radius, 0.0f);
        if (!std::isfinite(distance) || distance > max_distance) {
            continue;
        }
        // world -> local unit box [-0.5, 0.5]^3, doubled to [-1, 1]^3.
        const glm::mat3 to_unit = glm::inverse(m3) * 2.0f;
        const f32 lowest_y =
            center.y - 0.5f * (std::abs(m3[0].y) + std::abs(m3[1].y) + std::abs(m3[2].y));
        const f32 softness = std::clamp(finite_or(v.edge_softness, 0.3f), 0.0f, 1.0f);
        const bool ellipsoid = v.shape == "ellipsoid";
        const f32 noise_scale = std::max(finite_or(v.noise_scale_m, 6.0f), 0.05f);
        Candidate c{.distance = distance};
        // glm is column-major: to_unit[col][row]; the shader takes rows.
        c.gpu.row0 = {to_unit[0][0], to_unit[1][0], to_unit[2][0], density};
        c.gpu.row1 = {to_unit[0][1], to_unit[1][1], to_unit[2][1],
                      std::clamp(finite_or(v.height_falloff, 0.0f), 0.0f, 10.0f)};
        // Ellipsoid flag rides on the sign; -0 cannot carry it, so softness keeps a tiny floor.
        const f32 soft = std::max(softness, 1e-4f);
        c.gpu.row2 = {to_unit[0][2], to_unit[1][2], to_unit[2][2], ellipsoid ? -soft : soft};
        c.gpu.center = {center.x, center.y, center.z, lowest_y};
        c.gpu.albedo = {std::clamp(finite_or(v.albedo[0], 1.0f), 0.0f, 1.0f),
                        std::clamp(finite_or(v.albedo[1], 1.0f), 0.0f, 1.0f),
                        std::clamp(finite_or(v.albedo[2], 1.0f), 0.0f, 1.0f),
                        std::clamp(finite_or(v.noise_strength, 0.0f), 0.0f, 1.0f)};
        c.gpu.wind = {std::clamp(finite_or(v.wind_mps[0], 0.0f), -100.0f, 100.0f),
                      std::clamp(finite_or(v.wind_mps[1], 0.0f), -100.0f, 100.0f),
                      std::clamp(finite_or(v.wind_mps[2], 0.0f), -100.0f, 100.0f), 1.0f / noise_scale};
        candidates.push_back(c);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });

    LocalFogConstants out{};
    const usize count = std::min<usize>(candidates.size(), kMaxLocalFogVolumes);
    for (usize i = 0; i < count; ++i) {
        out.volumes[i] = candidates[i].gpu;
    }
    out.header[0] = static_cast<u32>(count);
    return out;
}

} // namespace yr::render::postfx_detail
