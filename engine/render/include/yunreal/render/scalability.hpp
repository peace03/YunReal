#pragma once

#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <array>
#include <string>
#include <string_view>

namespace yr::render {

/// Phase G4-c: what the adapter can carry at 1080p. Picks the default quality preset.
enum class HardwareTier : u32 { Low = 0, Medium, High };

[[nodiscard]] std::string_view to_string(HardwareTier tier) noexcept;

struct HardwareProfile {
    HardwareTier tier = HardwareTier::Low;
    bool hardware_rt = false; ///< RT units in use; false = raster + software probe GI fallback
    std::string reason;       ///< one line for logs / the settings screen
};

/// RT units: >= 7.5 GB High, >= 3.5 GB Medium. No RT units: discrete >= 5.5 GB Medium. Everything
/// else (small VRAM, integrated) Low. Only adapters seen by this project are measured; the
/// thresholds of the others are estimates (docs/experiments/phase_g4c/IMPOSSIBLE.md).
[[nodiscard]] HardwareProfile classify_hardware(const rhi::DeviceCapabilities& caps);

/// Render scales the engine uses (fraction of the output size per axis). A small fixed set, so size
/// changes stay rare and textures are not reallocated for tiny steps.
inline constexpr std::array<f32, 6> kRenderScales{0.5f, 0.59f, 0.67f, 0.77f, 0.85f, 1.0f};

struct DynamicResolutionDesc {
    f32 target_ms = 15.0f; ///< GPU time to stay under
    f32 min_scale = 0.5f;
    f32 max_scale = 1.0f;
    u32 raise_cooldown = 90; ///< frames between a change and the next raise
    u32 drop_cooldown = 20;  ///< frames between a change and the next drop
    [[nodiscard]] bool operator==(const DynamicResolutionDesc&) const noexcept = default;
};

/// Picks a kRenderScales step from measured GPU times (EMA + hysteresis; no GPU work, deterministic).
class DynamicResolution {
public:
    void configure(const DynamicResolutionDesc& desc, f32 start_scale) noexcept;
    /// GPU time of a completed frame (0 = unknown, ignored). Returns the scale of the next frame.
    f32 update(f64 gpu_ms) noexcept;
    [[nodiscard]] f32 scale() const noexcept { return kRenderScales[step_]; }
    [[nodiscard]] const DynamicResolutionDesc& desc() const noexcept { return desc_; }
    [[nodiscard]] u32 changes() const noexcept { return changes_; }

private:
    DynamicResolutionDesc desc_{};
    usize step_ = kRenderScales.size() - 1;
    f64 ema_ms_ = 0.0;
    u32 since_change_ = 0;
    u32 changes_ = 0;
};

/// Internal extent for an output extent: even, at least 16, never above the output.
[[nodiscard]] u32 scaled_extent(u32 output, f32 scale) noexcept;

} // namespace yr::render
