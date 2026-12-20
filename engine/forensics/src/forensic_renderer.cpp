// Item 205 (Phase D1-c): forensic GPU passes (forensic_renderer.hpp). Shaders:
// shaders/forensics/forensic_{scan,hologram,overlay}.slang, compiled once at initialize.
#include "forensic_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <glm/gtc/type_ptr.hpp>
#include <system_error>

namespace yr::forensics {

namespace {

constexpr u64 kSlotBytes = 256;
constexpr u32 kSlotsPerFrame = 256;
constexpr u32 kRingFrames = 4;
constexpr u32 kMaxScanTargets = 200;
constexpr u32 kMaxHolograms = 32;
constexpr f32 kDepthTolerance = 0.015f;

struct alignas(16) ScanDrawGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> model{};
    std::array<f32, 4> params{};
};
struct alignas(16) ScanCompositeGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> origin_radius{};
    std::array<f32, 4> wave{};
    std::array<u32, 4> size_flags{};
};
struct alignas(16) HoloDrawGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> model{};
    std::array<f32, 4> color{};
    std::array<f32, 4> params{};
    std::array<f32, 4> camera_pos{};
};
struct alignas(16) OverlayFrameGpu {
    std::array<f32, 4> screen{};
    std::array<f32, 4> proj_z{};
};
static_assert(sizeof(ScanDrawGpu) <= kSlotBytes && sizeof(ScanCompositeGpu) <= kSlotBytes &&
              sizeof(HoloDrawGpu) <= kSlotBytes && sizeof(OverlayFrameGpu) <= kSlotBytes);

[[nodiscard]] std::array<f32, 16> arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), glm::value_ptr(m), sizeof(a));
    return a;
}
[[nodiscard]] Mat4 mat(const std::array<f32, 16>& a) {
    Mat4 m(1.0f);
    std::memcpy(glm::value_ptr(m), a.data(), sizeof(a));
    return m;
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> resolve_shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "forensics";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate / "forensic_scan.slang", ec)) return candidate.lexically_normal();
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
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/forensics/forensic_scan.slang.");
}

template <class T>
void put(std::vector<u8>& slots, u32 slot, const T& v) {
    std::memcpy(slots.data() + slot * kSlotBytes, &v, sizeof(T));
}

} // namespace

struct ForensicRenderer::Impl {
    bool ready = false;
    asset::MsdfAtlas atlas;
    rhi::ShaderHandle mask_vs, mask_fs, composite_cs, holo_vs, holo_depth_fs, holo_fs, overlay_vs, overlay_fs;
    rhi::PipelineHandle mask_pso, holo_depth_pso, holo_pso, holo_nodepth_pso, overlay_pso;
    rhi::ComputePipelineHandle composite_pso;
    rhi::BufferHandle ubo, styles, quads;
    rhi::TextureHandle atlas_tex;
    rhi::SamplerHandle sampler;
    u64 frame = 0;

    void release(rhi::IRhiDevice& d) {
        for (auto* s : {&mask_vs, &mask_fs, &composite_cs, &holo_vs, &holo_depth_fs, &holo_fs, &overlay_vs, &overlay_fs}) {
            if (s->is_valid()) d.destroy_shader(*s);
            *s = {};
        }
        for (auto* p : {&mask_pso, &holo_depth_pso, &holo_pso, &holo_nodepth_pso, &overlay_pso}) {
            if (p->is_valid()) d.destroy_pipeline(*p);
            *p = {};
        }
        if (composite_pso.is_valid()) d.destroy_compute_pipeline(composite_pso);
        composite_pso = {};
        for (auto* b : {&ubo, &styles, &quads}) {
            if (b->is_valid()) d.destroy_buffer(*b);
            *b = {};
        }
        if (atlas_tex.is_valid()) d.destroy_texture(atlas_tex);
        atlas_tex = {};
        if (sampler.is_valid()) d.destroy_sampler(sampler);
        sampler = {};
        ready = false;
    }

    Result<void> create(rhi::IRhiDevice& d) {
        auto dir = resolve_shader_dir();
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        const auto compile = [&](rhi::ShaderHandle& out, const char* file, const char* entry,
                                 rhi::ShaderStage stage) -> Result<void> {
            auto c = (*compiler)->compile({.source_path = utf8(*dir / file),
                                           .entry_point = entry,
                                           .target = asset::ShaderTarget::SpirV,
                                           .include_dirs = {utf8(*dir)},
                                           .defines = {"YR_REVERSED_Z"},
                                           .debug_info = true});
            if (!c) return std::unexpected(c.error());
            auto s = d.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                      .debug_name = std::string("forensic_") + entry});
            if (!s) return std::unexpected(s.error());
            out = *s;
            return {};
        };
        using S = rhi::ShaderStage;
        for (auto r : {compile(mask_vs, "forensic_scan.slang", "vs_mask", S::Vertex),
                       compile(mask_fs, "forensic_scan.slang", "fs_mask", S::Fragment),
                       compile(composite_cs, "forensic_scan.slang", "cs_composite", S::Compute),
                       compile(holo_vs, "forensic_hologram.slang", "vs_main", S::Vertex),
                       compile(holo_depth_fs, "forensic_hologram.slang", "fs_depth", S::Fragment),
                       compile(holo_fs, "forensic_hologram.slang", "fs_color", S::Fragment),
                       compile(overlay_vs, "forensic_overlay.slang", "vs_main", S::Vertex),
                       compile(overlay_fs, "forensic_overlay.slang", "fs_main", S::Fragment)}) {
            if (!r) return r;
        }
        using rhi::BindingKind;
        using B = rhi::ResourceBindingDesc;
        const B cbv{.binding = 0, .kind = BindingKind::ConstantBuffer};
        const B depth_srv{.binding = 1, .is_texture = true, .kind = BindingKind::TextureSrv};
        const rhi::VertexAttribute pos{.semantic_name = "POSITION", .format = rhi::Format::RGB32_FLOAT,
                                       .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position))};
        const rhi::VertexAttribute nrm{.semantic_name = "NORMAL", .format = rhi::Format::RGB32_FLOAT,
                                       .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, normal))};
        const auto gfx = [&](rhi::PipelineHandle& out, rhi::GraphicsPipelineDesc desc) -> Result<void> {
            auto p = d.create_graphics_pipeline(desc);
            if (!p) return std::unexpected(p.error());
            out = *p;
            return {};
        };
        const u8 rgb = rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB;
        for (auto r : {
                 gfx(mask_pso, {.vertex_shader = mask_vs, .fragment_shader = mask_fs, .vertex_attributes = {pos},
                                .bindings = {cbv, depth_srv}, .vertex_stride_bytes = sizeof(asset::Vertex),
                                .color_formats = {rhi::Format::R16_FLOAT}, .depth_format = rhi::Format::D32_FLOAT,
                                .depth_test = true, .depth_write = true, .cull_back = false,
                                .debug_name = "forensic_scan_mask", .depth_compare = rhi::CompareOp::GreaterOrEqual}),
                 gfx(holo_depth_pso, {.vertex_shader = holo_vs, .fragment_shader = holo_depth_fs,
                                      .vertex_attributes = {pos, nrm}, .bindings = {cbv, depth_srv},
                                      .vertex_stride_bytes = sizeof(asset::Vertex), .color_formats = {},
                                      .depth_format = rhi::Format::D32_FLOAT, .depth_test = true, .depth_write = true,
                                      .cull_back = false, .debug_name = "forensic_holo_depth",
                                      .depth_compare = rhi::CompareOp::GreaterOrEqual}),
                 gfx(holo_pso, {.vertex_shader = holo_vs, .fragment_shader = holo_fs, .vertex_attributes = {pos, nrm},
                                .bindings = {cbv, depth_srv}, .vertex_stride_bytes = sizeof(asset::Vertex),
                                .color_formats = {rhi::Format::RGBA8_UNORM}, .depth_format = rhi::Format::D32_FLOAT,
                                .depth_test = true, .depth_write = false, .cull_back = false,
                                .debug_name = "forensic_holo", .blend_enable = true,
                                .depth_compare = rhi::CompareOp::GreaterOrEqual, .color_write_masks = {rgb},
                                .blend_equation = rhi::BlendEquation::Additive}),
                 gfx(holo_nodepth_pso, {.vertex_shader = holo_vs, .fragment_shader = holo_fs,
                                        .vertex_attributes = {pos, nrm}, .bindings = {cbv, depth_srv},
                                        .vertex_stride_bytes = sizeof(asset::Vertex),
                                        .color_formats = {rhi::Format::RGBA8_UNORM},
                                        .depth_format = rhi::Format::Unknown, .depth_test = false,
                                        .depth_write = false, .cull_back = false,
                                        .debug_name = "forensic_holo_additive", .blend_enable = true,
                                        .color_write_masks = {rgb}, .blend_equation = rhi::BlendEquation::Additive}),
                 gfx(overlay_pso, {.vertex_shader = overlay_vs, .fragment_shader = overlay_fs,
                                   .bindings = {cbv, B{.binding = 1, .kind = BindingKind::StorageBufferSrv},
                                                B{.binding = 2, .is_texture = true, .kind = BindingKind::TextureSrv},
                                                B{.binding = 3, .kind = BindingKind::Sampler},
                                                B{.binding = 4, .is_texture = true, .kind = BindingKind::TextureSrv}},
                                   .color_formats = {rhi::Format::RGBA8_UNORM}, .depth_format = rhi::Format::Unknown,
                                   .depth_test = false, .depth_write = false, .cull_back = false,
                                   .debug_name = "forensic_overlay", .blend_enable = true,
                                   .color_write_masks = {rgb}, .blend_equation = rhi::BlendEquation::Alpha})}) {
            if (!r) return r;
        }
        auto cp = d.create_compute_pipeline(
            {.compute_shader = composite_cs,
             .bindings = {cbv, B{.binding = 1, .is_texture = true, .kind = BindingKind::TextureSrv},
                          B{.binding = 2, .is_texture = true, .kind = BindingKind::TextureSrv},
                          B{.binding = 3, .kind = BindingKind::StorageBufferSrv},
                          B{.binding = 4, .is_texture = true, .kind = BindingKind::TextureUav}},
             .debug_name = "forensic_scan_composite"});
        if (!cp) return std::unexpected(cp.error());
        composite_pso = *cp;
        const auto buffer = [&](rhi::BufferHandle& out, u64 bytes, bool uniform, const char* name) -> Result<void> {
            auto b = d.create_buffer({.size_bytes = bytes, .uniform_buffer = uniform, .storage_buffer = !uniform,
                                      .debug_name = name});
            if (!b) return std::unexpected(b.error());
            out = *b;
            return {};
        };
        for (auto r : {buffer(ubo, kSlotBytes * kSlotsPerFrame * kRingFrames, true, "forensic_ubo"),
                       buffer(styles, 256u * 16u * kRingFrames, false, "forensic_styles"),
                       buffer(quads, u64{detail::kMaxOverlayQuads} * sizeof(detail::OverlayQuadGpu) * kRingFrames,
                              false, "forensic_overlay_quads")}) {
            if (!r) return r;
        }
        if (atlas.width > 0 && atlas.height > 0) {
            auto t = d.create_texture({.width = atlas.width, .height = atlas.height,
                                       .format = rhi::Format::RGBA8_UNORM, .debug_name = "forensic_msdf_atlas"});
            if (!t) return std::unexpected(t.error());
            atlas_tex = *t;
            if (auto r = d.upload_texture(atlas_tex, atlas.rgba); !r) return r;
        }
        auto s = d.create_sampler({.mip_filter = rhi::FilterMode::Linear, .debug_name = "forensic_linear"});
        if (!s) return std::unexpected(s.error());
        sampler = *s;
        return {};
    }
};

ForensicRenderer::ForensicRenderer() : impl_(std::make_unique<Impl>()) {}
ForensicRenderer::~ForensicRenderer() = default;

Result<void> ForensicRenderer::initialize(rhi::IRhiDevice& device, const asset::MsdfAtlas& atlas) {
    destroy(device);
    impl_->atlas = atlas;
    if (auto r = impl_->create(device); !r) {
        device.wait_idle();
        impl_->release(device);
        return r;
    }
    impl_->ready = true;
    return {};
}

bool ForensicRenderer::initialized() const noexcept { return impl_ && impl_->ready; }

void ForensicRenderer::destroy(rhi::IRhiDevice& device) {
    if (impl_ && (impl_->ready || impl_->ubo.is_valid())) {
        device.wait_idle();
        impl_->release(device);
    }
}

Mat4 ForensicRenderer::unjittered_view_proj(const render::PbrCameraData& camera) noexcept {
    Mat4 proj = mat(camera.proj);
    const f32 w = static_cast<f32>((std::max)(camera.width, 1u));
    const f32 h = static_cast<f32>((std::max)(camera.height, 1u));
    proj[2][0] += (2.0f * camera.jitter[0]) / w; // undo runtime_frame.cpp's TAA jitter
    proj[2][1] -= (2.0f * camera.jitter[1]) / h;
    return proj * mat(camera.view);
}

Result<ForensicPassStats> ForensicRenderer::register_with_rdg(render::RenderGraph& graph, const ForensicFrame& f) {
    Impl* impl = impl_.get();
    if (!impl->ready) return make_error(ErrorCode::InvalidArgument, "ForensicRenderer must be initialized first.");
    ForensicPassStats st;
    const u32 width = (std::max)(f.camera.width, 1u);
    const u32 height = (std::max)(f.camera.height, 1u);
    const Mat4 vp = unjittered_view_proj(f.camera);
    const u32 ring = static_cast<u32>(impl->frame++ % kRingFrames);
    auto slots = std::make_shared<std::vector<u8>>();
    u32 used = 0;
    const auto slot = [&]() {
        if (slots->size() < (used + 1u) * kSlotBytes) slots->resize((used + 1u) * kSlotBytes, 0);
        return used++;
    };

    const bool scan = f.scan_active && !f.scan.targets.empty();
    struct MaskDraw {
        ForensicMesh mesh;
        u32 slot;
    };
    auto mask_draws = std::make_shared<std::vector<MaskDraw>>();
    u32 composite_slot = 0;
    if (scan) {
        const std::array<f32, 16> scan_vp = f.scan.jittered_mask ? f.camera.view_proj : arr(vp);
        for (const ScanTarget& t : f.scan.targets) {
            if (mask_draws->size() >= kMaxScanTargets || t.id == 0u || t.id > 255u || t.mesh.index_count == 0u) continue;
            const u32 s = slot();
            put(*slots, s, ScanDrawGpu{.view_proj = scan_vp, .model = t.mesh.model,
                                       .params = {static_cast<f32>(t.id), kDepthTolerance, 0.0f, 0.0f}});
            mask_draws->push_back({t.mesh, s});
        }
        composite_slot = slot();
        put(*slots, composite_slot,
            ScanCompositeGpu{.inv_view_proj = f.camera.inv_view_proj,
                             .origin_radius = {f.scan.origin[0], f.scan.origin[1], f.scan.origin[2], f.scan.wave_radius_m},
                             .wave = {f.scan.wave_width_m, f.scan.range_m, f.scan.time_s, f.scan.outline_px},
                             .size_flags = {width, height, f.scan.xray ? 1u : 0u, 0u}});
        st.scan = !mask_draws->empty();
        st.scan_targets = static_cast<u32>(mask_draws->size());
    }
    auto holo_draws = std::make_shared<std::vector<MaskDraw>>();
    for (const HologramDraw& h : f.holograms) {
        if (holo_draws->size() >= kMaxHolograms || h.mesh.index_count == 0u) continue;
        const u32 s = slot();
        put(*slots, s, HoloDrawGpu{.view_proj = arr(vp), .model = h.mesh.model,
                                   .color = {h.color[0], h.color[1], h.color[2], h.intensity},
                                   .params = {h.fresnel_power, h.scanline_density, h.flicker, f.time_s},
                                   .camera_pos = {f.camera.position[0], f.camera.position[1], f.camera.position[2],
                                                  kDepthTolerance}});
        holo_draws->push_back({h.mesh, s});
    }
    st.holograms = static_cast<u32>(holo_draws->size());
    detail::OverlayBuildStats ob;
    auto quads = std::make_shared<std::vector<detail::OverlayQuadGpu>>(
        detail::build_overlay_quads(f, impl->atlas, vp, mat(f.camera.view), width, height, ob));
    if (!impl->atlas_tex.is_valid()) {
        std::erase_if(*quads, [](const auto& q) { return q.meta[0] == detail::kQuadGlyph; });
    }
    st.line_segments = ob.segments;
    st.glyphs = ob.glyphs;
    st.overlay_quads = static_cast<u32>(quads->size());
    u32 overlay_slot = 0;
    if (!quads->empty()) {
        overlay_slot = slot();
        const Mat4 proj = mat(f.camera.proj);
        put(*slots, overlay_slot,
            OverlayFrameGpu{.screen = {static_cast<f32>(width), static_cast<f32>(height), 1.0f / static_cast<f32>(width),
                                       1.0f / static_cast<f32>(height)},
                            .proj_z = {proj[2][2], proj[3][2], impl->atlas.px_range,
                                       static_cast<f32>(impl->atlas.cell_height_px)}});
    }
    if (!st.scan && holo_draws->empty() && quads->empty()) return st;
    if (used > kSlotsPerFrame) return make_error(ErrorCode::InvalidArgument, "Too many forensic draws this frame.");

    // Every constant of the frame goes up in one upload (first pass of the frame), into this
    // frame's ring region: a frame still on the GPU never sees a later frame's data.
    const u64 ubo_base = u64{ring} * kSlotsPerFrame * kSlotBytes;
    auto uploaded = std::make_shared<bool>(false);
    auto styles = std::make_shared<std::array<std::array<f32, 4>, 256>>();
    for (u32 i = 0; i < 256u; ++i) {
        const ScanStyle& s = f.scan.styles[i];
        (*styles)[i] = {s.color[0], s.color[1], s.color[2], s.revealed};
    }
    const u64 styles_base = u64{ring} * 256u * 16u;
    const u64 quads_base = u64{ring} * detail::kMaxOverlayQuads * sizeof(detail::OverlayQuadGpu);
    auto upload = [impl, slots, uploaded, styles, styles_base, quads, quads_base, ubo_base, scan = st.scan](
                      rhi::IRhiDevice& d) -> Result<void> {
        if (*uploaded) return {};
        *uploaded = true;
        if (auto r = d.upload_buffer(impl->ubo, *slots, ubo_base); !r) return r;
        if (scan) {
            if (auto r = d.upload_buffer(impl->styles, {reinterpret_cast<const u8*>(styles->data()), sizeof(*styles)},
                                         styles_base);
                !r) {
                return r;
            }
        }
        if (!quads->empty()) {
            return d.upload_buffer(impl->quads, {reinterpret_cast<const u8*>(quads->data()),
                                                 quads->size() * sizeof(detail::OverlayQuadGpu)}, quads_base);
        }
        return {};
    };
    const auto add = [&](render::RdgPassDesc desc, render::RdgPassCallback cb) -> Result<void> {
        auto set = graph.set_pass_callback(desc.name, cb);
        if (set || set.error().code != ErrorCode::NotFound) return set;
        return graph.add_pass(desc, std::move(cb));
    };
    const auto resource = [&](const char* name, const char* format) -> Result<void> {
        auto r = graph.add_resource({.name = name, .format = format, .render_target = true});
        if (!r && r.error().code != ErrorCode::AlreadyExists) return r;
        return {};
    };
    const auto bind_slot = [impl, ubo_base](rhi::IRhiCommandList& cmd, u32 s) {
        cmd.set_uniform_buffer(0, 0, impl->ubo, ubo_base + u64{s} * kSlotBytes, kSlotBytes);
    };

    if (st.scan) {
        if (auto r = resource("forensic_mask", "R16_FLOAT"); !r) return std::unexpected(r.error());
        if (auto r = resource("forensic_mask_depth", "D32_FLOAT"); !r) return std::unexpected(r.error());
        auto mask_cb = [impl, mask_draws, upload, bind_slot](rhi::IRhiCommandList& cmd,
                                                             const render::RdgExecutionContext& ctx) -> Result<void> {
            if (auto r = upload(*ctx.device); !r) return r;
            cmd.begin_render_pass({.color_targets = {ctx.texture("forensic_mask")},
                                   .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true}},
                                   .depth_target = ctx.texture("forensic_mask_depth"),
                                   .clear_depth = true,
                                   .depth_clear_value = 0.0f,
                                   .width = ctx.width,
                                   .height = ctx.height,
                                   .debug_name = "forensic_scan_mask"});
            cmd.set_pipeline(impl->mask_pso);
            cmd.set_texture(0, 1, ctx.texture("depth"));
            for (const MaskDraw& m : *mask_draws) {
                bind_slot(cmd, m.slot);
                cmd.set_vertex_buffer(0, m.mesh.vertex_buffer, 0);
                cmd.set_index_buffer(m.mesh.index_buffer, 0, true);
                cmd.draw_indexed({.index_count = m.mesh.index_count, .first_index = m.mesh.first_index});
            }
            cmd.end_render_pass();
            return {};
        };
        if (auto r = add({.name = "forensic_scan_mask", .type = render::RdgPassType::Graphics,
                          .shader = "shaders/forensics/forensic_scan.slang", .reads = {"depth"},
                          .writes = {"forensic_mask", "forensic_mask_depth"}},
                         std::move(mask_cb));
            !r) {
            return std::unexpected(r.error());
        }
        auto comp_cb = [impl, composite_slot, styles_base, bind_slot](
                           rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
            cmd.set_compute_pipeline(impl->composite_pso);
            bind_slot(cmd, composite_slot);
            cmd.set_texture(0, 1, ctx.texture("forensic_mask"));
            cmd.set_texture(0, 2, ctx.texture("depth"));
            cmd.set_storage_buffer(0, 3, impl->styles, styles_base, 256u * 16u);
            cmd.set_storage_texture(0, 4, ctx.texture("final_ldr"));
            cmd.dispatch((ctx.width + 7u) / 8u, (ctx.height + 7u) / 8u, 1u, "forensic_scan_composite");
            return {};
        };
        if (auto r = add({.name = "forensic_scan_composite", .type = render::RdgPassType::Compute,
                          .shader = "shaders/forensics/forensic_scan.slang",
                          .reads = {"forensic_mask", "depth", "final_ldr"}, .writes = {"final_ldr"}},
                         std::move(comp_cb));
            !r) {
            return std::unexpected(r.error());
        }
    }
    if (!holo_draws->empty()) {
        const bool prepass = f.holo_prepass;
        const auto draw_all = [holo_draws, bind_slot](rhi::IRhiCommandList& cmd) {
            for (const MaskDraw& m : *holo_draws) {
                bind_slot(cmd, m.slot);
                cmd.set_vertex_buffer(0, m.mesh.vertex_buffer, 0);
                cmd.set_index_buffer(m.mesh.index_buffer, 0, true);
                cmd.draw_indexed({.index_count = m.mesh.index_count, .first_index = m.mesh.first_index});
            }
        };
        if (prepass) {
            if (auto r = resource("forensic_holo_depth", "D32_FLOAT"); !r) return std::unexpected(r.error());
            auto depth_cb = [impl, upload, draw_all](rhi::IRhiCommandList& cmd,
                                                     const render::RdgExecutionContext& ctx) -> Result<void> {
                if (auto r = upload(*ctx.device); !r) return r;
                cmd.begin_render_pass({.depth_target = ctx.texture("forensic_holo_depth"), .clear_depth = true,
                                       .depth_clear_value = 0.0f, .width = ctx.width, .height = ctx.height,
                                       .debug_name = "forensic_holo_depth"});
                cmd.set_pipeline(impl->holo_depth_pso);
                cmd.set_texture(0, 1, ctx.texture("depth"));
                draw_all(cmd);
                cmd.end_render_pass();
                return {};
            };
            if (auto r = add({.name = "forensic_holo_depth", .type = render::RdgPassType::Graphics,
                              .shader = "shaders/forensics/forensic_hologram.slang", .reads = {"depth"},
                              .writes = {"forensic_holo_depth"}},
                             std::move(depth_cb));
                !r) {
                return std::unexpected(r.error());
            }
        }
        auto color_cb = [impl, upload, draw_all, prepass](rhi::IRhiCommandList& cmd,
                                                          const render::RdgExecutionContext& ctx) -> Result<void> {
            if (auto r = upload(*ctx.device); !r) return r;
            cmd.begin_render_pass({.color_targets = {ctx.texture("final_ldr")},
                                   .clear_colors = {{.should_clear = false}},
                                   .depth_target = prepass ? ctx.texture("forensic_holo_depth") : rhi::TextureHandle{},
                                   .clear_depth = false,
                                   .width = ctx.width,
                                   .height = ctx.height,
                                   .debug_name = "forensic_holo"});
            cmd.set_pipeline(prepass ? impl->holo_pso : impl->holo_nodepth_pso);
            cmd.set_texture(0, 1, ctx.texture("depth"));
            draw_all(cmd);
            cmd.end_render_pass();
            return {};
        };
        std::vector<std::string> reads = {"depth", "final_ldr"};
        if (prepass) reads.push_back("forensic_holo_depth");
        if (auto r = add({.name = "forensic_holo", .type = render::RdgPassType::Graphics,
                          .shader = "shaders/forensics/forensic_hologram.slang", .reads = std::move(reads),
                          .writes = {"final_ldr"}},
                         std::move(color_cb));
            !r) {
            return std::unexpected(r.error());
        }
    }
    if (!quads->empty()) {
        const u32 count = static_cast<u32>(quads->size());
        auto overlay_cb = [impl, upload, bind_slot, overlay_slot, quads_base, count](
                              rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
            if (auto r = upload(*ctx.device); !r) return r;
            cmd.begin_render_pass({.color_targets = {ctx.texture("final_ldr")},
                                   .clear_colors = {{.should_clear = false}},
                                   .width = ctx.width,
                                   .height = ctx.height,
                                   .debug_name = "forensic_overlay"});
            cmd.set_pipeline(impl->overlay_pso);
            bind_slot(cmd, overlay_slot);
            cmd.set_storage_buffer(0, 1, impl->quads, quads_base, u64{count} * sizeof(detail::OverlayQuadGpu));
            cmd.set_texture(0, 2, impl->atlas_tex.is_valid() ? impl->atlas_tex : ctx.texture("depth"));
            cmd.set_sampler(0, 3, impl->sampler);
            cmd.set_texture(0, 4, ctx.texture("depth"));
            cmd.draw({.vertex_count = count * 6u});
            cmd.end_render_pass();
            return {};
        };
        if (auto r = add({.name = "forensic_overlay", .type = render::RdgPassType::Graphics,
                          .shader = "shaders/forensics/forensic_overlay.slang", .reads = {"depth", "final_ldr"},
                          .writes = {"final_ldr"}},
                         std::move(overlay_cb));
            !r) {
            return std::unexpected(r.error());
        }
    }
    return st;
}

} // namespace yr::forensics
