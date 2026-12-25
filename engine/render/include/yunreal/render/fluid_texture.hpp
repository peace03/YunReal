#pragma once

// Phase I-4: the engine's 2D fluid simulation as a texture any material, screen effect or UI
// background can sample (shaders/common/fluid_sample.slang). The simulation runs once on a CPU worker
// thread and is recorded as 64 looping frames with motion vectors, so on the GPU it costs texture
// samples only. The same solver bakes the VFX flipbooks (vfx_flipbook.hpp).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render {

/// ink: two dyes stirred in a periodic box (tiles in x and y). smoke / fire: one upright plume that
/// fades out at the border.
inline constexpr std::array<std::string_view, 3> kFluidTextureSources{"ink", "smoke", "fire"};
inline constexpr u32 kFluidTextureFrames = 64;

struct FluidTextureDesc {
    std::string source = "ink";
    /// 0 (thin, curly) .. 1 (syrup). Quantized to steps of 1/20: every step is another bake.
    f32 viscosity = 0.1f;
    u32 resolution = 128; ///< 32 | 64 | 128 | 256
    u32 seed = 0;

    [[nodiscard]] bool operator==(const FluidTextureDesc&) const = default;
};

/// RGBA8 frames, every mip of frame 0 first: R = colour mix (dye ratio, shade, heat), G = density,
/// BA = motion to the next frame (uv, 0.5 + d / (2 * kVfxFlipbookMaxMotion)).
struct FluidTextureImage {
    u32 resolution = 0;
    u32 mips = 0;
    f32 frames_per_second = 24.0f; ///< playback rate at speed 1
    std::vector<std::vector<u8>> levels; ///< [frame * mips + mip]
};

/// Deterministic bake (same description, same bytes).
[[nodiscard]] Result<FluidTextureImage> bake_fluid_texture(const FluidTextureDesc& desc);

struct FluidTexture {
    rhi::TextureHandle texture{}; ///< Texture2DArray, 64 slices; invalid while the bake runs
    f32 frames_per_second = 24.0f;
};

/// GPU textures by description. Bakes run on worker threads; the least recently used textures beyond
/// kMaxTextures are freed.
class FluidTextureCache {
public:
    static constexpr usize kMaxTextures = 8;

    FluidTextureCache();
    ~FluidTextureCache();
    FluidTextureCache(FluidTextureCache&&) noexcept;
    FluidTextureCache& operator=(FluidTextureCache&&) noexcept;

    /// Texture for `desc`, starting its bake on first use. `wait` blocks until it is ready (captures,
    /// profiling); otherwise the handle stays invalid until a later call finds the bake done.
    [[nodiscard]] Result<FluidTexture> acquire(rhi::IRhiDevice& device, const FluidTextureDesc& desc, bool wait);
    [[nodiscard]] usize size() const noexcept;
    [[nodiscard]] u64 gpu_bytes() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
