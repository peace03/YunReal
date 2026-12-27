// Phase J-3: render::SkinShading pipelines, samplers and fallback textures, and the scattering kernel.
#include "skin_shading_impl.hpp"

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace yr::render {

namespace {

[[nodiscard]] Result<std::filesystem::path> shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto dir = base / "shaders" / "skin";
            std::error_code ec;
            if (std::filesystem::is_regular_file(dir / "skin_surface.slang", ec)) return dir.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/skin/skin_surface.slang.");
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

} // namespace

std::array<std::array<f32, 4>, kSkinKernelTaps> skin_scatter_kernel() noexcept {
    struct Term {
        f32 variance;
        std::array<f32, 3> weight;
    };
    constexpr std::array<Term, 6> kProfile{{{0.0064f, {0.233f, 0.455f, 0.649f}},
                                            {0.0484f, {0.100f, 0.336f, 0.344f}},
                                            {0.187f, {0.118f, 0.198f, 0.0f}},
                                            {0.567f, {0.113f, 0.007f, 0.007f}},
                                            {1.99f, {0.358f, 0.004f, 0.0f}},
                                            {7.41f, {0.078f, 0.0f, 0.0f}}}};
    constexpr f32 kRange = 6.0f;
    constexpr i32 kHalf = static_cast<i32>(kSkinKernelTaps / 2u);
    const auto at = [&](i32 i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kHalf);
        return kRange * t * std::abs(t);
    };
    std::array<std::array<f32, 4>, kSkinKernelTaps> k{};
    std::array<f32, 3> sum{};
    for (i32 i = -kHalf; i <= kHalf; ++i) {
        auto& tap = k[static_cast<usize>(i + kHalf)];
        tap[3] = at(i);
        // Exact mass of each Gaussian between the midpoints to the neighbours: the narrow terms fit no sampling grid.
        const f32 lo = i == -kHalf ? -1e3f : 0.5f * (at(i - 1) + at(i)), hi = i == kHalf ? 1e3f : 0.5f * (at(i) + at(i + 1));
        for (const Term& t : kProfile) {
            const f32 s = 1.0f / std::sqrt(2.0f * t.variance);
            const f32 mass = 0.5f * (std::erf(hi * s) - std::erf(lo * s));
            for (usize c = 0; c < 3; ++c) tap[c] += t.weight[c] * mass;
        }
        for (usize c = 0; c < 3; ++c) sum[c] += tap[c];
    }
    for (auto& tap : k) {
        for (usize c = 0; c < 3; ++c) tap[c] /= sum[c];
    }
    return k;
}

Result<rhi::ShaderHandle> SkinShading::Impl::compile(rhi::IRhiDevice& device, const char* file, const char* entry, rhi::ShaderStage stage,
                                                     const char* define, const char* define2) {
    auto dir = shader_dir();
    if (!dir) return std::unexpected(dir.error());
    if (!compiler) {
        auto made = asset::create_slang_compiler();
        if (!made) return std::unexpected(made.error());
        compiler = std::move(*made);
    }
    std::vector<std::string> defines{"YR_REVERSED_Z"};
    for (const char* d : {define, define2}) {
        if (d != nullptr) defines.emplace_back(d);
    }
    auto c = compiler->compile({.source_path = utf8(*dir / file),
                                .entry_point = entry,
                                .target = asset::ShaderTarget::SpirV,
                                .include_dirs = {utf8(*dir)},
                                .defines = std::move(defines),
                                .debug_info = true});
    if (!c) return std::unexpected(c.error());
    auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                   .debug_name = std::string("skin_") + entry});
    if (s) shaders.push_back(*s);
    return s;
}

Result<void> SkinShading::Impl::surface_pipeline(rhi::IRhiDevice& device, rhi::ShaderHandle vs, rhi::ShaderHandle fs, bool folds, const char* name,
                                                 rhi::PipelineHandle& out) {
    using K = rhi::BindingKind;
    using F = rhi::Format;
    const auto attr = [](const char* semantic, F f, usize offset) {
        return rhi::VertexAttribute{.semantic_name = semantic, .format = f, .offset_bytes = static_cast<u32>(offset), .buffer_slot = 0};
    };
    std::vector<rhi::ResourceBindingDesc> bindings{{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .kind = K::StorageBufferSrv}};
    for (u32 b = 2; b <= 9u; ++b) bindings.push_back({.binding = b, .is_texture = true, .kind = K::TextureSrv});
    for (u32 b = 10; b <= 12u; ++b) bindings.push_back({.binding = b, .kind = K::Sampler});
    if (folds) bindings.push_back({.binding = 13, .kind = K::StorageBufferSrv});
    auto p = device.create_graphics_pipeline({.vertex_shader = vs,
                                              .fragment_shader = fs,
                                              .vertex_attributes = {attr("POSITION", F::RGB32_FLOAT, offsetof(asset::Vertex, position)),
                                                                    attr("NORMAL", F::RGB32_FLOAT, offsetof(asset::Vertex, normal))},
                                              .bindings = bindings,
                                              .vertex_stride_bytes = sizeof(asset::Vertex),
                                              .color_formats = {F::RGBA16_FLOAT, F::R11G11B10_FLOAT, F::RGBA8_UNORM},
                                              .depth_format = F::D32_FLOAT,
                                              .depth_write = false,
                                              .cull_back = false,
                                              .debug_name = name,
                                              .depth_compare = rhi::CompareOp::GreaterOrEqual});
    if (!p) return std::unexpected(p.error());
    out = *p;
    return {};
}

Result<void> SkinShading::Impl::create(rhi::IRhiDevice& device) {
    auto u = device.create_buffer({.size_bytes = kSkinSlotBytes * kSlots, .uniform_buffer = true, .debug_name = "skin_ubo"});
    if (!u) return std::unexpected(u.error());
    ubo = *u;
    using S = rhi::ShaderStage;
    auto vs = compile(device, "skin_surface.slang", "vs_surface", S::Vertex);
    if (!vs) return std::unexpected(vs.error());
    auto skin = compile(device, "skin_surface.slang", "fs_skin", S::Fragment);
    if (!skin) return std::unexpected(skin.error());
    auto eye = compile(device, "eye_surface.slang", "fs_eye", S::Fragment);
    if (!eye) return std::unexpected(eye.error());
    auto screen = compile(device, "skin_scatter.slang", "vs_fullscreen", S::Vertex);
    if (!screen) return std::unexpected(screen.error());
    auto blur = compile(device, "skin_scatter.slang", "fs_blur", S::Fragment);
    if (!blur) return std::unexpected(blur.error());
    auto resolve = compile(device, "skin_scatter.slang", "fs_resolve", S::Fragment);
    if (!resolve) return std::unexpected(resolve.error());

    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    using F = rhi::Format;
    const B cbv{.binding = 0, .kind = K::ConstantBuffer};
    const auto tex = [](u32 b) { return B{.binding = b, .is_texture = true, .kind = K::TextureSrv}; };
    const auto smp = [](u32 b) { return B{.binding = b, .kind = K::Sampler}; };
    if (auto r = surface_pipeline(device, *vs, *skin, false, "skin_surface", skin_pipe); !r) return r;
    if (auto r = surface_pipeline(device, *vs, *eye, false, "eye_surface", eye_pipe); !r) return r;
    const auto full = [&](rhi::ShaderHandle fs, std::vector<B> bindings, const char* name, rhi::PipelineHandle& out) -> Result<void> {
        auto p = device.create_graphics_pipeline({.vertex_shader = *screen, .fragment_shader = fs, .bindings = std::move(bindings),
                                                  .color_formats = {F::RGBA16_FLOAT}, .depth_test = false, .depth_write = false,
                                                  .cull_back = false, .debug_name = name});
        if (!p) return std::unexpected(p.error());
        out = *p;
        return {};
    };
    if (auto r = full(*blur, {cbv, tex(2), smp(10)}, "skin_blur", blur_pipe); !r) return r;
    if (auto r = full(*resolve, {cbv, tex(2), tex(3), tex(4), tex(5), smp(10)}, "skin_resolve", resolve_pipe); !r) return r;

    const auto sampler = [&](rhi::SamplerHandle& out, rhi::SamplerDesc d) -> Result<void> {
        auto s = device.create_sampler(d);
        if (!s) return std::unexpected(s.error());
        out = *s;
        return {};
    };
    using A = rhi::AddressMode;
    if (auto r = sampler(clamp, {.debug_name = "skin_clamp"}); !r) return r;
    if (auto r = sampler(repeat, {.address_u = A::Repeat, .address_v = A::Repeat, .address_w = A::Repeat, .max_anisotropy = 4.0f, .debug_name = "skin_repeat"}); !r) return r;
    if (auto r = sampler(shadow_cmp, {.comparison_enable = true, .compare_op = rhi::CompareOp::LessOrEqual, .debug_name = "skin_shadow_cmp"}); !r) return r;
    auto t = device.create_texture({.format = F::D32_FLOAT, .render_target = true, .debug_name = "skin_no_shadow", .array_size = CsmCascadeData::kMaxCascades});
    if (!t) return std::unexpected(t.error());
    no_shadow = *t;
    const auto flat = [&](rhi::TextureHandle& out, std::array<u8, 4> v, const char* name) -> Result<void> {
        auto f = device.create_texture({.width = 1, .height = 1, .format = F::RGBA8_UNORM, .debug_name = name});
        if (!f) return std::unexpected(f.error());
        out = *f;
        return device.upload_texture(out, v);
    };
    if (auto r = flat(flat_white, {255, 255, 255, 255}, "skin_flat_white"); !r) return r;
    // The means the shader divides the maps by (skin_surface.slang): no map = no variation.
    if (auto r = flat(flat_color, {182, 149, 133, 255}, "skin_flat_color"); !r) return r;
    if (auto r = flat(flat_gray, {144, 144, 144, 255}, "skin_flat_gray"); !r) return r;
    if (auto r = flat(flat_normal, {128, 128, 255, 255}, "skin_flat_normal"); !r) return r;
    ready = true;
    return {};
}

void SkinShading::Impl::release(rhi::IRhiDevice& device) {
    for (auto& [id, s] : surfaces) {
        if (s.bind.is_valid()) device.destroy_buffer(s.bind);
    }
    for (auto& [id, l] : lashes) device.destroy_buffer(l.buffer);
    for (const auto b : {ubo, no_tension}) {
        if (b.is_valid()) device.destroy_buffer(b);
    }
    for (const auto s : shaders) device.destroy_shader(s);
    for (const auto p : {skin_pipe, eye_pipe, blur_pipe, resolve_pipe, folds_pipe, half_across_pipe, half_down_pipe, half_resolve_pipe, strand_pipe, card_pipe,
                         portrait_pipe, portrait_folds_pipe, portrait_eye_pipe}) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    for (const auto s : {clamp, repeat, shadow_cmp}) {
        if (s.is_valid()) device.destroy_sampler(s);
    }
    for (const auto t : {no_shadow, flat_white, flat_color, flat_gray, flat_normal}) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    *this = {};
}

} // namespace yr::render
