#include "yunreal/render/spatial_upscaler.hpp"

#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render {

namespace {

struct alignas(16) Fsr1Constants {
    std::array<u32, 2> src_size{};
    std::array<u32, 2> dst_size{};
    f32 sharpness = 1.0f;
    std::array<f32, 3> pad{};
};
static_assert(sizeof(Fsr1Constants) == 32);

constexpr u64 kUboStride = 256;

} // namespace

Result<void> SpatialUpscaler::initialize(rhi::IRhiDevice& device) {
    if (initialized()) return {};
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    using K = rhi::BindingKind;
    const std::vector<rhi::ResourceBindingDesc> bindings{
        {.set = 0, .binding = 0, .kind = K::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
        {.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureUav},
    };
    constexpr std::string_view kFile = "shaders/postfx/fsr1.slang";
    if (auto r = postfx_detail::compile_compute_pipeline(device, **compiler, kFile, "cs_easu", bindings, "Fsr1_EASU",
                                                         easu_, easu_pso_, false);
        !r) {
        destroy(device);
        return r;
    }
    if (auto r = postfx_detail::compile_compute_pipeline(device, **compiler, kFile, "cs_rcas", bindings, "Fsr1_RCAS",
                                                         rcas_, rcas_pso_, false);
        !r) {
        destroy(device);
        return r;
    }
    auto ubo = device.create_buffer({.size_bytes = kUboStride * kUboRing, .uniform_buffer = true, .debug_name = "Fsr1_UBO"});
    if (!ubo) {
        destroy(device);
        return std::unexpected(ubo.error());
    }
    ubo_ = *ubo;
    return {};
}

Result<void> SpatialUpscaler::ensure_targets(rhi::IRhiDevice& device, u32 width, u32 height) {
    if (output_.is_valid() && width == width_ && height == height_) return {};
    if (output_.is_valid()) device.wait_idle();
    destroy_targets(device);
    auto make = [&](const char* name) {
        return device.create_texture({.width = width, .height = height, .format = rhi::Format::RGBA8_UNORM,
                                      .render_target = true, .uav = true, .debug_name = name});
    };
    auto a = make("fsr1_easu");
    if (!a) return std::unexpected(a.error());
    easu_target_ = *a;
    auto b = make("fsr1_output");
    if (!b) {
        destroy_targets(device);
        return std::unexpected(b.error());
    }
    output_ = *b;
    width_ = width;
    height_ = height;
    return {};
}

Result<void> SpatialUpscaler::record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, rhi::TextureHandle src,
                                     u32 src_width, u32 src_height, u32 dst_width, u32 dst_height, f32 sharpness_stops) {
    if (!initialized() || !src.is_valid() || src_width == 0 || src_height == 0 || dst_width == 0 || dst_height == 0) {
        return make_error(ErrorCode::InvalidArgument, "SpatialUpscaler::record needs an initialized upscaler and a source.");
    }
    if (auto r = ensure_targets(device, dst_width, dst_height); !r) return r;
    Fsr1Constants easu{.src_size = {src_width, src_height}, .dst_size = {dst_width, dst_height}};
    Fsr1Constants rcas{.src_size = {dst_width, dst_height}, .dst_size = {dst_width, dst_height},
                       .sharpness = std::exp2(-std::clamp(sharpness_stops, 0.0f, 4.0f))};
    const u32 groups_x = (dst_width + 7u) / 8u;
    const u32 groups_y = (dst_height + 7u) / 8u;
    const auto pass = [&](const Fsr1Constants& c, rhi::ComputePipelineHandle pso, rhi::TextureHandle in,
                          rhi::TextureHandle out, const char* name) -> Result<void> {
        const u64 offset = u64{ubo_next_} * kUboStride;
        ubo_next_ = (ubo_next_ + 1u) % kUboRing;
        if (auto r = device.upload_buffer(ubo_, {reinterpret_cast<const u8*>(&c), sizeof(c)}, offset); !r) return r;
        cmd.set_compute_pipeline(pso);
        cmd.set_uniform_buffer(0, 0, ubo_, offset, kUboStride);
        cmd.set_texture(0, 1, in);
        cmd.set_storage_texture(0, 2, out, 0, 0);
        cmd.dispatch(groups_x, groups_y, 1u, name);
        return {};
    };
    if (auto r = pass(easu, easu_pso_, src, easu_target_, "fsr1_easu"); !r) return r;
    return pass(rcas, rcas_pso_, easu_target_, output_, "fsr1_rcas");
}

void SpatialUpscaler::destroy_targets(rhi::IRhiDevice& device) {
    for (rhi::TextureHandle* t : {&easu_target_, &output_}) {
        if (t->is_valid()) device.destroy_texture(*t);
        *t = {};
    }
    width_ = height_ = 0;
}

void SpatialUpscaler::destroy(rhi::IRhiDevice& device) {
    if (output_.is_valid()) device.wait_idle();
    destroy_targets(device);
    for (rhi::ComputePipelineHandle* p : {&easu_pso_, &rcas_pso_}) {
        if (p->is_valid()) device.destroy_compute_pipeline(*p);
        *p = {};
    }
    for (rhi::ShaderHandle* s : {&easu_, &rcas_}) {
        if (s->is_valid()) device.destroy_shader(*s);
        *s = {};
    }
    if (ubo_.is_valid()) device.destroy_buffer(ubo_);
    ubo_ = {};
}

} // namespace yr::render
