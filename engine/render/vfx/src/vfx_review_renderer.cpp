#include "yunreal/render/vfx_review_renderer.hpp"

#include "vfx_review_internal.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/render/render_graph.hpp"

#include <cmath>
#include <cstring>
#include <optional>
#include <span>

namespace yr::render {

using namespace vfx_detail;

namespace {

constexpr u64 kUboBytes = 512; // one constants slot (NVRHI: CBV size must be a multiple of 256)
constexpr u64 kUboSlots = 2;
constexpr u32 kMaxOverdrawLayers = 150; // 0.5^150 underflows fp32 to zero

struct BackgroundColors {
    std::array<f32, 4> top, bottom, grid;
};
// Linear HDR. Dark ~ night sky, light ~ overcast day; the grid marks 1 m cells on y = 0.
constexpr BackgroundColors kDark{{0.010f, 0.012f, 0.018f, 0.0f}, {0.035f, 0.040f, 0.050f, 0.0f}, {0.10f, 0.11f, 0.13f, 0.8f}};
constexpr BackgroundColors kLight{{0.45f, 0.52f, 0.62f, 0.0f}, {0.80f, 0.82f, 0.85f, 0.0f}, {0.38f, 0.40f, 0.43f, 0.8f}};

template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const T& v) {
    return {reinterpret_cast<const u8*>(&v), sizeof(T)};
}

[[nodiscard]] u32 div_ceil(u32 a, u32 b) { return (a + b - 1u) / b; }

} // namespace

struct VfxReviewRenderer::Impl {
    rhi::IRhiDevice* device = nullptr;
    VfxRecipe recipe;
    VfxReviewDesc desc;
    PackedLayers packed;

    bool gpu_ready = false;
    std::optional<Error> gpu_error; // sticky: warned once, never retried
    Pipelines pipes;
    rhi::BufferHandle ubo, layers_buf, state, history;
    rhi::TextureHandle overdraw_target;
    RenderGraph graph;
    ConstantsGpu constants;

    void release() {
        if (!device) return;
        device->wait_idle();
        graph.release_gpu_resources(*device);
        graph.clear();
        pipes.release(*device);
        for (auto* b : {&ubo, &layers_buf, &state, &history}) {
            if (b->is_valid()) device->destroy_buffer(*b);
            *b = {};
        }
        if (overdraw_target.is_valid()) device->destroy_texture(overdraw_target);
        overdraw_target = {};
        gpu_ready = false;
    }

    template <typename F>
    Result<void> submit(F&& record) {
        auto cmd = device->create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        auto r = record(**cmd);
        (*cmd)->end();
        if (!r) return r;
        return device->submit(**cmd);
    }

    /// Same constants in both slots (see advance()).
    Result<void> upload_constants() {
        for (u64 slot = 0; slot < kUboSlots; ++slot) {
            if (auto r = device->upload_buffer(ubo, bytes_of(constants), slot * kUboBytes); !r) return r;
        }
        return {};
    }

    void bind_constants(rhi::IRhiCommandList& cmd, u64 slot = 0) const {
        cmd.set_uniform_buffer(0, 0, ubo, slot * kUboBytes, kUboBytes);
    }

    void bind_particles_ro(rhi::IRhiCommandList& cmd) const {
        bind_constants(cmd);
        cmd.set_storage_buffer(0, 1, layers_buf);
        cmd.set_storage_buffer(0, 3, state);
        cmd.set_storage_buffer(0, 5, history);
    }

    void set_camera(const PbrCameraData& cam) {
        const auto& v = cam.view;
        constants.view_proj = cam.view_proj;
        constants.inv_view_proj = cam.inv_view_proj;
        constants.cam_pos = {cam.position[0], cam.position[1], cam.position[2], 0.0f};
        constants.cam_right = {v[0], v[4], v[8], 0.0f};
        constants.cam_up = {v[1], v[5], v[9], 0.0f};
    }

    Result<void> make_buffer(rhi::BufferHandle& out, rhi::BufferDesc d) {
        auto r = device->create_buffer(d);
        if (!r) return std::unexpected(r.error());
        out = *r;
        return {};
    }

    Result<void> reset_state() {
        constants.sim = {0.0f, 0.0f, 0.0f, 0.0f};
        if (auto r = upload_constants(); !r) return r;
        return submit([&](rhi::IRhiCommandList& cmd) -> Result<void> {
            cmd.set_compute_pipeline(pipes.reset);
            bind_constants(cmd);
            cmd.set_storage_buffer(0, 1, layers_buf);
            cmd.set_storage_buffer(0, 2, state);
            cmd.dispatch(div_ceil(packed.total_slots, 64u), 1, 1, "vfx_reset");
            return {};
        });
    }

    Result<void> add_compute_pass(std::string name, std::vector<std::string> reads, std::string write,
                                  rhi::ComputePipelineHandle* pso) {
        return graph.add_pass(
            {.name = name, .type = RdgPassType::Compute, .shader = "shaders/vfx/vfx_review.slang",
             .reads = reads, .writes = {write}},
            [this, name, reads, write, pso](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                const rhi::TextureHandle out = ctx.texture(write);
                cmd.set_compute_pipeline(*pso);
                bind_constants(cmd);
                if (!reads.empty()) cmd.set_texture(0, 7, ctx.texture(reads[0]));
                if (reads.size() > 1) cmd.set_texture(0, 8, ctx.texture(reads[1]));
                cmd.set_storage_texture(0, write == "vfx_review_ldr" ? 9u : 6u, out);
                const auto ext = device->texture_extent(out);
                cmd.dispatch(div_ceil(ext.x, 8u), div_ceil(ext.y, 8u), 1, name);
                return {};
            });
    }

    Result<void> build_graph() {
        const auto tex = [](std::string name, std::string format, f32 scale, bool rt) {
            return RdgResourceDesc{.name = std::move(name), .format = std::move(format), .scale = scale,
                                   .uav = true, .render_target = rt};
        };
        for (const auto& r : {tex("vfx_review_hdr", "RGBA16_FLOAT", 1.0f, true), tex("vfx_bloom_a", "RGBA16_FLOAT", 0.5f, false),
                              tex("vfx_bloom_b", "RGBA16_FLOAT", 0.5f, false), tex("vfx_review_ldr", "RGBA8_UNORM", 1.0f, false)}) {
            if (auto a = graph.add_resource(r); !a) return a;
        }
        if (auto r = add_compute_pass("vfx_background", {}, "vfx_review_hdr", &pipes.background); !r) return r;
        if (auto r = graph.add_pass(
                {.name = "vfx_draw", .type = RdgPassType::Graphics, .shader = "shaders/vfx/vfx_review.slang",
                 .writes = {"vfx_review_hdr"}},
                [this](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                    cmd.begin_render_pass({.color_targets = {ctx.texture("vfx_review_hdr")},
                                           .clear_colors = {{.should_clear = false}},
                                           .width = ctx.width,
                                           .height = ctx.height,
                                           .debug_name = "vfx_draw"});
                    cmd.set_pipeline(pipes.draw);
                    bind_particles_ro(cmd);
                    cmd.draw({.vertex_count = packed.total_vertices});
                    cmd.end_render_pass();
                    return {};
                });
            !r) return r;
        if (auto r = add_compute_pass("vfx_bloom_prefilter", {"vfx_review_hdr"}, "vfx_bloom_a", &pipes.prefilter); !r) return r;
        if (auto r = add_compute_pass("vfx_bloom_blur_h", {"vfx_bloom_a"}, "vfx_bloom_b", &pipes.blur_h); !r) return r;
        if (auto r = add_compute_pass("vfx_bloom_blur_v", {"vfx_bloom_b"}, "vfx_bloom_a", &pipes.blur_v); !r) return r;
        if (auto r = add_compute_pass("vfx_tonemap", {"vfx_review_hdr", "vfx_bloom_a"}, "vfx_review_ldr", &pipes.tonemap); !r) return r;
        if (auto r = graph.mark_output("vfx_review_ldr"); !r) return r;
        return graph.compile(*device, desc.width, desc.height);
    }

    Result<void> create_gpu() {
        auto p = create_pipelines(*device, desc.shader_dir);
        if (!p) return std::unexpected(p.error());
        pipes = std::move(*p);
        if (auto r = make_buffer(ubo, {.size_bytes = kUboBytes * kUboSlots, .uniform_buffer = true, .debug_name = "vfx_review_ubo"}); !r) return r;
        if (auto r = make_buffer(layers_buf, {.size_bytes = packed.layers.size() * sizeof(LayerGpu), .storage_buffer = true,
                                              .debug_name = "vfx_review_layers"}); !r) return r;
        if (auto r = make_buffer(state, {.size_bytes = u64{packed.total_slots} * kStateBytes, .storage_buffer = true,
                                         .debug_name = "vfx_review_state"}); !r) return r;
        if (auto r = make_buffer(history, {.size_bytes = u64{(std::max)(packed.history_points, 1u)} * kHistoryPointBytes,
                                           .storage_buffer = true, .debug_name = "vfx_review_history"}); !r) return r;
        if (auto r = device->upload_buffer(layers_buf, {reinterpret_cast<const u8*>(packed.layers.data()),
                                                        packed.layers.size() * sizeof(LayerGpu)}); !r) return r;
        if (auto r = build_graph(); !r) return r;
        gpu_ready = true;
        return reset_state();
    }

    Result<void> ensure_gpu() {
        if (gpu_ready) return {};
        if (gpu_error) return std::unexpected(*gpu_error);
        if (!device) return make_error(ErrorCode::InvalidArgument, "VfxReviewRenderer must be initialized first.");
        if (auto r = create_gpu(); !r) {
            log_warn("VFX review renderer disabled: " + describe(r.error()));
            gpu_error = r.error();
            release();
            return r;
        }
        return {};
    }
};

VfxReviewRenderer::VfxReviewRenderer() : impl_(std::make_unique<Impl>()) {}
VfxReviewRenderer::~VfxReviewRenderer() { destroy(); }
VfxReviewRenderer::VfxReviewRenderer(VfxReviewRenderer&&) noexcept = default;
VfxReviewRenderer& VfxReviewRenderer::operator=(VfxReviewRenderer&&) noexcept = default;

Result<void> VfxReviewRenderer::initialize(rhi::IRhiDevice& device, const VfxRecipe& recipe, const VfxReviewDesc& desc) {
    if (desc.width < 8 || desc.height < 8 || desc.width > 8192 || desc.height > 8192) {
        return make_error(ErrorCode::InvalidArgument, "VfxReviewDesc size must be within 8..8192.");
    }
    if (recipe.layers.empty() || recipe.layers.size() > kVfxMaxLayers) {
        return make_error(ErrorCode::InvalidArgument, "VFX recipe needs 1..16 layers.");
    }
    destroy();
    Impl& i = *impl_;
    i.device = &device;
    i.recipe = recipe;
    i.desc = desc;
    i.packed = pack_layers(recipe);
    i.gpu_error.reset();
    i.constants = {};
    i.constants.info = {static_cast<u32>(i.packed.layers.size()), i.packed.total_slots,
                        static_cast<u32>(recipe.seed & 0xFFFFFFFFu), static_cast<u32>(recipe.seed >> 32u)};
    i.constants.post = {desc.bloom_threshold, desc.bloom_intensity, desc.exposure, 0.0f};
    return {};
}

Result<void> VfxReviewRenderer::reset() {
    if (!impl_->gpu_ready) return impl_->ensure_gpu(); // creation resets
    return impl_->reset_state();
}

Result<void> VfxReviewRenderer::advance(u32 steps, f32 dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return make_error(ErrorCode::InvalidArgument, "dt must be finite and > 0.");
    if (steps > kVfxMaxAdvanceSteps) {
        return make_error(ErrorCode::InvalidArgument, "advance() steps " + std::to_string(steps) + " exceeds " + std::to_string(kVfxMaxAdvanceSteps) + ".");
    }
    Impl& i = *impl_;
    if (auto r = i.ensure_gpu(); !r) return r;
    if (steps == 0) return {};
    i.constants.sim = {dt, 0.0f, 0.0f, 0.0f};
    if (auto r = i.upload_constants(); !r) return r;
    return i.submit([&](rhi::IRhiCommandList& cmd) -> Result<void> {
        for (u32 s = 0; s < steps; ++s) {
            // NVRHI only places UAV barriers when the binding set differs from the previous
            // dispatch's; alternating the constants slot keeps step s+1 from racing step s.
            cmd.set_compute_pipeline(i.pipes.simulate);
            i.bind_constants(cmd, s % kUboSlots);
            cmd.set_storage_buffer(0, 1, i.layers_buf);
            cmd.set_storage_buffer(0, 2, i.state);
            cmd.set_storage_buffer(0, 4, i.history);
            cmd.dispatch(div_ceil(i.packed.total_slots, 64u), 1, 1, "vfx_simulate");
        }
        return {};
    });
}

Result<asset::ImageRgba8> VfxReviewRenderer::render(const PbrCameraData& camera, VfxBackground background) {
    Impl& i = *impl_;
    if (auto r = i.ensure_gpu(); !r) return std::unexpected(r.error());
    const BackgroundColors& bg = background == VfxBackground::Light ? kLight : kDark;
    i.set_camera(camera);
    i.constants.bg_top = bg.top;
    i.constants.bg_bottom = bg.bottom;
    i.constants.grid = bg.grid;
    if (auto r = i.upload_constants(); !r) return std::unexpected(r.error());
    if (auto r = i.submit([&](rhi::IRhiCommandList& cmd) { return i.graph.execute(*i.device, cmd); }); !r) {
        return std::unexpected(r.error());
    }
    auto raw = i.device->readback_texture(i.graph.get_texture("vfx_review_ldr"));
    if (!raw) return std::unexpected(raw.error());
    asset::ImageRgba8 img{.width = i.desc.width, .height = i.desc.height, .pixels = std::move(*raw)};
    if (img.pixels.size() != usize{img.width} * img.height * 4u) {
        return make_error(ErrorCode::RhiError, "Unexpected VFX review readback size.");
    }
    return img;
}

Result<VfxOverdrawStats> VfxReviewRenderer::measure_overdraw(const PbrCameraData& camera) {
    Impl& i = *impl_;
    if (auto r = i.ensure_gpu(); !r) return std::unexpected(r.error());
    if (!i.overdraw_target.is_valid()) {
        auto t = i.device->create_texture({.width = i.desc.width, .height = i.desc.height, .format = rhi::Format::RGBA32_FLOAT,
                                           .render_target = true, .debug_name = "vfx_overdraw"});
        if (!t) return std::unexpected(t.error());
        i.overdraw_target = *t;
    }
    i.set_camera(camera);
    if (auto r = i.upload_constants(); !r) return std::unexpected(r.error());
    if (auto r = i.submit([&](rhi::IRhiCommandList& cmd) -> Result<void> {
            cmd.begin_render_pass({.color_targets = {i.overdraw_target},
                                   .clear_colors = {{.rgba = {1.0f, 1.0f, 1.0f, 1.0f}}},
                                   .width = i.desc.width,
                                   .height = i.desc.height,
                                   .debug_name = "vfx_overdraw"});
            cmd.set_pipeline(i.pipes.overdraw);
            i.bind_particles_ro(cmd);
            cmd.draw({.vertex_count = i.packed.total_vertices});
            cmd.end_render_pass();
            return {};
        }); !r) {
        return std::unexpected(r.error());
    }
    auto raw = i.device->readback_texture(i.overdraw_target);
    if (!raw) return std::unexpected(raw.error());
    const usize pixels = usize{i.desc.width} * i.desc.height;
    if (raw->size() != pixels * 16u) return make_error(ErrorCode::RhiError, "Unexpected overdraw readback size.");
    VfxOverdrawStats s;
    u64 covered = 0;
    for (usize p = 0; p < pixels; ++p) {
        f32 v = 0.0f;
        std::memcpy(&v, raw->data() + p * 16u, sizeof(f32));
        // Each fragment halves exactly, so the layer count is the (negated) binary exponent.
        const u32 layers = v <= 0.0f ? kMaxOverdrawLayers : static_cast<u32>(-std::ilogb(v));
        s.fragments += layers;
        s.max_layers = (std::max)(s.max_layers, layers);
        covered += layers > 0 ? 1u : 0u;
    }
    s.mean_layers = static_cast<f64>(s.fragments) / static_cast<f64>(pixels);
    s.coverage = static_cast<f64>(covered) / static_cast<f64>(pixels);
    s.mean_covered_layers = covered ? static_cast<f64>(s.fragments) / static_cast<f64>(covered) : 0.0;
    return s;
}

bool VfxReviewRenderer::gpu_resources_created() const noexcept { return impl_ && impl_->gpu_ready; }

void VfxReviewRenderer::destroy() {
    if (impl_) impl_->release();
}

} // namespace yr::render
