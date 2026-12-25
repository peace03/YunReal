// Cheap-fake VFX ①: 2D Stable Fluids bake of looping fire / smoke flipbooks (see vfx_flipbook.hpp).
#include "yunreal/render/vfx_flipbook.hpp"

#include "fluid_sim.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

namespace yr::render {

namespace {

using fluid_detail::FluidSim;
using fluid_detail::Frame;
using fluid_detail::kStepsPerFrame;

constexpr u32 kBlendFrames = 16; // loop cross-fade length

[[nodiscard]] u8 to_u8(f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

} // namespace

Result<VfxFlipbookImage> bake_vfx_flipbook(std::string_view source, u32 cell_px, u32 seed) {
    if (std::ranges::find(kVfxFlipbookSources, source) == kVfxFlipbookSources.end()) {
        return make_error(ErrorCode::InvalidArgument, "Unknown flipbook source '" + std::string(source) +
                                                          "'. Fix: use \"fire\" or \"smoke\".");
    }
    if (cell_px < 16 || cell_px > 256) {
        return make_error(ErrorCode::InvalidArgument, "Flipbook cell size must be 16..256 px.");
    }
    const bool smoke = source == "smoke";
    FluidSim sim(cell_px, fluid_detail::params_for(source), seed);
    // Prewarm until the plume fills the cell (about 2.5 s of simulated time).
    u32 index = 0;
    for (; index < 120u; ++index) sim.step(index);
    std::vector<Frame> frames;
    frames.reserve(kVfxFlipbookFrames + kBlendFrames);
    for (u32 k = 0; k < kVfxFlipbookFrames + kBlendFrames; ++k) {
        for (u32 s = 0; s < kStepsPerFrame; ++s) sim.step(index++);
        frames.push_back(fluid_detail::record(sim, smoke));
    }

    VfxFlipbookImage img;
    img.cell_px = cell_px;
    img.width = cell_px * kVfxFlipbookGrid;
    img.height = cell_px * kVfxFlipbookGrid;
    img.rgba.assign(static_cast<usize>(img.width) * img.height * 4u, 0u);
    for (u32 k = 0; k < kVfxFlipbookFrames; ++k) {
        // Loop: frame k < B fades from the continuation (k + 64) into the recorded start, so the
        // last frame flows into the first.
        const Frame& a = frames[k];
        const Frame* b = k < kBlendFrames ? &frames[k + kVfxFlipbookFrames] : nullptr;
        const f32 w = b ? (static_cast<f32>(k) + 0.5f) / static_cast<f32>(kBlendFrames) : 1.0f;
        const u32 ox = (k % kVfxFlipbookGrid) * cell_px;
        const u32 oy = (k / kVfxFlipbookGrid) * cell_px;
        for (u32 y = 0; y < cell_px; ++y) {
            for (u32 x = 0; x < cell_px; ++x) {
                const usize src = static_cast<usize>(y) * cell_px + x;
                const usize dst = (static_cast<usize>(oy + y) * img.width + ox + x) * 4u;
                for (u32 c = 0; c < 4; ++c) {
                    const f32 value = b ? (*b)[src][c] + (a[src][c] - (*b)[src][c]) * w : a[src][c];
                    img.rgba[dst + c] = to_u8(value);
                }
            }
        }
    }
    return img;
}

Result<const VfxFlipbookImage*> cached_vfx_flipbook(std::string_view source, u32 cell_px, u32 seed) {
    static std::mutex mutex;
    static std::map<std::tuple<std::string, u32, u32>, std::unique_ptr<VfxFlipbookImage>> cache;
    const std::lock_guard lock(mutex);
    auto key = std::make_tuple(std::string(source), cell_px, seed);
    if (auto it = cache.find(key); it != cache.end()) return it->second.get();
    auto baked = bake_vfx_flipbook(source, cell_px, seed);
    if (!baked) return std::unexpected(baked.error());
    auto [it, inserted] = cache.emplace(std::move(key), std::make_unique<VfxFlipbookImage>(std::move(*baked)));
    return it->second.get();
}

} // namespace yr::render
