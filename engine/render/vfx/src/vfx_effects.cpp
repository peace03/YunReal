// AI VFX P2: VfxEffect recipes in the main render graph (see vfx_effects.hpp).
#include "yunreal/render/vfx_effects.hpp"

#include "vfx_review_internal.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/render/vfx_flipbook.hpp"
#include "yunreal/render/vfx_review_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace yr::render {

using namespace vfx_detail;

namespace {

constexpr u64 kUboBytes = 512; // NVRHI: CBV size must be a multiple of 256
constexpr u32 kReadbackRing = 3; // state copied in frame f is read in frame f + 2 (no wait)

template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const T& v) {
    return {reinterpret_cast<const u8*>(&v), sizeof(T)};
}

template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const std::vector<T>& v) {
    return {reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(T)};
}

[[nodiscard]] u32 div_ceil(u32 a, u32 b) { return (a + b - 1u) / b; }

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

} // namespace

struct VfxEffects::Impl {
    rhi::IRhiDevice* rhi = nullptr;
    VfxEffectsDesc desc;
    bool initialized = false;
    bool warned_anchor = false;
    bool warned_limit = false;
    bool warned_irradiance = false;
    /// Instance set whose buffer build failed (warned once): skipped until the set changes.
    std::vector<std::pair<u64, std::string>> failed_keys;

    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle reset_pipe, simulate_pipe;
    rhi::PipelineHandle draw_pipe;
    rhi::SamplerHandle linear_clamp;
    rhi::TextureHandle flipbook_dummy; // 1x1 bound while no layer plays a flipbook
    // Cheap-fake ⑤: resolution "half" effects (2x2-nearest depth, offscreen draw, upsample).
    rhi::ComputePipelineHandle depth_half_pipe;
    rhi::PipelineHandle half_draw_pipe, upsample_pipe;
    rhi::TextureHandle half_color, half_depth; // sized by ensure_half_targets
    u32 half_w = 0, half_h = 0;

    // Per instance set (rebuilt when ids or recipe keys change).
    std::vector<std::pair<u64, std::string>> set_keys;
    std::vector<VfxEffectPlacement> placements;
    PackedLayers packed;
    rhi::BufferHandle ubo, layers_buf, state, history, order_buf;
    rhi::TextureHandle flipbook_atlas; // cheap-fake ①: stacked source atlases (invalid = none used)
    std::array<rhi::BufferHandle, kReadbackRing> staging{};
    std::vector<u8> state_cpu; // latest completed readback (zero = unsorted slot order)
    bool need_reset = false;
    std::vector<std::pair<u32, u32>> spans; // (effect, end quad) in draw order, this frame
    std::vector<f32> anchors_sq;           // per effect: squared camera distance of its bounds centre
    u32 frame = 0;

    ConstantsGpu constants;
    u32 order_quads = 0;
    VfxEffectsStats stats;

    void release_set(rhi::IRhiDevice& device) {
        for (auto* b : {&ubo, &layers_buf, &state, &history, &order_buf}) {
            if (b->is_valid()) device.destroy_buffer(*b);
            *b = {};
        }
        for (auto& b : staging) {
            if (b.is_valid()) device.destroy_buffer(b);
            b = {};
        }
        if (flipbook_atlas.is_valid()) device.destroy_texture(flipbook_atlas);
        flipbook_atlas = {};
        set_keys.clear();
        placements.clear();
        packed = {};
    }

    void release_half_targets(rhi::IRhiDevice& device) {
        for (auto* t : {&half_color, &half_depth}) {
            if (t->is_valid()) device.destroy_texture(*t);
            *t = {};
        }
        half_w = half_h = 0;
    }

    Result<void> ensure_half_targets(rhi::IRhiDevice& device, u32 width, u32 height) {
        const u32 w = div_ceil(width, 2u), h = div_ceil(height, 2u);
        if (w == half_w && h == half_h && half_color.is_valid()) return {};
        device.wait_idle(); // in-flight frames may still read the old targets
        release_half_targets(device);
        auto color = device.create_texture({.width = w, .height = h, .format = rhi::Format::RGBA16_FLOAT,
                                            .render_target = true, .debug_name = "vfx_effects_half_color"});
        if (!color) return std::unexpected(color.error());
        half_color = *color;
        auto depth = device.create_texture({.width = w, .height = h, .format = rhi::Format::R32_FLOAT, .uav = true,
                                            .debug_name = "vfx_effects_half_depth"});
        if (!depth) {
            release_half_targets(device);
            return std::unexpected(depth.error());
        }
        half_depth = *depth;
        half_w = w;
        half_h = h;
        return {};
    }

    void release(rhi::IRhiDevice& device) {
        release_set(device);
        if (reset_pipe.is_valid()) device.destroy_compute_pipeline(reset_pipe);
        if (simulate_pipe.is_valid()) device.destroy_compute_pipeline(simulate_pipe);
        if (draw_pipe.is_valid()) device.destroy_pipeline(draw_pipe);
        if (depth_half_pipe.is_valid()) device.destroy_compute_pipeline(depth_half_pipe);
        if (half_draw_pipe.is_valid()) device.destroy_pipeline(half_draw_pipe);
        if (upsample_pipe.is_valid()) device.destroy_pipeline(upsample_pipe);
        release_half_targets(device);
        depth_half_pipe = {};
        half_draw_pipe = {};
        upsample_pipe = {};
        if (linear_clamp.is_valid()) device.destroy_sampler(linear_clamp);
        if (flipbook_dummy.is_valid()) device.destroy_texture(flipbook_dummy);
        flipbook_dummy = {};
        for (auto s : shaders) {
            if (s.is_valid()) device.destroy_shader(s);
        }
        shaders.clear();
        reset_pipe = {};
        simulate_pipe = {};
        draw_pipe = {};
        linear_clamp = {};
        initialized = false;
    }

    Result<void> create_pipelines(rhi::IRhiDevice& device) {
        auto dir = resolve_shader_dir(desc.shader_dir);
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        const auto compile = [&](std::string_view entry, rhi::ShaderStage stage) -> Result<rhi::ShaderHandle> {
            auto c = (*compiler)->compile({.source_path = utf8(*dir / "vfx_review.slang"),
                                           .entry_point = std::string(entry),
                                           .target = asset::ShaderTarget::SpirV,
                                           .include_dirs = {utf8(*dir)},
                                           .debug_info = true});
            if (!c) return std::unexpected(c.error());
            auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                           .debug_name = std::string(entry)});
            if (!s) return std::unexpected(s.error());
            shaders.push_back(*s);
            return *s;
        };
        using rhi::BindingKind;
        using B = rhi::ResourceBindingDesc;
        const B cbv{.binding = 0, .kind = BindingKind::ConstantBuffer};
        const B layers{.binding = 1, .kind = BindingKind::StorageBufferSrv};
        const B state_rw{.binding = 2, .kind = BindingKind::StorageBufferUav};
        const B state_ro{.binding = 3, .kind = BindingKind::StorageBufferSrv};
        const B history_rw{.binding = 4, .kind = BindingKind::StorageBufferUav};
        const B history_ro{.binding = 5, .kind = BindingKind::StorageBufferSrv};
        const B depth_in{.binding = 11, .is_texture = true, .kind = BindingKind::TextureSrv};
        const B order{.binding = 12, .kind = BindingKind::StorageBufferSrv};
        const B irradiance{.binding = 13, .is_texture = true, .kind = BindingKind::TextureSrv};
        const B sampler{.binding = 14, .kind = BindingKind::Sampler};
        const B flipbook{.binding = 15, .is_texture = true, .kind = BindingKind::TextureSrv};

        auto reset_cs = compile("cs_reset", rhi::ShaderStage::Compute);
        if (!reset_cs) return std::unexpected(reset_cs.error());
        auto sim_cs = compile("cs_simulate", rhi::ShaderStage::Compute);
        if (!sim_cs) return std::unexpected(sim_cs.error());
        auto vs = compile("vs_draw_p2", rhi::ShaderStage::Vertex);
        if (!vs) return std::unexpected(vs.error());
        auto fs = compile("fs_draw_main", rhi::ShaderStage::Fragment);
        if (!fs) return std::unexpected(fs.error());
        auto half_cs = compile("cs_depth_half", rhi::ShaderStage::Compute);
        if (!half_cs) return std::unexpected(half_cs.error());
        auto full_vs = compile("vs_fullscreen", rhi::ShaderStage::Vertex);
        if (!full_vs) return std::unexpected(full_vs.error());
        auto up_fs = compile("fs_upsample", rhi::ShaderStage::Fragment);
        if (!up_fs) return std::unexpected(up_fs.error());

        auto reset = device.create_compute_pipeline(
            {.compute_shader = *reset_cs, .bindings = {cbv, layers, state_rw}, .debug_name = "vfx_effects_reset"});
        if (!reset) return std::unexpected(reset.error());
        reset_pipe = *reset;
        auto sim = device.create_compute_pipeline({.compute_shader = *sim_cs,
                                                   .bindings = {cbv, layers, state_rw, history_rw},
                                                   .debug_name = "vfx_effects_simulate"});
        if (!sim) return std::unexpected(sim.error());
        simulate_pipe = *sim;
        const auto draw_desc = [&](const char* name, u8 write_mask) {
            return rhi::GraphicsPipelineDesc{
                .vertex_shader = *vs,
                .fragment_shader = *fs,
                .bindings = {cbv, layers, state_ro, history_ro, depth_in, order, irradiance, sampler, flipbook},
                .color_formats = {rhi::Format::RGBA16_FLOAT},
                .depth_format = rhi::Format::Unknown, // depth test in the shader (soft particles read it)
                .depth_test = false,
                .depth_write = false,
                .cull_back = false,
                .debug_name = name,
                .blend_enable = true,
                .color_write_masks = {write_mask},
                .blend_equation = rhi::BlendEquation::Premultiplied};
        };
        constexpr u8 kRgb = rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB;
        auto draw = device.create_graphics_pipeline(draw_desc("vfx_effects_draw", kRgb));
        if (!draw) return std::unexpected(draw.error());
        draw_pipe = *draw;
        // Offscreen half-res target: alpha accumulates the coverage the upsample composites with.
        auto half_draw = device.create_graphics_pipeline(draw_desc("vfx_effects_draw_half", static_cast<u8>(kRgb | rhi::kColorWriteA)));
        if (!half_draw) return std::unexpected(half_draw.error());
        half_draw_pipe = *half_draw;
        auto depth_half = device.create_compute_pipeline(
            {.compute_shader = *half_cs,
             .bindings = {depth_in, {.binding = 10, .is_texture = true, .kind = BindingKind::TextureUav}},
             .debug_name = "vfx_effects_depth_half"});
        if (!depth_half) return std::unexpected(depth_half.error());
        depth_half_pipe = *depth_half;
        auto upsample = device.create_graphics_pipeline(
            {.vertex_shader = *full_vs,
             .fragment_shader = *up_fs,
             .bindings = {depth_in, {.binding = 16, .is_texture = true, .kind = BindingKind::TextureSrv},
                          {.binding = 17, .is_texture = true, .kind = BindingKind::TextureSrv}},
             .color_formats = {rhi::Format::RGBA16_FLOAT},
             .depth_format = rhi::Format::Unknown,
             .depth_test = false,
             .depth_write = false,
             .cull_back = false,
             .debug_name = "vfx_effects_upsample",
             .blend_enable = true,
             .color_write_masks = {kRgb},
             .blend_equation = rhi::BlendEquation::Premultiplied});
        if (!upsample) return std::unexpected(upsample.error());
        upsample_pipe = *upsample;
        auto s = device.create_sampler({.mip_filter = rhi::FilterMode::Linear, .debug_name = "vfx_effects_linear_clamp"});
        if (!s) return std::unexpected(s.error());
        linear_clamp = *s;
        auto dummy = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM,
                                            .debug_name = "vfx_effects_flipbook_dummy"});
        if (!dummy) return std::unexpected(dummy.error());
        flipbook_dummy = *dummy;
        const std::array<u8, 4> zero{0, 0, 128, 128};
        return device.upload_texture(flipbook_dummy, zero);
    }

    /// Cheap-fake ①: one RGBA8 atlas with a band per kVfxFlipbookSources entry (bands of sources no
    /// layer plays stay empty), baked at the largest requested cell size.
    Result<void> build_flipbook_atlas(rhi::IRhiDevice& device) {
        if (packed.flipbook_sources == 0u) return {};
        const u32 res = std::clamp(packed.flipbook_resolution, 16u, 256u);
        const u32 band = res * kVfxFlipbookGrid;
        const u32 bands = static_cast<u32>(kVfxFlipbookSources.size());
        std::vector<u8> rgba(static_cast<usize>(band) * band * bands * 4u, 0u);
        for (u32 s = 0; s < bands; ++s) {
            if ((packed.flipbook_sources & (1u << s)) == 0u) continue;
            auto img = cached_vfx_flipbook(kVfxFlipbookSources[s], res, 7u);
            if (!img) return std::unexpected(img.error());
            std::copy((*img)->rgba.begin(), (*img)->rgba.end(), rgba.begin() + static_cast<std::ptrdiff_t>(s) * band * band * 4);
        }
        auto tex = device.create_texture({.width = band, .height = band * bands, .format = rhi::Format::RGBA8_UNORM,
                                          .debug_name = "vfx_effects_flipbook_atlas"});
        if (!tex) return std::unexpected(tex.error());
        flipbook_atlas = *tex;
        return device.upload_texture(flipbook_atlas, rgba);
    }

    Result<void> make_buffer(rhi::IRhiDevice& device, rhi::BufferHandle& out, rhi::BufferDesc d) {
        auto r = device.create_buffer(d);
        if (!r) return std::unexpected(r.error());
        out = *r;
        return {};
    }

    /// New instance set: buffers sized for it, particles restarted on the next simulate.
    Result<void> rebuild(rhi::IRhiDevice& device, std::span<const VfxEffectInstance> instances) {
        device.wait_idle(); // in-flight frames may still read the old buffers
        release_set(device);
        for (const auto& inst : instances) {
            set_keys.emplace_back(inst.id, inst.key);
            placements.push_back({.recipe = *inst.recipe, .offset = inst.position});
        }
        packed = pack_layers(placements);
        const u64 state_bytes = u64{packed.total_slots} * kStateBytes;
        if (auto r = make_buffer(device, ubo, {.size_bytes = kUboBytes, .uniform_buffer = true, .debug_name = "vfx_effects_ubo"}); !r) return r;
        if (auto r = make_buffer(device, layers_buf, {.size_bytes = packed.layers.size() * sizeof(LayerGpu), .storage_buffer = true,
                                                      .debug_name = "vfx_effects_layers"}); !r) return r;
        if (auto r = make_buffer(device, state, {.size_bytes = state_bytes, .storage_buffer = true, .debug_name = "vfx_effects_state"}); !r) return r;
        if (auto r = make_buffer(device, history, {.size_bytes = u64{(std::max)(packed.history_points, 1u)} * kHistoryPointBytes,
                                                   .storage_buffer = true, .debug_name = "vfx_effects_history"}); !r) return r;
        if (auto r = make_buffer(device, order_buf, {.size_bytes = (std::max)(u64{packed.total_vertices / 6u}, u64{1}) * 4u,
                                                     .storage_buffer = true, .debug_name = "vfx_effects_order"}); !r) return r;
        for (auto& b : staging) {
            if (auto r = make_buffer(device, b, {.size_bytes = state_bytes, .cpu_readable = true, .debug_name = "vfx_effects_readback"}); !r) return r;
        }
        if (auto r = build_flipbook_atlas(device); !r) return r;
        state_cpu.assign(state_bytes, 0);
        need_reset = true;
        frame = 0;
        constants = {};
        const u64 seed = placements.front().recipe.seed;
        constants.info = {static_cast<u32>(packed.layers.size()), packed.total_slots, static_cast<u32>(seed & 0xFFFFFFFFu),
                          static_cast<u32>(seed >> 32u)};
        return {};
    }

    [[nodiscard]] u64 lod_layer_mask(const PbrCameraData& cam) const {
        u64 mask = 0;
        u32 bit = 0;
        for (const auto& e : placements) {
            const u32 lod = vfx_select_lod(e.recipe.bounds, e.offset, cam);
            for (const auto& l : e.recipe.layers) mask |= (vfx_layer_in_lod(l, lod) ? u64{1} : u64{0}) << bit++;
        }
        return mask;
    }

    Result<void> plan_frame(rhi::IRhiDevice& device, const PbrCameraData& cam, std::span<const VfxEffectInstance> instances,
                            f32 dt, const VfxEffectsLighting& lighting) {
        for (usize i = 0; i < instances.size(); ++i) placements[i].offset = instances[i].position;
        packed = pack_layers(placements); // emitter positions follow their entities
        if (auto r = device.upload_buffer(layers_buf, bytes_of(packed.layers)); !r) return r;

        // Newest completed readback (two frames old); otherwise keep the previous one.
        std::vector<u8> fresh(state_cpu.size());
        if (auto ready = device.read_buffer(staging[(frame + 1u) % kReadbackRing], fresh); ready && *ready) {
            state_cpu = std::move(fresh);
        }
        const auto& v = cam.view;
        const DrawView view{.cam_pos = cam.position, .forward = {-v[2], -v[6], -v[10]}};
        const auto t0 = std::chrono::steady_clock::now();
        // Dead particles stay listed: the readback is stale and the vertex shader degenerates them.
        spans.clear();
        const auto order = build_draw_order(packed, placements, state_cpu, view, lod_layer_mask(cam), true, &spans);
        anchors_sq.clear();
        for (const auto& e : placements) anchors_sq.push_back(vfx_effect_distance_sq(e.recipe, e.offset, cam.position));
        stats.sort_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        order_quads = static_cast<u32>(order.size());
        if (!order.empty()) {
            if (auto r = device.upload_buffer(order_buf, bytes_of(order)); !r) return r;
        }

        constants.view_proj = cam.view_proj;
        constants.inv_view_proj = cam.inv_view_proj;
        constants.cam_pos = {cam.position[0], cam.position[1], cam.position[2], 0.0f};
        constants.cam_right = {v[0], v[4], v[8], 0.0f};
        constants.cam_up = {v[1], v[5], v[9], 0.0f};
        constants.sim = {dt, 0.0f, 0.0f, 0.0f};
        constants.sun_dir = {lighting.to_sun[0], lighting.to_sun[1], lighting.to_sun[2], 0.0f};
        constants.sun_color = {lighting.sun_radiance[0], lighting.sun_radiance[1], lighting.sun_radiance[2], 0.0f};
        stats.effects = static_cast<u32>(placements.size());
        stats.particles = packed.total_slots;
        return {};
    }

    Result<void> record_simulate(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, u32 width, u32 height) {
        constants.p2 = {1u, width, height, 0u};
        if (auto r = device.upload_buffer(ubo, bytes_of(constants)); !r) return r;
        const u32 groups = div_ceil(packed.total_slots, 64u);
        if (need_reset) {
            cmd.set_compute_pipeline(reset_pipe);
            cmd.set_uniform_buffer(0, 0, ubo, 0, kUboBytes);
            cmd.set_storage_buffer(0, 1, layers_buf);
            cmd.set_storage_buffer(0, 2, state);
            cmd.dispatch(groups, 1, 1, "vfx_effects_reset");
            need_reset = false;
        }
        cmd.set_compute_pipeline(simulate_pipe);
        cmd.set_uniform_buffer(0, 0, ubo, 0, kUboBytes);
        cmd.set_storage_buffer(0, 1, layers_buf);
        cmd.set_storage_buffer(0, 2, state);
        cmd.set_storage_buffer(0, 4, history);
        cmd.dispatch(groups, 1, 1, "vfx_effects_simulate");
        cmd.copy_buffer(state, staging[frame % kReadbackRing], state_cpu.size());
        ++frame;
        return {};
    }

    /// Quads [first, end) of the sorted order list in one render pass.
    void draw_quads(rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx, rhi::TextureHandle target,
                    rhi::TextureHandle depth, rhi::TextureHandle irradiance, u32 first, u32 end) const {
        cmd.begin_render_pass({.color_targets = {target},
                               .clear_colors = {{.should_clear = false}},
                               .width = ctx.width,
                               .height = ctx.height,
                               .debug_name = "vfx_effects_draw"});
        bind_draw(cmd, draw_pipe, depth, irradiance);
        if (end > first) cmd.draw({.vertex_count = (end - first) * 6u, .first_vertex = first * 6u});
        cmd.end_render_pass();
    }

    void bind_draw(rhi::IRhiCommandList& cmd, rhi::PipelineHandle pipe, rhi::TextureHandle depth,
                   rhi::TextureHandle irradiance) const {
        cmd.set_pipeline(pipe);
        cmd.set_uniform_buffer(0, 0, ubo, 0, kUboBytes);
        cmd.set_storage_buffer(0, 1, layers_buf);
        cmd.set_storage_buffer(0, 3, state);
        cmd.set_storage_buffer(0, 5, history);
        cmd.set_texture(0, 11, depth);
        cmd.set_storage_buffer(0, 12, order_buf);
        cmd.set_texture(0, 13, irradiance);
        cmd.set_sampler(0, 14, linear_clamp);
        cmd.set_texture(0, 15, flipbook_atlas.is_valid() ? flipbook_atlas : flipbook_dummy);
    }

    [[nodiscard]] bool effect_is_half(u32 effect) const { return placements[effect].recipe.resolution == "half"; }

    /// Cheap-fake ⑤: every resolution "half" effect, in draw order, into the half-res target, then
    /// composited onto `target` by the depth-aware upsample. Returns false when there was none.
    Result<bool> draw_half(rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx, rhi::TextureHandle target,
                           rhi::TextureHandle depth, rhi::TextureHandle irradiance) {
        std::vector<std::pair<u32, u32>> ranges;
        u32 first = 0;
        for (const auto& [effect, end] : spans) {
            if (end > first && effect_is_half(effect)) ranges.emplace_back(first, end);
            first = end;
        }
        if (ranges.empty()) return false;
        if (auto r = ensure_half_targets(*ctx.device, ctx.width, ctx.height); !r) return std::unexpected(r.error());
        cmd.set_compute_pipeline(depth_half_pipe);
        cmd.set_texture(0, 11, depth);
        cmd.set_storage_texture(0, 10, half_depth);
        cmd.dispatch(div_ceil(half_w, 8u), div_ceil(half_h, 8u), 1, "vfx_effects_depth_half");
        cmd.begin_render_pass({.color_targets = {half_color},
                               .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}}},
                               .width = half_w,
                               .height = half_h,
                               .debug_name = "vfx_effects_draw_half"});
        bind_draw(cmd, half_draw_pipe, half_depth, irradiance);
        for (const auto& [a, b] : ranges) cmd.draw({.vertex_count = (b - a) * 6u, .first_vertex = a * 6u});
        cmd.end_render_pass();
        cmd.begin_render_pass({.color_targets = {target},
                               .clear_colors = {{.should_clear = false}},
                               .width = ctx.width,
                               .height = ctx.height,
                               .debug_name = "vfx_effects_upsample"});
        cmd.set_pipeline(upsample_pipe);
        cmd.set_texture(0, 11, depth);
        cmd.set_texture(0, 16, half_depth);
        cmd.set_texture(0, 17, half_color);
        cmd.draw({.vertex_count = 3u});
        cmd.end_render_pass();
        return true;
    }

    Result<void> record_draw(rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx, rhi::TextureHandle irradiance,
                             const VfxTransparentDraw& transparents) {
        const rhi::TextureHandle target = ctx.texture(desc.output_resource);
        const rhi::TextureHandle depth = ctx.texture(desc.depth_resource);
        if (!target.is_valid() || !depth.is_valid()) {
            return make_error(ErrorCode::NotFound, "VFX effects output or depth texture is missing.");
        }
        auto half = draw_half(cmd, ctx, target, depth, irradiance);
        if (!half) return std::unexpected(half.error());
        if (!transparents && !*half) {
            draw_quads(cmd, ctx, target, depth, irradiance, 0u, order_quads);
            return {};
        }
        // Object-level order: before each effect, the deferred transparents farther than it (and
        // nearer than everything drawn so far) go first; the rest after the last effect. Effects keep
        // their own order (sort_priority may draw a farther effect later). Half-res effects were
        // composited above, behind all of these; consecutive full-res effects share one pass.
        f32 bound = std::numeric_limits<f32>::infinity();
        u32 first = 0, run = 0;
        for (const auto& [effect, end] : spans) {
            if (effect_is_half(effect)) {
                if (first > run) draw_quads(cmd, ctx, target, depth, irradiance, run, first);
                first = run = end;
                continue;
            }
            const f32 a = anchors_sq[effect];
            if (transparents && a < bound) {
                if (first > run) draw_quads(cmd, ctx, target, depth, irradiance, run, first);
                run = first;
                if (auto r = transparents(cmd, ctx, a, bound); !r) return r;
                bound = a;
            }
            first = end;
        }
        if (first > run) draw_quads(cmd, ctx, target, depth, irradiance, run, first);
        return transparents ? transparents(cmd, ctx, 0.0f, bound) : Result<void>{};
    }

    Result<void> register_pass(RenderGraph& graph, const RdgPassDesc& pass, RdgPassCallback cb) {
        auto set = graph.set_pass_callback(pass.name, cb);
        if (set || set.error().code != ErrorCode::NotFound) return set;
        if (!desc.insert_before.empty()) {
            auto added = graph.add_pass_before(desc.insert_before, pass, cb);
            if (added || added.error().code != ErrorCode::NotFound) return added;
            if (!warned_anchor) {
                warned_anchor = true;
                log_warn("VFX effects: insert_before pass '" + desc.insert_before + "' is not in the graph; appended at the end.");
            }
        }
        return graph.add_pass(pass, std::move(cb));
    }
};

VfxEffects::VfxEffects() : impl_(std::make_unique<Impl>()) {}
VfxEffects::~VfxEffects() = default;

Result<void> VfxEffects::initialize(rhi::IRhiDevice& device, const VfxEffectsDesc& desc) {
    if (desc.output_resource.empty() || desc.depth_resource.empty()) {
        return make_error(ErrorCode::InvalidArgument, "VfxEffectsDesc needs an output and a depth resource.");
    }
    destroy(device);
    impl_->desc = desc;
    impl_->rhi = &device;
    if (auto r = impl_->create_pipelines(device); !r) {
        impl_->release(device);
        return r;
    }
    impl_->initialized = true;
    return {};
}

Result<bool> VfxEffects::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                           std::span<const VfxEffectInstance> instances, f32 dt,
                                           const VfxEffectsLighting& lighting, VfxTransparentDraw transparents) {
    Impl* impl = impl_.get();
    if (!impl->initialized) return make_error(ErrorCode::InvalidArgument, "VfxEffects must be initialized first.");
    if (!(dt >= 0.0f) || !std::isfinite(dt)) return make_error(ErrorCode::InvalidArgument, "dt must be finite and non-negative.");
    if (!lighting.irradiance_cubemap.is_valid()) {
        if (!impl->warned_irradiance) {
            impl->warned_irradiance = true;
            log_warn("VFX effects: no IBL irradiance cubemap; VfxEffects are not drawn.");
        }
        return false;
    }
    // Entity id order: the ECS iteration order (it changes when unrelated components or tags are
    // added) must neither restart the effects nor change which ones the caps skip.
    std::vector<const VfxEffectInstance*> sorted;
    for (const auto& inst : instances) {
        const auto& p = inst.position;
        if (inst.recipe && !inst.recipe->layers.empty() && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2])) {
            sorted.push_back(&inst);
        }
    }
    std::ranges::stable_sort(sorted, [](const auto* x, const auto* y) { return x->id < y->id; });
    std::vector<VfxEffectInstance> kept;
    u32 layers = 0;
    u64 slots = 0;
    usize skipped = 0;
    for (const auto* inst : sorted) {
        u64 s = 0;
        for (const auto& l : inst->recipe->layers) s += l.count;
        if (layers + inst->recipe->layers.size() > kVfxMaxLayers || slots + s > kVfxMaxSlots) {
            ++skipped;
            continue;
        }
        layers += static_cast<u32>(inst->recipe->layers.size());
        slots += s;
        kept.push_back(*inst);
    }
    if (skipped > 0 && !impl->warned_limit) {
        impl->warned_limit = true;
        log_warn("VFX effects: " + std::to_string(skipped) + " VfxEffect(s) skipped: all drawn effects share at most " +
                 std::to_string(kVfxMaxLayers) + " layers and " + std::to_string(kVfxMaxSlots) +
                 " particles (taken in entity id order).");
    }
    if (kept.empty()) {
        release_effects();
        return false;
    }

    rhi::IRhiDevice& device = *impl->rhi;
    std::vector<std::pair<u64, std::string>> keys;
    for (const auto& k : kept) keys.emplace_back(k.id, k.key);
    if (keys != impl->set_keys) {
        if (keys == impl->failed_keys) return false; // warned when it failed; retried once the set changes
        if (auto r = impl->rebuild(device, kept); !r) {
            impl->release_set(device);
            impl->failed_keys = std::move(keys);
            log_warn("VFX effects: buffers for this VfxEffect set could not be created, skipped: " + describe(r.error()));
            return false;
        }
        impl->failed_keys.clear();
    }
    if (auto r = impl->plan_frame(device, camera, kept, dt, lighting); !r) return std::unexpected(r.error());

    if (auto r = graph.add_resource({.name = "vfx_effects_state", .kind = RdgResourceKind::Buffer});
        !r && r.error().code != ErrorCode::AlreadyExists) {
        return std::unexpected(r.error());
    }
    if (auto r = impl->register_pass(graph,
                                     {.name = "vfx_effects_simulate", .type = RdgPassType::Compute,
                                      .shader = "shaders/vfx/vfx_review.slang", .writes = {"vfx_effects_state"}},
                                     [impl](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                                         return impl->record_simulate(*ctx.device, cmd, ctx.width, ctx.height);
                                     });
        !r) return std::unexpected(r.error());
    const rhi::TextureHandle irradiance = lighting.irradiance_cubemap;
    if (auto r = impl->register_pass(graph,
                               {.name = "vfx_effects_draw", .type = RdgPassType::Graphics,
                                .shader = "shaders/vfx/vfx_review.slang",
                                .reads = {"vfx_effects_state", impl->desc.depth_resource},
                                .writes = {impl->desc.output_resource}},
                               [impl, irradiance, transparents = std::move(transparents)](
                                   rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                                   return impl->record_draw(cmd, ctx, irradiance, transparents);
                               });
        !r) return std::unexpected(r.error());
    return true;
}

void VfxEffects::release_effects() {
    if (impl_->rhi && !impl_->set_keys.empty()) {
        impl_->rhi->wait_idle(); // the last frame may still read the buffers
        impl_->release_set(*impl_->rhi);
    }
    impl_->failed_keys.clear();
}

f32 vfx_effect_distance_sq(const VfxRecipe& recipe, const std::array<f32, 3>& position,
                           const std::array<f32, 3>& camera_pos) noexcept {
    f32 d2 = 0.0f;
    for (usize k = 0; k < 3; ++k) {
        const f32 d = 0.5f * (recipe.bounds.min[k] + recipe.bounds.max[k]) + position[k] - camera_pos[k];
        d2 += d * d;
    }
    return d2;
}

VfxEffectsStats VfxEffects::stats() const noexcept { return impl_->stats; }

bool VfxEffects::initialized() const noexcept { return impl_->initialized; }

void VfxEffects::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    if (impl_->initialized || !impl_->shaders.empty()) device.wait_idle();
    impl_->release(device);
    impl_->stats = {};
}

} // namespace yr::render
