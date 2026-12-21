#pragma once

// Item 211 (Phase E1): GPU mirror of yr::noise (FastNoise Lite HLSL port, shaders/vfx/noise_field.slang).
// Writes a 2D noise grid into a storage buffer; nothing in the renderer uses it unless asked
// (gust fields, imperfection maps and VFX hook in later phases).

#include "yunreal/core/noise.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <memory>
#include <vector>

namespace yr::render {

class GpuNoiseField {
public:
    GpuNoiseField();
    ~GpuNoiseField();
    GpuNoiseField(const GpuNoiseField&) = delete;
    GpuNoiseField& operator=(const GpuNoiseField&) = delete;
    GpuNoiseField(GpuNoiseField&&) noexcept;
    GpuNoiseField& operator=(GpuNoiseField&&) noexcept;

    /// Compiles the compute shader and creates the pipeline (once).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device);

    /// Records one dispatch ("noise_field" GPU timer) writing grid.width * grid.height floats,
    /// row major, into `out` (a storage buffer). Up to 16 records per submission.
    [[nodiscard]] Result<void> record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const noise::NoiseDesc& desc,
                                      const noise::NoiseGrid& grid, rhi::BufferHandle out);

    /// Convenience: creates the buffers, submits, waits and reads the grid back. gpu_ms (optional)
    /// receives the dispatch's GPU time when timestamps are enabled.
    [[nodiscard]] Result<std::vector<f32>> generate(rhi::IRhiDevice& device, const noise::NoiseDesc& desc,
                                                    const noise::NoiseGrid& grid, f64* gpu_ms = nullptr);

    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
