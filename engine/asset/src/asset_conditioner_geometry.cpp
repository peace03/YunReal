// Item 195 (Phase C2): Asset Conditioner geometry helpers (see asset_conditioner_geometry.hpp).
#include "asset_conditioner_geometry.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <VHACD.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>

namespace yr::asset::conditioner_detail {

Flat flatten(const SceneAsset& scene) {
    Flat f;
    for (const MeshInstance& inst : scene.instances) {
        if (inst.mesh_index >= scene.meshes.size()) continue;
        const MeshAsset& mesh = scene.meshes[inst.mesh_index];
        const auto& m = inst.world;
        const u32 base = static_cast<u32>(f.xyz.size() / 3);
        for (const Vertex& v : mesh.vertices) {
            const auto& p = v.position;
            for (usize a = 0; a < 3; ++a) {
                const f32 w = m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a];
                f.xyz.push_back(w);
                f.lo[a] = (std::min)(f.lo[a], w);
                f.hi[a] = (std::max)(f.hi[a], w);
            }
        }
        for (u32 i : mesh.indices) f.tris.push_back(base + i);
    }
    return f;
}

std::vector<Hull> decompose(const Flat& f, u32 max_hulls, u32 max_vertices, u32 resolution) {
    std::vector<Hull> out;
    VHACD::IVHACD* v = VHACD::CreateVHACD();
    VHACD::IVHACD::Parameters p;
    p.m_maxConvexHulls = (std::max)(1u, max_hulls);
    p.m_maxNumVerticesPerCH = std::clamp(max_vertices, 8u, 256u);
    p.m_resolution = std::clamp(resolution, 10000u, 2000000u);
    p.m_asyncACD = false; // deterministic, single threaded
    p.m_logger = nullptr;
    p.m_callback = nullptr;
    if (v->Compute(f.xyz.data(), static_cast<u32>(f.xyz.size() / 3), f.tris.data(),
                   static_cast<u32>(f.tris.size() / 3), p)) {
        for (u32 i = 0; i < v->GetNConvexHulls(); ++i) {
            VHACD::IVHACD::ConvexHull ch;
            if (!v->GetConvexHull(i, ch) || ch.m_points.size() < 4) continue;
            Hull h;
            for (const auto& q : ch.m_points) {
                h.points.push_back({static_cast<f32>(q.mX), static_cast<f32>(q.mY), static_cast<f32>(q.mZ)});
            }
            for (const auto& t : ch.m_triangles) h.indices.insert(h.indices.end(), {t.mI0, t.mI1, t.mI2});
            h.volume = ch.m_volume;
            out.push_back(std::move(h));
        }
    }
    v->Clean();
    v->Release();
    return out;
}

CapsuleFit fit_capsule(const Flat& f, const V3& c) {
    const V3 ext{f.hi[0] - f.lo[0], f.hi[1] - f.lo[1], f.hi[2] - f.lo[2]};
    CapsuleFit cap;
    cap.axis = ext[0] >= ext[1] && ext[0] >= ext[2] ? 0u : (ext[1] >= ext[2] ? 1u : 2u);
    for (usize i = 0; i + 2 < f.xyz.size(); i += 3) {
        f32 r2 = 0.0f;
        for (u32 a = 0; a < 3; ++a) {
            if (a != cap.axis) r2 += (f.xyz[i + a] - c[a]) * (f.xyz[i + a] - c[a]);
        }
        cap.radius = (std::max)(cap.radius, std::sqrt(r2));
    }
    // Cylinder half length so the hemispherical ends still reach the extreme points.
    for (usize i = 0; i + 2 < f.xyz.size(); i += 3) {
        f32 r2 = 0.0f;
        for (u32 a = 0; a < 3; ++a) {
            if (a != cap.axis) r2 += (f.xyz[i + a] - c[a]) * (f.xyz[i + a] - c[a]);
        }
        const f32 along = std::abs(f.xyz[i + cap.axis] - c[cap.axis]);
        const f32 cap_reach = std::sqrt((std::max)(cap.radius * cap.radius - r2, 0.0f));
        cap.half_cyl = (std::max)(cap.half_cyl, along - cap_reach);
    }
    return cap;
}

} // namespace yr::asset::conditioner_detail
