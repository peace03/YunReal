// Phase J-3b: expression.hpp.
#include "yunreal/facial/expression.hpp"

#include "yunreal/facial/arkit.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace yr::facial {

WrinkleWeights wrinkle_weights(std::span<const f32> arkit) {
    const auto w = [&](std::string_view name) {
        const auto i = arkit_index(name);
        return i && *i < arkit.size() ? std::clamp(arkit[*i], 0.0f, 1.0f) : 0.0f;
    };
    const auto side = [&](std::string_view brow_up, std::string_view brow_down, std::string_view squint, std::string_view cheek, std::string_view smile,
                          std::string_view blink, std::string_view sneer, std::string_view lip_up) {
        const f32 raise = (std::max)(w("browInnerUp"), 0.9f * w(brow_up));
        return std::array<f32, 4>{std::clamp(raise - 0.5f * w(brow_down), 0.0f, 1.0f),
                                  std::clamp(w(brow_down) + 0.35f * w(sneer), 0.0f, 1.0f),
                                  std::clamp(0.7f * w(squint) + 0.5f * w(cheek) + 0.45f * w(smile) + 0.15f * w(blink), 0.0f, 1.0f),
                                  std::clamp(0.8f * w(smile) + 0.4f * w(cheek) + 0.6f * w(sneer) + 0.5f * w(lip_up), 0.0f, 1.0f)};
    };
    return {.left = side("browOuterUpLeft", "browDownLeft", "eyeSquintLeft", "cheekSquintLeft", "mouthSmileLeft", "eyeBlinkLeft", "noseSneerLeft", "mouthUpperUpLeft"),
            .right = side("browOuterUpRight", "browDownRight", "eyeSquintRight", "cheekSquintRight", "mouthSmileRight", "eyeBlinkRight", "noseSneerRight",
                          "mouthUpperUpRight")};
}

FaceStrain build_face_strain(std::span<const Vec3> positions, std::span<const u32> indices, std::span<const u32> union_vertices) {
    FaceStrain out;
    std::vector<u32> local(positions.size(), ~0u);
    for (u32 k = 0; k < union_vertices.size(); ++k) local[union_vertices[k]] = k;
    std::unordered_set<u64> seen;
    out.weight.assign(union_vertices.size(), 0.0f);
    for (usize t = 0; t + 2 < indices.size(); t += 3) {
        for (u32 e = 0; e < 3u; ++e) {
            const u32 a = local[indices[t + e]], b = local[indices[t + (e + 1u) % 3u]];
            if (a == ~0u || b == ~0u || !seen.insert((u64{(std::min)(a, b)} << 32u) | (std::max)(a, b)).second) continue;
            const Vec3 d = positions[union_vertices[b]] - positions[union_vertices[a]];
            const f32 l = glm::length(d);
            if (l < 1e-6f) continue;
            out.edges.push_back({.a = a, .b = b, .rest = d, .length = l});
            out.weight[a] += 1.0f;
            out.weight[b] += 1.0f;
        }
    }
    for (f32& w : out.weight) w = w > 0.0f ? 1.0f / w : 0.0f;
    return out;
}

void face_tension(const FaceStrain& strain, std::span<const Vec3> deltas, std::span<Vec2> out) {
    std::ranges::fill(out, Vec2(0.0f));
    for (const FaceStrain::Edge& e : strain.edges) {
        const f32 s = glm::length(e.rest + deltas[e.b] - deltas[e.a]) / e.length - 1.0f;
        const Vec2 v((std::max)(-s, 0.0f), (std::max)(s, 0.0f));
        out[e.a] += v;
        out[e.b] += v;
    }
    for (usize k = 0; k < out.size(); ++k) out[k] *= strain.weight[k];
}

} // namespace yr::facial
