// Phase H-d: planar trim mapping of an arbitrary hard-surface model (Asset Conditioner step).

#include "yunreal/asset/trim_sheet.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace yr::asset {

namespace {

struct ClipVertex {
    glm::vec3 p; ///< meters
    glm::vec3 n;
    f32 u = 0.0f; ///< strip coordinates (m)
    f32 v = 0.0f;
};

struct Chart {
    std::string role;
    glm::vec3 normal{0.0f};
    std::vector<std::array<ClipVertex, 3>> tris;
};

[[nodiscard]] ClipVertex mix(const ClipVertex& a, const ClipVertex& b, f32 t) {
    return {glm::mix(a.p, b.p, t), glm::mix(a.n, b.n, t), a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t};
}

/// Sutherland-Hodgman against v >= limit (keep_above) or v <= limit.
[[nodiscard]] std::vector<ClipVertex> clip_v(const std::vector<ClipVertex>& in, f32 limit, bool keep_above) {
    std::vector<ClipVertex> out;
    for (usize i = 0; i < in.size(); ++i) {
        const ClipVertex& a = in[i];
        const ClipVertex& b = in[(i + 1) % in.size()];
        const f32 da = keep_above ? a.v - limit : limit - a.v;
        const f32 db = keep_above ? b.v - limit : limit - b.v;
        if (da >= 0.0f) out.push_back(a);
        if ((da > 0.0f && db < 0.0f) || (da < 0.0f && db > 0.0f)) out.push_back(mix(a, b, da / (da - db)));
    }
    return out;
}

[[nodiscard]] glm::vec3 any_right(const glm::vec3& n) {
    const glm::vec3 up = std::abs(n.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, -1.0f);
    return glm::normalize(glm::cross(up, n));
}

void emit_chart(MeshAsset& mesh, const TrimSheet& sheet, Chart& chart) {
    glm::vec3 right = any_right(chart.normal);
    glm::vec3 up = glm::cross(chart.normal, right);
    const auto extent = [&](const glm::vec3& axis) {
        glm::vec2 r(HUGE_VALF, -HUGE_VALF);
        for (const auto& t : chart.tris) {
            for (const ClipVertex& c : t) {
                const f32 d = glm::dot(c.p, axis);
                r = {(std::min)(r.x, d), (std::max)(r.y, d)};
            }
        }
        return r;
    };
    glm::vec2 eu = extent(right);
    glm::vec2 ev = extent(up);
    const f32 w = eu.y - eu.x;
    const f32 h = ev.y - ev.x;
    const TrimStrip* strip =
        chart.role == "auto" ? pick_trim_strip(sheet, (std::min)(w, h)) : find_trim_strip(sheet, chart.role);
    const f32 strip_h = sheet.strip_height_m(*strip);
    // A tall narrow face (post, jamb) runs the strip along its long side instead of stacking rows.
    if (h > w && h > strip_h + 1e-4f && w <= strip_h + 1e-4f) {
        right = up;
        up = glm::cross(chart.normal, right);
        eu = ev;
        ev = extent(up);
    }
    const f32 sheet_w = sheet.width_m();
    for (auto& tri : chart.tris) {
        for (ClipVertex& c : tri) {
            c.u = glm::dot(c.p, right) - eu.x;
            c.v = glm::dot(c.p, up) - ev.x;
        }
        const auto [lo, hi] = std::minmax({tri[0].v, tri[1].v, tri[2].v});
        for (i32 row = static_cast<i32>(std::floor(lo / strip_h + 1e-4f));
             static_cast<f32>(row) * strip_h < hi - 1e-4f; ++row) {
            const f32 base = static_cast<f32>(row) * strip_h;
            auto poly = clip_v({tri.begin(), tri.end()}, base, true);
            poly = clip_v(poly, base + strip_h, false);
            if (poly.size() < 3) continue;
            const u32 first = static_cast<u32>(mesh.vertices.size());
            for (const ClipVertex& c : poly) {
                const glm::vec3 n = glm::length(c.n) > 1e-6f ? glm::normalize(c.n) : chart.normal;
                glm::vec3 t = right - n * glm::dot(right, n);
                t = glm::length(t) > 1e-4f ? glm::normalize(t) : right;
                const f32 k = std::clamp((c.v - base) / strip_h, 0.0f, 1.0f);
                mesh.vertices.push_back({.position = {c.p.x, c.p.y, c.p.z},
                                         .normal = {n.x, n.y, n.z},
                                         .tangent = {t.x, t.y, t.z, 1.0f},
                                         .uv0 = {c.u / sheet_w, strip->v_max + (strip->v_min - strip->v_max) * k}});
            }
            for (u32 i = 1; i + 1 < poly.size(); ++i) {
                for (const u32 k : {0u, i, i + 1u}) mesh.indices.push_back(first + k);
            }
        }
    }
}

} // namespace

Result<MeshAsset> map_scene_to_trim(const SceneAsset& scene, const TrimSheet& sheet, const TrimMapOptions& options) {
    if (auto r = validate_trim_sheet(sheet); !r) return std::unexpected(r.error());
    if (!std::isfinite(options.scale) || options.scale <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "trim map: scale must be > 0");
    }
    const auto check_role = [&](const std::string& role) -> Result<void> {
        if (role == "auto" || (trim_role_known(role) && find_trim_strip(sheet, role))) return {};
        return make_error(ErrorCode::InvalidArgument, "trim map: the sheet has no strip for role '" + role + "'");
    };
    if (auto r = check_role(options.role); !r) return std::unexpected(r.error());
    for (const auto& [part, role] : options.part_roles) {
        if (auto r = check_role(role); !r) return std::unexpected(r.error());
    }

    // Charts: triangles of one part on one plane. The ordered key keeps the output deterministic.
    using Key = std::array<i64, 6>;
    std::map<Key, Chart> charts;
    for (usize ii = 0; ii < scene.instances.size(); ++ii) {
        const MeshInstance& inst = scene.instances[ii];
        if (inst.mesh_index >= scene.meshes.size()) continue;
        const MeshAsset& src = scene.meshes[inst.mesh_index];
        const glm::mat4 world = glm::make_mat4(inst.world.data());
        const glm::mat3 linear(world);
        if (std::abs(glm::determinant(linear)) < 1e-12f) continue;
        const glm::mat3 normal_m = glm::transpose(glm::inverse(linear));
        const bool mirrored = glm::determinant(linear) < 0.0f;
        std::vector<SubMesh> parts = src.submeshes;
        if (parts.empty()) parts.push_back({.index_count = static_cast<u32>(src.indices.size())});
        for (usize pi = 0; pi < parts.size(); ++pi) {
            const SubMesh& part = parts[pi];
            const std::string material = part.material_index >= 0 && static_cast<usize>(part.material_index) < scene.materials.size()
                                             ? scene.materials[static_cast<usize>(part.material_index)].name
                                             : std::string{};
            const auto rule = std::ranges::find_if(options.part_roles, [&](const auto& r) {
                return src.name.contains(r.first) || inst.node_name.contains(r.first) || material.contains(r.first);
            });
            const std::string& role = rule != options.part_roles.end() ? rule->second : options.role;
            for (u32 i = part.first_index; i + 2 < part.first_index + part.index_count; i += 3) {
                std::array<ClipVertex, 3> tri;
                for (u32 k = 0; k < 3; ++k) {
                    const Vertex& v = src.vertices[src.indices[i + (mirrored ? 2u - k : k)]];
                    tri[k].p = glm::vec3(world * glm::vec4(glm::make_vec3(v.position.data()), 1.0f)) * options.scale;
                    tri[k].n = normal_m * glm::make_vec3(v.normal.data());
                }
                glm::vec3 n = glm::cross(tri[1].p - tri[0].p, tri[2].p - tri[0].p);
                const f32 len = glm::length(n);
                if (!(len > 1e-10f)) continue;
                n /= len;
                const auto q = [](f32 x, f32 step) { return static_cast<i64>(std::llround(x / step)); };
                const Key key{static_cast<i64>(ii), static_cast<i64>(pi), q(n.x, 0.01f), q(n.y, 0.01f), q(n.z, 0.01f),
                              q(glm::dot(n, tri[0].p), 0.002f)};
                Chart& chart = charts[key];
                if (chart.tris.empty()) {
                    chart.role = role;
                    chart.normal = n;
                }
                chart.tris.push_back(tri);
            }
        }
    }
    MeshAsset out;
    out.name = "trim_mapped";
    for (auto& [key, chart] : charts) emit_chart(out, sheet, chart);
    if (out.indices.empty()) return make_error(ErrorCode::InvalidArgument, "trim map: the model has no triangles");
    // Back to model units: the entity's own scale applies as before.
    for (Vertex& v : out.vertices) {
        for (f32& p : v.position) p /= options.scale;
    }
    return out;
}

} // namespace yr::asset
