#pragma once

// Phase J-3: GPU objects of render::SkinShading, shared by skin_shading.cpp (passes) and skin_shading_setup.cpp.
#include "yunreal/render/skin_shading.hpp"

#include <unordered_map>
#include <vector>

namespace yr::render {

inline constexpr u64 kSkinSlotBytes = 2048; ///< one uniform buffer slot

struct SkinShading::Impl {
    static constexpr u32 kSlots = 64; ///< fresh slot per draw and frame: a recorded frame never sees a later upload
    struct Surface {
        rhi::BufferHandle bind;
        u64 bytes = 0;
    };
    bool ready = false;
    u32 next_id = 1;
    u32 next_slot = 0;
    std::unordered_map<u32, Surface> surfaces;
    rhi::BufferHandle ubo;
    std::vector<rhi::ShaderHandle> shaders;
    rhi::PipelineHandle skin_pipe, eye_pipe, blur_pipe, resolve_pipe;
    rhi::SamplerHandle clamp, repeat, shadow_cmp;
    rhi::TextureHandle no_shadow, flat_white, flat_color, flat_gray, flat_normal;
    SkinShadingStats stats;

    [[nodiscard]] Result<void> create(rhi::IRhiDevice& device);
    void release(rhi::IRhiDevice& device);
    [[nodiscard]] u64 take_slot() {
        const u64 s = u64{next_slot} * kSkinSlotBytes;
        next_slot = (next_slot + 1u) % kSlots;
        return s;
    }
};

} // namespace yr::render
