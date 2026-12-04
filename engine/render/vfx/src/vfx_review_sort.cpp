// AI VFX P2: CPU draw order for the quality-floor review renderer (inter- and intra-effect sorting).
#include "vfx_review_internal.hpp"

#include <algorithm>
#include <cstring>

namespace yr::render::vfx_detail {

namespace {

struct Unit {
    f32 depth;
    u32 first_quad;
    u32 quads;
};

[[nodiscard]] f32 view_depth(const std::array<f32, 3>& p, const DrawView& v) {
    return (p[0] - v.cam_pos[0]) * v.forward[0] + (p[1] - v.cam_pos[1]) * v.forward[1] + (p[2] - v.cam_pos[2]) * v.forward[2];
}

} // namespace

// ponytail: CPU sort after a state readback (deterministic, O(n log n) per render). The main-runtime
// path (next bundle) wants a GPU bitonic sort over the same keys instead of the readback.
std::vector<u32> build_draw_order(const PackedLayers& packed, std::span<const VfxEffectPlacement> effects,
                                  std::span<const u8> state, const DrawView& view, u32 layer_mask,
                                  bool include_dead, std::vector<std::pair<u32, u32>>* spans) {
    // Effects back-to-front (lower sort_priority first), then by index for determinism.
    std::vector<u32> effect_order(effects.size());
    std::vector<f32> anchor(effects.size());
    for (u32 e = 0; e < effects.size(); ++e) {
        const auto& b = effects[e].recipe.bounds;
        const auto& o = effects[e].offset;
        anchor[e] = view_depth({0.5f * (b.min[0] + b.max[0]) + o[0], 0.5f * (b.min[1] + b.max[1]) + o[1],
                                0.5f * (b.min[2] + b.max[2]) + o[2]},
                               view);
        effect_order[e] = e;
    }
    std::ranges::stable_sort(effect_order, [&](u32 a, u32 b) {
        const i32 pa = effects[a].recipe.sort_priority;
        const i32 pb = effects[b].recipe.sort_priority;
        return pa != pb ? pa < pb : anchor[a] > anchor[b];
    });

    std::vector<u32> order;
    std::vector<Unit> units;
    for (const u32 e : effect_order) {
        units.clear();
        for (u32 li = 0; li < packed.layers.size(); ++li) {
            const LayerGpu& l = packed.layers[li];
            if (l.misc[2] != e || ((layer_mask >> li) & 1u) == 0u) continue;
            const bool ribbon = l.slots[2] == 1u;
            const u32 segments = ribbon ? (std::max)(l.slots[3], 2u) - 1u : 1u;
            for (u32 k = 0; k < l.slots[1]; ++k) {
                const u8* s = state.data() + usize{l.slots[0] + k} * kStateBytes;
                std::array<f32, 8> f{};
                std::memcpy(f.data(), s, sizeof(f));
                u32 steps = 0;
                std::memcpy(&steps, s + 36, sizeof(steps));
                const f32 age = f[3];
                const f32 life = f[7];
                if (!include_dead && (age < 0.0f || life <= 0.0f || (ribbon && steps < 2u))) continue; // drawn degenerate anyway
                units.push_back({view_depth({f[0], f[1], f[2]}, view), l.draw[1] / 6u + k * segments, segments});
            }
        }
        if (effects[e].recipe.sort == "depth") {
            std::ranges::stable_sort(units, [](const Unit& a, const Unit& b) { return a.depth > b.depth; });
        }
        for (const Unit& u : units) {
            for (u32 q = 0; q < u.quads; ++q) order.push_back(u.first_quad + q);
        }
        if (spans) spans->emplace_back(e, static_cast<u32>(order.size()));
    }
    return order;
}

} // namespace yr::render::vfx_detail
