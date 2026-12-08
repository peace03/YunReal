// Render attributes for a welded part: hard-edge splitting, angle-weighted normals, box-projected
// UVs and per-vertex tangents with handedness.

#include "yunreal/asset/mesh_recipe.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <unordered_map>

namespace yr::asset {

namespace {

struct V3 {
    f64 x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(f64 s) const { return {x * s, y * s, z * s}; }
    [[nodiscard]] f64 dot(const V3& o) const { return x * o.x + y * o.y + z * o.z; }
    [[nodiscard]] V3 cross(const V3& o) const {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
    [[nodiscard]] f64 length() const { return std::sqrt(dot(*this)); }
    [[nodiscard]] V3 normalized(const V3& fallback) const {
        const f64 l = length();
        return l > 1e-20 ? *this * (1.0 / l) : fallback;
    }
};

[[nodiscard]] V3 at(const PartMesh& part, u32 i) {
    const auto& p = part.positions[i];
    return {p[0], p[1], p[2]};
}

/// Box projection axis from the face normal: 0..5 = +X, -X, +Y, -Y, +Z, -Z.
[[nodiscard]] int box_axis(const V3& n) {
    const f64 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    if (ax >= ay && ax >= az) return n.x >= 0 ? 0 : 1;
    if (ay >= az) return n.y >= 0 ? 2 : 3;
    return n.z >= 0 ? 4 : 5;
}

/// Planar UV on the face's box side, oriented so U runs along +tangent seen from outside and V
/// runs down (glTF texture origin is the top-left corner).
[[nodiscard]] std::array<f32, 2> box_uv(const V3& p, int axis, f64 scale) {
    f64 u = 0, v = 0;
    switch (axis) {
    case 0: u = -p.z; v = p.y; break;
    case 1: u = p.z; v = p.y; break;
    case 2: u = p.x; v = -p.z; break;
    case 3: u = p.x; v = p.z; break;
    case 4: u = p.x; v = p.y; break;
    default: u = -p.x; v = p.y; break;
    }
    return {static_cast<f32>(u / scale), static_cast<f32>(-v / scale)};
}

struct CornerKey {
    u32 position = 0;
    int axis = 0;
    std::array<f32, 3> normal{};
    bool operator==(const CornerKey&) const = default;
};

struct CornerHash {
    std::size_t operator()(const CornerKey& k) const noexcept {
        std::size_t h = (static_cast<std::size_t>(k.position) * 31u) ^ static_cast<std::size_t>(k.axis);
        for (const f32 c : k.normal) {
            u32 bits = 0;
            std::memcpy(&bits, &c, sizeof bits);
            h = (h ^ bits) * 1099511628211ull;
        }
        return h;
    }
};

} // namespace

MeshAsset build_surface_mesh(const PartMesh& part, f32 hard_angle_deg, f32 uv_scale) {
    MeshAsset mesh{.name = part.name};
    const std::size_t tris = part.indices.size() / 3;
    if (tris == 0) {
        return mesh;
    }
    const f64 cos_hard = std::cos(std::clamp(static_cast<f64>(hard_angle_deg), 0.0, 180.0) *
                                  std::numbers::pi / 180.0);
    const f64 scale = uv_scale > 0.0f ? uv_scale : 1.0;

    std::vector<V3> face_normal(tris);
    std::vector<std::array<f64, 3>> corner_angle(tris);
    std::vector<std::vector<u32>> vertex_faces(part.positions.size());
    for (std::size_t t = 0; t < tris; ++t) {
        const u32* i = &part.indices[t * 3];
        const V3 p[3] = {at(part, i[0]), at(part, i[1]), at(part, i[2])};
        face_normal[t] = (p[1] - p[0]).cross(p[2] - p[0]).normalized({0, 1, 0});
        for (int k = 0; k < 3; ++k) {
            const V3 e1 = (p[(k + 1) % 3] - p[k]).normalized({});
            const V3 e2 = (p[(k + 2) % 3] - p[k]).normalized({});
            corner_angle[t][k] = std::acos(std::clamp(e1.dot(e2), -1.0, 1.0));
            vertex_faces[i[k]].push_back(static_cast<u32>(t));
        }
    }

    std::unordered_map<CornerKey, u32, CornerHash> lookup;
    std::vector<V3> tangent_sum;
    std::vector<V3> bitangent_sum;
    mesh.indices.reserve(part.indices.size());
    for (std::size_t t = 0; t < tris; ++t) {
        const V3& fn = face_normal[t];
        const int axis = box_axis(fn);
        for (int k = 0; k < 3; ++k) {
            const u32 v = part.indices[t * 3 + k];
            V3 sum{};
            for (const u32 g : vertex_faces[v]) {
                if (face_normal[g].dot(fn) >= cos_hard - 1e-9) {
                    int corner = 0;
                    while (corner < 2 && part.indices[g * 3 + corner] != v) {
                        ++corner;
                    }
                    sum = sum + face_normal[g] * corner_angle[g][corner];
                }
            }
            const V3 n = sum.normalized(fn);
            CornerKey key{.position = v, .axis = axis,
                          .normal = {static_cast<f32>(n.x), static_cast<f32>(n.y), static_cast<f32>(n.z)}};
            const auto [it, inserted] = lookup.try_emplace(key, static_cast<u32>(mesh.vertices.size()));
            if (inserted) {
                mesh.vertices.push_back(Vertex{.position = part.positions[v],
                                               .normal = key.normal,
                                               .uv0 = box_uv(at(part, v), axis, scale)});
                tangent_sum.emplace_back();
                bitangent_sum.emplace_back();
            }
            mesh.indices.push_back(it->second);
        }
    }

    // Tangent frame per triangle from the UV gradient, accumulated per vertex.
    for (std::size_t t = 0; t < tris; ++t) {
        const u32* i = &mesh.indices[t * 3];
        const Vertex& a = mesh.vertices[i[0]];
        const Vertex& b = mesh.vertices[i[1]];
        const Vertex& c = mesh.vertices[i[2]];
        const V3 e1 = V3{b.position[0], b.position[1], b.position[2]} - V3{a.position[0], a.position[1], a.position[2]};
        const V3 e2 = V3{c.position[0], c.position[1], c.position[2]} - V3{a.position[0], a.position[1], a.position[2]};
        const f64 du1 = b.uv0[0] - a.uv0[0], dv1 = b.uv0[1] - a.uv0[1];
        const f64 du2 = c.uv0[0] - a.uv0[0], dv2 = c.uv0[1] - a.uv0[1];
        const f64 det = du1 * dv2 - du2 * dv1;
        if (std::abs(det) < 1e-20) {
            continue;
        }
        const f64 r = 1.0 / det;
        const V3 tangent = (e1 * dv2 - e2 * dv1) * r;
        const V3 bitangent = (e2 * du1 - e1 * du2) * r;
        for (int k = 0; k < 3; ++k) {
            tangent_sum[i[k]] = tangent_sum[i[k]] + tangent;
            bitangent_sum[i[k]] = bitangent_sum[i[k]] + bitangent;
        }
    }
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
        Vertex& out = mesh.vertices[v];
        const V3 n{out.normal[0], out.normal[1], out.normal[2]};
        // Gram-Schmidt; any perpendicular when the UV gradient degenerates.
        V3 tangent = (tangent_sum[v] - n * n.dot(tangent_sum[v])).normalized({});
        if (tangent.length() < 0.5) {
            const V3 helper = std::abs(n.x) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
            tangent = (helper - n * n.dot(helper)).normalized({1, 0, 0});
        }
        // glTF: B = cross(N, T) * w and normal maps point green (+Y) up the image. glTF texture V
        // runs down the image, so B must follow -dP/dV.
        const f64 w = n.cross(tangent).dot(bitangent_sum[v]) > 0.0 ? -1.0 : 1.0;
        out.tangent = {static_cast<f32>(tangent.x), static_cast<f32>(tangent.y),
                       static_cast<f32>(tangent.z), static_cast<f32>(w)};
    }
    return mesh;
}

} // namespace yr::asset
