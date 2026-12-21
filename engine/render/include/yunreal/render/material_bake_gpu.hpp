#pragma once

// Item 214 (Phase E4): GPU bake of a procedural material graph (asset::MatGraph). The graph's Slang
// source (asset::material_graph_slang_source, FastNoise Lite HLSL port of E1) is compiled from a
// temporary file, dispatched once and read back in the kMatBakeChannels layout, so the result can
// be compared with the CPU bake texel by texel. Tool path only; the renderer never calls it.

#include "yunreal/asset/material_graph.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <vector>

namespace yr::render {

struct MaterialBakeGpuStats {
    f64 compile_ms = 0.0; ///< Slang -> SPIR-V + pipeline creation (CPU)
    f64 gpu_ms = 0.0;     ///< dispatch GPU time ("material_bake" timer; 0 without timestamps)
    f64 total_ms = 0.0;   ///< submit + wait + readback (CPU wall)
    usize source_bytes = 0;
};

/// Packed maps (size * size * asset::kMatBakeChannels floats, row major). size 0 = graph.size.
[[nodiscard]] Result<std::vector<f32>> bake_material_graph_gpu(rhi::IRhiDevice& device, const asset::MatGraph& graph,
                                                               u32 size, MaterialBakeGpuStats* stats = nullptr);

} // namespace yr::render
