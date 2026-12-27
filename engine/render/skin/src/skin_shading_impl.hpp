#pragma once

// Phase J-3: GPU objects of render::SkinShading, shared by skin_shading.cpp (passes) and skin_shading_setup.cpp.
#include "yunreal/render/skin_shading.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <memory>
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
    // Phase J-3b (skin_shading_face.cpp): each made when the first draw asks for it.
    struct Lashes {
        rhi::BufferHandle buffer;
        u32 strands = 0, cards = 0, columns = 0, per_lid = 0;
    };
    /// Lashes of one skin draw.
    struct LashJob {
        u32 lashes = 0;
        u64 skin_slot = 0, slot = 0;
        rhi::BufferHandle vertices;
        struct alignas(16) Gpu {
            std::array<std::array<f32, 4>, 2> ball{};
            std::array<f32, 4> color{}, params{}, card{}, brow{}, brow_look{};
        } c;
    };
    std::unordered_map<u32, Lashes> lashes;
    std::shared_ptr<asset::IShaderCompiler> compiler;
    rhi::PipelineHandle folds_pipe, half_across_pipe, half_down_pipe, half_resolve_pipe, strand_pipe, card_pipe;
    rhi::PipelineHandle portrait_pipe, portrait_folds_pipe, portrait_eye_pipe; ///< Phase J-4
    rhi::BufferHandle no_tension;
    rhi::SamplerHandle clamp, repeat, shadow_cmp;
    rhi::TextureHandle no_shadow, flat_white, flat_color, flat_gray, flat_normal;
    SkinShadingStats stats;

    [[nodiscard]] Result<void> create(rhi::IRhiDevice& device);
    /// One entry point of shaders/skin (created shaders are kept in `shaders`).
    [[nodiscard]] Result<rhi::ShaderHandle> compile(rhi::IRhiDevice& device, const char* file, const char* entry, rhi::ShaderStage stage,
                                                    const char* define = nullptr, const char* define2 = nullptr);
    [[nodiscard]] Result<void> surface_pipeline(rhi::IRhiDevice& device, rhi::ShaderHandle vs, rhi::ShaderHandle fs, bool folds, const char* name,
                                                rhi::PipelineHandle& out);
    [[nodiscard]] Result<void> ensure_folds(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> ensure_portrait(rhi::IRhiDevice& device, bool folds);
    [[nodiscard]] Result<void> ensure_half(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> ensure_lashes(rhi::IRhiDevice& device);
    [[nodiscard]] Result<void> draw_lashes(rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx, const HairSunShadow& s, std::span<const LashJob> jobs);
    void release(rhi::IRhiDevice& device);
    [[nodiscard]] u64 take_slot() {
        const u64 s = u64{next_slot} * kSkinSlotBytes;
        next_slot = (next_slot + 1u) % kSlots;
        return s;
    }
};

} // namespace yr::render
