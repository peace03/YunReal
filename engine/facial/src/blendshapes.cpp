// Item 221 (Phase F2-a): sparse blendshape accumulation and the LBS rotation of morph deltas.

#include "yunreal/facial/blendshapes.hpp"

#include <algorithm>
#include <cmath>

namespace yr::facial {

Result<void> finalize_blendshapes(BlendshapeSet& set) {
    if (set.targets.size() != kArkitCount) {
        return make_error(ErrorCode::InvalidArgument, "BlendshapeSet needs one target per ARKit channel.", std::to_string(set.targets.size()));
    }
    std::vector<u32> all;
    for (BlendshapeTarget& t : set.targets) {
        if (t.vertices.size() != t.deltas.size()) return make_error(ErrorCode::InvalidArgument, "Blendshape vertices / deltas size mismatch.", t.name);
        for (usize k = 0; k < t.vertices.size(); ++k) {
            if (t.vertices[k] >= set.vertex_count) return make_error(ErrorCode::InvalidArgument, "Blendshape vertex out of range.", t.name);
            if (k > 0 && t.vertices[k] <= t.vertices[k - 1]) return make_error(ErrorCode::InvalidArgument, "Blendshape vertices must be sorted and unique.", t.name);
            const Vec3 d = t.deltas[k];
            if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.z)) return make_error(ErrorCode::InvalidArgument, "Non-finite blendshape delta.", t.name);
        }
        all.insert(all.end(), t.vertices.begin(), t.vertices.end());
    }
    std::ranges::sort(all);
    all.erase(std::ranges::unique(all).begin(), all.end());
    set.union_vertices = std::move(all);
    for (BlendshapeTarget& t : set.targets) {
        t.local.resize(t.vertices.size());
        for (usize k = 0; k < t.vertices.size(); ++k) {
            t.local[k] = static_cast<u32>(std::ranges::lower_bound(set.union_vertices, t.vertices[k]) - set.union_vertices.begin());
        }
    }
    return {};
}

u32 accumulate_blendshapes(const BlendshapeSet& set, std::span<const f32> weights, std::span<Vec3> out, f32 epsilon) {
    std::ranges::fill(out, Vec3(0.0f));
    u32 applied = 0;
    const usize n = std::min(weights.size(), set.targets.size());
    for (usize i = 0; i < n; ++i) {
        const f32 w = weights[i];
        if (std::abs(w) < epsilon) continue;
        const BlendshapeTarget& t = set.targets[i];
        if (t.local.size() != t.deltas.size()) continue; // not finalized
        for (usize k = 0; k < t.local.size(); ++k) out[t.local[k]] += w * t.deltas[k];
        ++applied;
    }
    return applied;
}

void skin_morph_offsets(std::span<const u32> union_vertices, std::span<const Vec3> deltas,
                        std::span<const std::array<u32, 4>> joints, std::span<const Vec4> weights,
                        std::span<const Mat4> palette, std::span<Vec4> out) {
    const usize n = std::min({union_vertices.size(), deltas.size(), out.size()});
    for (usize k = 0; k < n; ++k) {
        const u32 v = union_vertices[k];
        const Vec3 d = deltas[k];
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) {
            out[k] = Vec4(0.0f);
            continue;
        }
        Vec3 r(0.0f);
        if (v < joints.size() && v < weights.size()) {
            for (u32 q = 0; q < 4; ++q) {
                const f32 w = weights[v][static_cast<glm::length_t>(q)];
                const u32 j = joints[v][q];
                if (w <= 0.0f || j >= palette.size()) continue;
                r += w * Vec3(palette[j] * Vec4(d, 0.0f));
            }
        }
        out[k] = Vec4(r, 0.0f);
    }
}

std::vector<Vec3> apply_blendshapes_dense(const BlendshapeSet& set, std::span<const Vec3> base, std::span<const f32> weights) {
    std::vector<Vec3> out(base.begin(), base.end());
    const usize n = std::min(weights.size(), set.targets.size());
    for (usize i = 0; i < n; ++i) {
        const BlendshapeTarget& t = set.targets[i];
        for (usize k = 0; k < t.vertices.size(); ++k) {
            if (t.vertices[k] < out.size()) out[t.vertices[k]] += weights[i] * t.deltas[k];
        }
    }
    return out;
}

} // namespace yr::facial
