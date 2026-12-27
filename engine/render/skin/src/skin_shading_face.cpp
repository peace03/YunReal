// Phase J-3b: the optional parts of render::SkinShading: expression folds, half-size scattering and eyelashes. No
// pipeline here exists until a draw asks for it.
#include "skin_shading_impl.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::render {

namespace {

constexpr u32 kSegments = 7, kRows = 5, kLayers = 3; ///< kSegments and kRows of skin_lashes.slang

using K = rhi::BindingKind;
using B = rhi::ResourceBindingDesc;
using F = rhi::Format;
using S = rhi::ShaderStage;

[[nodiscard]] B cbv(u32 b) { return {.binding = b, .kind = K::ConstantBuffer}; }
[[nodiscard]] B srv(u32 b) { return {.binding = b, .kind = K::StorageBufferSrv}; }
[[nodiscard]] B tex(u32 b) { return {.binding = b, .is_texture = true, .kind = K::TextureSrv}; }
[[nodiscard]] B smp(u32 b) { return {.binding = b, .kind = K::Sampler}; }

[[nodiscard]] f32 ramp(f32 a, f32 b, f32 x) {
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

std::array<f32, 3> SkinShading::lash_lod(f32 eye_px) noexcept {
    const f32 strands = ramp(48.0f, 72.0f, eye_px);
    const f32 cards = (1.0f - strands) * ramp(9.0f, 15.0f, eye_px);
    return {strands, cards, 1.0f - (std::max)(strands, ramp(9.0f, 15.0f, eye_px))};
}

Result<void> SkinShading::Impl::ensure_folds(rhi::IRhiDevice& device) {
    if (folds_pipe.is_valid()) return {};
    if (!no_tension.is_valid()) {
        auto b = device.create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "skin_no_tension"});
        if (!b) return std::unexpected(b.error());
        no_tension = *b;
    }
    auto vs = compile(device, "skin_surface.slang", "vs_surface", S::Vertex, "SKIN_WRINKLES");
    if (!vs) return std::unexpected(vs.error());
    auto fs = compile(device, "skin_surface.slang", "fs_skin", S::Fragment, "SKIN_WRINKLES");
    if (!fs) return std::unexpected(fs.error());
    return surface_pipeline(device, *vs, *fs, true, "skin_surface_folds", folds_pipe);
}

Result<void> SkinShading::Impl::ensure_portrait(rhi::IRhiDevice& device, bool folds) {
    constexpr const char* kPortrait = "SKIN_PORTRAIT";
    for (const bool with_folds : {false, true}) { // a face at rest is drawn without folds
        rhi::PipelineHandle& skin = with_folds ? portrait_folds_pipe : portrait_pipe;
        if (skin.is_valid() || (with_folds && !folds)) continue;
        const char* also = with_folds ? "SKIN_WRINKLES" : nullptr;
        auto vs = compile(device, "skin_surface.slang", "vs_surface", S::Vertex, kPortrait, also);
        if (!vs) return std::unexpected(vs.error());
        auto fs = compile(device, "skin_surface.slang", "fs_skin", S::Fragment, kPortrait, also);
        if (!fs) return std::unexpected(fs.error());
        if (auto r = surface_pipeline(device, *vs, *fs, with_folds, "skin_portrait", skin); !r) return r;
    }
    if (portrait_eye_pipe.is_valid()) return {};
    auto vs = compile(device, "skin_surface.slang", "vs_surface", S::Vertex);
    if (!vs) return std::unexpected(vs.error());
    auto fs = compile(device, "eye_surface.slang", "fs_eye", S::Fragment, kPortrait);
    if (!fs) return std::unexpected(fs.error());
    return surface_pipeline(device, *vs, *fs, false, "eye_portrait", portrait_eye_pipe);
}

Result<void> SkinShading::Impl::ensure_half(rhi::IRhiDevice& device) {
    if (half_resolve_pipe.is_valid()) return {};
    auto vs = compile(device, "skin_scatter.slang", "vs_fullscreen", S::Vertex);
    if (!vs) return std::unexpected(vs.error());
    struct Pass {
        const char* entry;
        std::vector<B> bindings;
        rhi::PipelineHandle* out;
    };
    for (const Pass& p : {Pass{"fs_half_across", {cbv(0), tex(2), smp(10)}, &half_across_pipe},
                          Pass{"fs_half_down", {cbv(0), tex(2), tex(3), smp(10)}, &half_down_pipe},
                          Pass{"fs_resolve_half", {cbv(0), tex(2), tex(3), tex(4), tex(5), tex(6)}, &half_resolve_pipe}}) {
        auto fs = compile(device, "skin_scatter.slang", p.entry, S::Fragment);
        if (!fs) return std::unexpected(fs.error());
        auto r = device.create_graphics_pipeline({.vertex_shader = *vs, .fragment_shader = *fs, .bindings = p.bindings,
                                                  .color_formats = {F::RGBA16_FLOAT}, .depth_test = false, .depth_write = false,
                                                  .cull_back = false, .debug_name = p.entry});
        if (!r) return std::unexpected(r.error());
        *p.out = *r;
    }
    return {};
}

Result<void> SkinShading::Impl::ensure_lashes(rhi::IRhiDevice& device) {
    if (card_pipe.is_valid()) return {};
    struct Pass {
        const char *vs, *fs;
        rhi::PipelineHandle* out;
    };
    for (const Pass& p : {Pass{"vs_strand", "fs_strand", &strand_pipe}, Pass{"vs_card", "fs_card", &card_pipe}}) {
        auto vs = compile(device, "skin_lashes.slang", p.vs, S::Vertex);
        if (!vs) return std::unexpected(vs.error());
        auto fs = compile(device, "skin_lashes.slang", p.fs, S::Fragment);
        if (!fs) return std::unexpected(fs.error());
        auto r = device.create_graphics_pipeline(
            {.vertex_shader = *vs, .fragment_shader = *fs,
             .bindings = {cbv(0), tex(6), tex(9), smp(10), smp(12), cbv(13), srv(14), srv(15)},
             .color_formats = {F::RGBA16_FLOAT}, .depth_format = F::D32_FLOAT, .depth_write = false, .cull_back = false, .debug_name = p.fs,
             .blend_enable = true, .depth_compare = rhi::CompareOp::GreaterOrEqual,
             .color_write_masks = {rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB}, .blend_equation = rhi::BlendEquation::Premultiplied});
        if (!r) return std::unexpected(r.error());
        *p.out = *r;
    }
    return {};
}

Result<void> SkinShading::prepare(rhi::IRhiDevice& device, bool folds, bool half_res_scatter, bool portrait) {
    if (!impl_->ready) return make_error(ErrorCode::InvalidArgument, "Add a skin surface before its optional passes.");
    if (folds) {
        if (auto r = impl_->ensure_folds(device); !r) return r;
    }
    if (portrait) {
        if (auto r = impl_->ensure_portrait(device, folds); !r) return r;
    }
    return half_res_scatter ? impl_->ensure_half(device) : Result<void>{};
}

Result<u32> SkinShading::add_lashes(rhi::IRhiDevice& device, const SkinLashes& l) {
    if (l.strands.empty() || l.columns < 2u || l.cards.size() % l.columns != 0 || l.per_lid == 0) {
        return make_error(ErrorCode::InvalidArgument, "Lashes need strands and whole card strips.");
    }
    if (!impl_->ready) return make_error(ErrorCode::InvalidArgument, "Lashes need a skin surface first.");
    if (auto r = impl_->ensure_lashes(device); !r) return std::unexpected(r.error());
    std::vector<SkinLash> data(l.strands.begin(), l.strands.end());
    data.insert(data.end(), l.cards.begin(), l.cards.end());
    static_assert(sizeof(SkinLash) == 32);
    const u64 bytes = data.size() * sizeof(SkinLash);
    auto b = device.create_buffer({.size_bytes = bytes, .storage_buffer = true, .debug_name = "skin_lashes"});
    if (!b) return std::unexpected(b.error());
    if (auto r = device.upload_buffer(*b, {reinterpret_cast<const u8*>(data.data()), bytes}); !r) {
        device.destroy_buffer(*b);
        return std::unexpected(r.error());
    }
    const u32 id = impl_->next_id++;
    impl_->lashes.emplace(id, Impl::Lashes{.buffer = *b, .strands = static_cast<u32>(l.strands.size()), .cards = static_cast<u32>(l.cards.size()),
                                           .columns = l.columns, .per_lid = l.per_lid});
    return id;
}

void SkinShading::remove_lashes(rhi::IRhiDevice& device, u32 lashes) {
    if (const auto it = impl_->lashes.find(lashes); it != impl_->lashes.end()) {
        device.destroy_buffer(it->second.buffer);
        impl_->lashes.erase(it);
    }
}

Result<void> SkinShading::Impl::draw_lashes(rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx, const HairSunShadow& s, std::span<const LashJob> jobs) {
    std::vector<LashJob> ready_jobs(jobs.begin(), jobs.end());
    for (LashJob& j : ready_jobs) {
        const Lashes& l = lashes.at(j.lashes);
        // Each layer carries half of the lashes, so three overlap to the strands' density and a half.
        const f32 per_layer = 0.5f * static_cast<f32>(l.per_lid);
        j.c.params[3] = static_cast<f32>(l.columns);
        j.c.card = {static_cast<f32>(l.strands), static_cast<f32>(kLayers), per_layer, (std::min)(j.c.card[3] * per_layer, 0.9f)};
        if (auto r = ctx.device->upload_buffer(ubo, {reinterpret_cast<const u8*>(&j.c), sizeof(j.c)}, j.slot); !r) return r;
    }
    cmd.begin_render_pass({.color_targets = {ctx.texture("hdr_lit")}, .clear_colors = {rhi::ClearColor{.should_clear = false}},
                           .depth_target = ctx.texture("depth"), .clear_depth = false, .width = ctx.width, .height = ctx.height,
                           .debug_name = "skin_lashes"});
    for (const LashJob& j : ready_jobs) {
        const Lashes& l = lashes.at(j.lashes);
        for (const bool strands : {false, true}) {
            if (j.c.params[strands ? 0 : 1] <= 0.0f) continue;
            cmd.set_pipeline(strands ? strand_pipe : card_pipe);
            cmd.set_uniform_buffer(0, 0, ubo, j.skin_slot, kSkinSlotBytes);
            cmd.set_uniform_buffer(0, 13, ubo, j.slot, kSkinSlotBytes);
            cmd.set_texture(0, 6, s.ibl.irradiance_cubemap);
            cmd.set_texture(0, 9, s.csm.cascade_count > 0u && s.csm.shadow_array_tex.is_valid() ? s.csm.shadow_array_tex : no_shadow);
            cmd.set_sampler(0, 10, clamp);
            cmd.set_sampler(0, 12, shadow_cmp);
            cmd.set_storage_buffer(0, 14, l.buffer);
            cmd.set_storage_buffer(0, 15, j.vertices);
            if (strands) {
                cmd.draw({.vertex_count = kSegments * 6u, .instance_count = l.strands});
            } else {
                cmd.draw({.vertex_count = (l.columns - 1u) * (kRows - 1u) * 6u, .instance_count = l.cards / l.columns * kLayers});
            }
        }
    }
    cmd.end_render_pass();
    return {};
}

} // namespace yr::render
