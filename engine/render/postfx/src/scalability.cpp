#include "yunreal/render/scalability.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace yr::render {

std::string_view to_string(HardwareTier tier) noexcept {
    switch (tier) {
        case HardwareTier::High: return "high";
        case HardwareTier::Medium: return "medium";
        default: return "low";
    }
}

HardwareProfile classify_hardware(const rhi::DeviceCapabilities& caps) {
    const f64 gb = static_cast<f64>(caps.dedicated_vram_bytes) / (1024.0 * 1024.0 * 1024.0);
    HardwareProfile p;
    p.hardware_rt = caps.ray_query_supported;
    if (caps.integrated_gpu) {
        p.tier = HardwareTier::Low; // shared memory: the heap size says nothing about speed
    } else if (p.hardware_rt) {
        p.tier = gb >= 7.5 ? HardwareTier::High : gb >= 3.5 ? HardwareTier::Medium : HardwareTier::Low;
    } else {
        p.tier = gb >= 5.5 ? HardwareTier::Medium : HardwareTier::Low;
    }
    p.reason = std::format("{}, {:.1f} GB{}, {}", caps.adapter_name, gb, caps.integrated_gpu ? " shared" : "",
                           p.hardware_rt              ? "hardware ray tracing"
                           : caps.ray_query_emulated ? "ray tracing emulated by the driver (not used)"
                                                     : "no ray tracing");
    return p;
}

void DynamicResolution::configure(const DynamicResolutionDesc& desc, f32 start_scale) noexcept {
    desc_ = desc;
    if (!(desc_.target_ms > 0.0f)) desc_.target_ms = 15.0f;
    desc_.max_scale = std::clamp(desc_.max_scale, kRenderScales.front(), 1.0f);
    desc_.min_scale = std::clamp(desc_.min_scale, kRenderScales.front(), desc_.max_scale);
    const f32 want = std::clamp(start_scale, desc_.min_scale, desc_.max_scale);
    step_ = 0;
    while (step_ + 1 < kRenderScales.size() && kRenderScales[step_ + 1] <= want + 1e-3f) ++step_;
    ema_ms_ = 0.0;
    since_change_ = 0;
    changes_ = 0;
}

f32 DynamicResolution::update(f64 gpu_ms) noexcept {
    if (!(gpu_ms > 0.0) || !std::isfinite(gpu_ms)) return scale();
    // The first samples after a change still time frames of the old size.
    if (++since_change_ <= 4u) {
        ema_ms_ = 0.0;
        return scale();
    }
    // One spike (streaming, shader build) must not drop the resolution: clamp it, then average.
    const f64 sample = ema_ms_ > 0.0 ? (std::min)(gpu_ms, ema_ms_ * 2.0) : gpu_ms;
    ema_ms_ = ema_ms_ > 0.0 ? ema_ms_ + 0.12 * (sample - ema_ms_) : sample;

    const auto allowed = [&](usize s) {
        return kRenderScales[s] >= desc_.min_scale - 1e-3f && kRenderScales[s] <= desc_.max_scale + 1e-3f;
    };
    // Cost model: all of the time scales with pixels. Fixed costs make that too optimistic for a
    // drop (a second step follows after the cooldown) and too pessimistic for a raise (no bouncing).
    const auto predicted = [&](usize s) {
        const f64 r = kRenderScales[s] / kRenderScales[step_];
        return ema_ms_ * r * r;
    };
    usize next = step_;
    if (ema_ms_ > desc_.target_ms && since_change_ > desc_.drop_cooldown) {
        while (next > 0 && allowed(next - 1)) {
            --next;
            if (predicted(next) <= desc_.target_ms * 0.95) break;
        }
    } else if (since_change_ > desc_.raise_cooldown && step_ + 1 < kRenderScales.size() && allowed(step_ + 1) &&
               predicted(step_ + 1) <= desc_.target_ms * 0.85) {
        next = step_ + 1;
    }
    if (next != step_) {
        step_ = next;
        since_change_ = 0;
        ema_ms_ = 0.0;
        ++changes_;
    }
    return scale();
}

u32 scaled_extent(u32 output, f32 scale) noexcept {
    if (scale >= 1.0f || !(scale > 0.0f)) return output;
    const u32 even = static_cast<u32>(std::lround(static_cast<f64>(output) * scale / 2.0)) * 2u;
    return std::clamp(even, (std::min)(16u, output), output);
}

} // namespace yr::render
