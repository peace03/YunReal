#include "yunreal/render/gpu_particles.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace yr::render {

namespace {

constexpr u64 kParticleBytes = 64;
constexpr u64 kEmitterBytes = 80;
constexpr u64 kUboSlotBytes = 256;
constexpr u32 kUboSlots = 1024;     // ~340 frames of 3 passes before a slot is reused
constexpr u32 kEmitterSlots = 64;   // emitter SSBO slots, reused cyclically
constexpr u32 kGroupSize = 64;

struct alignas(16) EmitConstants {
    u32 spawn_total = 0, cursor = 0, max_particles = 0, emitter_count = 0;
    u32 seed_lo = 0, seed_hi = 0, frame_index = 0, pad0 = 0;
};
struct alignas(16) SimConstants {
    f32 dt = 0.0f;
    u32 max_particles = 0, pad0 = 0, pad1 = 0;
};
struct alignas(16) RenderConstants {
    std::array<f32, 16> view_proj{};
    std::array<f32, 4> cam_right{};
    std::array<f32, 4> cam_up{};
};
struct EmitterGpu {
    std::array<f32, 4> pos_life{};
    std::array<f32, 4> color{};
    std::array<f32, 4> gravity_speed{};
    std::array<f32, 4> size{};
    std::array<u32, 4> range{};
};
static_assert(sizeof(EmitterGpu) == kEmitterBytes);

template <typename T>
std::span<const u8> bytes_of(const T& v) {
    return {reinterpret_cast<const u8*>(&v), sizeof(T)};
}

u32 div_ceil(u32 a, u32 b) { return (a + b - 1u) / b; }

/// Cyclic slot allocator: each upload takes a fresh slot so one command list never sees a
/// constant overwritten by a later pass or frame (devices wait idle per upload).
struct SlotRing {
    rhi::BufferHandle buffer{};
    u64 slot_bytes = 0;
    u32 slots = 0;
    u32 next = 0;

    Result<u64> push(rhi::IRhiDevice& device, std::span<const u8> data) {
        if (data.size() > slot_bytes) {
            return make_error(ErrorCode::InvalidArgument, "Particle upload exceeds ring slot size.");
        }
        const u64 offset = u64{next} * slot_bytes;
        next = (next + 1u) % slots;
        if (auto r = device.upload_buffer(buffer, data, offset); !r) {
            return std::unexpected(r.error());
        }
        return offset;
    }
};

struct Batch {
    u32 count = 0;
    f32 remaining = 0.0f;
};

[[nodiscard]] bool has_shaders(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / "particle_emit.slang", ec);
}

[[nodiscard]] Result<std::filesystem::path> resolve_shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "vfx";
            if (has_shaders(candidate)) return candidate.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/vfx.");
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

[[nodiscard]] Result<void> register_pass(RenderGraph& graph, const RdgPassDesc& desc, RdgPassCallback cb,
                                        const std::string& insert_before, bool& warned_anchor) {
    auto set = graph.set_pass_callback(desc.name, cb);
    if (set || set.error().code != ErrorCode::NotFound) {
        return set;
    }
    if (insert_before.empty()) {
        return graph.add_pass(desc, std::move(cb));
    }
    auto added = graph.add_pass_before(insert_before, desc, cb);
    if (added || added.error().code != ErrorCode::NotFound) {
        return added;
    }
    // Appended instead: an hdr_lit writer after tone mapping would not reach the screen.
    if (!warned_anchor) {
        warned_anchor = true;
        log_warn("GPU particles: insert_before pass '" + insert_before +
                 "' is not in the graph; particle passes are appended at the end.");
    }
    return graph.add_pass(desc, std::move(cb));
}

} // namespace

struct GpuParticles::Impl {
    GpuParticlesDesc desc;
    GpuParticleStats stats;
    bool initialized = false;

    rhi::BufferHandle particles, alive, indirect, index_buffer;
    SlotRing ubo_ring, emitter_ring;
    rhi::ShaderHandle emit_cs, sim_cs, reset_cs, render_vs, render_fs;
    rhi::ComputePipelineHandle emit_pipe, sim_pipe, reset_pipe;
    rhi::PipelineHandle render_pipe;

    u32 cursor = 0;
    u32 frame_index = 0;
    /// Fractional spawn carried per emitter, keyed by GpuParticleEmitter::id (rebuilt each frame).
    std::vector<std::pair<u64, f32>> accumulators;
    std::vector<Batch> batches;
    bool warned_anchor = false;

    struct FrameState {
        PbrCameraData camera;
        std::vector<EmitterGpu> emitters;
        EmitConstants emit;
        f32 dt = 0.0f;
    };

    void release(rhi::IRhiDevice& device) {
        for (auto* b : {&particles, &alive, &indirect, &index_buffer, &ubo_ring.buffer, &emitter_ring.buffer}) {
            if (b->is_valid()) device.destroy_buffer(*b);
            *b = {};
        }
        for (auto* s : {&emit_cs, &sim_cs, &reset_cs, &render_vs, &render_fs}) {
            if (s->is_valid()) device.destroy_shader(*s);
            *s = {};
        }
        if (emit_pipe.is_valid()) device.destroy_compute_pipeline(emit_pipe);
        if (sim_pipe.is_valid()) device.destroy_compute_pipeline(sim_pipe);
        if (reset_pipe.is_valid()) device.destroy_compute_pipeline(reset_pipe);
        if (render_pipe.is_valid()) device.destroy_pipeline(render_pipe);
        emit_pipe = {};
        sim_pipe = {};
        reset_pipe = {};
        render_pipe = {};
        initialized = false;
    }

    Result<void> create_resources(rhi::IRhiDevice& device) {
        const u64 max_p = desc.max_particles;
        const auto make = [&](rhi::BufferHandle& out, rhi::BufferDesc d) -> Result<void> {
            auto r = device.create_buffer(d);
            if (!r) return std::unexpected(r.error());
            out = *r;
            return {};
        };
        if (auto r = make(particles, {.size_bytes = max_p * kParticleBytes, .storage_buffer = true,
                                      .debug_name = "particles"}); !r) return r;
        if (auto r = make(alive, {.size_bytes = max_p * 4, .storage_buffer = true,
                                  .debug_name = "particle_alive"}); !r) return r;
        if (auto r = make(indirect, {.size_bytes = 20, .storage_buffer = true, .indirect_buffer = true,
                                     .debug_name = "particle_indirect"}); !r) return r;
        if (auto r = make(index_buffer, {.size_bytes = max_p * 6 * 4, .index_buffer = true,
                                         .debug_name = "particle_quad_ib"}); !r) return r;
        ubo_ring = {.slot_bytes = kUboSlotBytes, .slots = kUboSlots};
        if (auto r = make(ubo_ring.buffer, {.size_bytes = kUboSlotBytes * kUboSlots, .uniform_buffer = true,
                                            .debug_name = "particle_ubo_ring"}); !r) return r;
        const u64 emitter_slot = (u64{desc.max_emitters} * kEmitterBytes + 255u) & ~u64{255};
        emitter_ring = {.slot_bytes = emitter_slot, .slots = kEmitterSlots};
        if (auto r = make(emitter_ring.buffer, {.size_bytes = emitter_slot * kEmitterSlots, .storage_buffer = true,
                                                .debug_name = "particle_emitter_ring"}); !r) return r;

        const std::vector<u8> zeros(static_cast<usize>(max_p * kParticleBytes), 0);
        if (auto r = device.upload_buffer(particles, zeros); !r) return r;
        std::vector<u32> indices;
        indices.reserve(static_cast<usize>(max_p) * 6);
        for (u32 q = 0; q < desc.max_particles; ++q) {
            for (const u32 corner : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(q * 4u + corner);
        }
        return device.upload_buffer(index_buffer, {reinterpret_cast<const u8*>(indices.data()),
                                                   indices.size() * sizeof(u32)});
    }

    Result<void> create_pipelines(rhi::IRhiDevice& device) {
        auto dir = resolve_shader_dir();
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());

        const auto compile = [&](rhi::ShaderHandle& out, std::string_view file, std::string_view entry,
                                 rhi::ShaderStage stage) -> Result<void> {
            auto c = (*compiler)->compile({
                .source_path = utf8(*dir / std::string(file)),
                .entry_point = std::string(entry),
                .target = asset::ShaderTarget::SpirV,
                .include_dirs = {utf8(*dir)},
                .debug_info = true,
            });
            if (!c) return std::unexpected(c.error());
            auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode),
                                           .entry_point = "main", .debug_name = std::string(file)});
            if (!s) return std::unexpected(s.error());
            out = *s;
            return {};
        };
        using rhi::ShaderStage;
        if (auto r = compile(emit_cs, "particle_emit.slang", "cs_main", ShaderStage::Compute); !r) return r;
        if (auto r = compile(sim_cs, "particle_simulate.slang", "cs_main", ShaderStage::Compute); !r) return r;
        if (auto r = compile(reset_cs, "particle_reset.slang", "cs_main", ShaderStage::Compute); !r) return r;
        if (auto r = compile(render_vs, "particle_render.slang", "vs_main", ShaderStage::Vertex); !r) return r;
        if (auto r = compile(render_fs, "particle_render.slang", "fs_main", ShaderStage::Fragment); !r) return r;

        using rhi::BindingKind;
        const auto cbv = [](u32 b) { return rhi::ResourceBindingDesc{.set = 0, .binding = b, .kind = BindingKind::ConstantBuffer}; };
        const auto srv = [](u32 b) { return rhi::ResourceBindingDesc{.set = 0, .binding = b, .kind = BindingKind::StorageBufferSrv}; };
        const auto uav = [](u32 b) { return rhi::ResourceBindingDesc{.set = 0, .binding = b, .kind = BindingKind::StorageBufferUav}; };

        auto emit = device.create_compute_pipeline({.compute_shader = emit_cs,
                                                    .bindings = {cbv(0), srv(1), uav(2)},
                                                    .debug_name = "particle_emit_pso"});
        if (!emit) return std::unexpected(emit.error());
        emit_pipe = *emit;
        auto sim = device.create_compute_pipeline({.compute_shader = sim_cs,
                                                   .bindings = {cbv(0), uav(1), uav(2), uav(3)},
                                                   .debug_name = "particle_simulate_pso"});
        if (!sim) return std::unexpected(sim.error());
        sim_pipe = *sim;
        auto reset = device.create_compute_pipeline({.compute_shader = reset_cs,
                                                     .bindings = {uav(0)},
                                                     .debug_name = "particle_reset_pso"});
        if (!reset) return std::unexpected(reset.error());
        reset_pipe = *reset;
        const bool depth = !desc.depth_resource.empty();
        rhi::GraphicsPipelineDesc pso{.vertex_shader = render_vs,
                                      .fragment_shader = render_fs,
                                      .bindings = {cbv(0), srv(1), srv(2)},
                                      .color_formats = {rhi::Format::RGBA16_FLOAT},
                                      .depth_format = depth ? rhi::Format::D32_FLOAT : rhi::Format::Unknown,
                                      .depth_test = depth,
                                      .depth_write = false,
                                      .cull_back = false,
                                      .debug_name = "particle_render_pso",
                                      .blend_enable = true,
                                      .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual
                                                                       : rhi::CompareOp::LessOrEqual};
        if (!desc.clear_output) {
            // Compositing onto a shared image: keep its alpha for later passes.
            pso.color_write_masks = {rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB};
        }
        auto render = device.create_graphics_pipeline(pso);
        if (!render) return std::unexpected(render.error());
        render_pipe = *render;
        return {};
    }

    /// Advances the CPU-side spawn accounting and builds the per-frame GPU emission request.
    std::shared_ptr<FrameState> plan_frame(const PbrCameraData& camera,
                                           std::span<const GpuParticleEmitter> emitters,
                                           f32 dt) {
        auto st = std::make_shared<FrameState>();
        st->camera = camera;
        st->dt = dt;

        for (auto& b : batches) b.remaining -= dt;
        std::erase_if(batches, [](const Batch& b) { return b.remaining <= 0.0f; });

        std::vector<std::pair<u64, f32>> next_acc;
        next_acc.reserve(emitters.size());
        u32 total = 0;
        u32 active = 0;
        for (usize i = 0; i < emitters.size() && st->emitters.size() < desc.max_emitters; ++i) {
            const auto& e = emitters[i].emitter;
            if (!e.enabled || !std::isfinite(e.rate_per_sec) || !std::isfinite(e.lifetime_sec) ||
                !std::isfinite(e.start_speed) || !std::isfinite(emitters[i].world_position[0]) ||
                !std::isfinite(emitters[i].world_position[1]) || !std::isfinite(emitters[i].world_position[2]) || !std::isfinite(e.start_size) ||
                !(e.rate_per_sec > 0.0f) || !(e.lifetime_sec > 0.0f)) continue;
            ++active;
            const u64 key = emitters[i].id != 0 ? emitters[i].id : (u64{1} << 63u) | i;
            const auto prev = std::find_if(accumulators.begin(), accumulators.end(),
                                           [key](const auto& a) { return a.first == key; });
            f32 acc = (prev != accumulators.end() ? prev->second : 0.0f) + e.rate_per_sec * dt;
            // Clamp before the cast: float->u32 of huge values is undefined behavior.
            const u32 wanted = static_cast<u32>(
                (std::min)(std::floor(acc), static_cast<f32>(desc.max_particles)));
            const u32 count = (std::min)({wanted, e.max_particles, desc.max_particles - total});
            acc -= static_cast<f32>(wanted); // dropped spawns are not carried over
            next_acc.emplace_back(key, acc);
            EmitterGpu g;
            g.pos_life = {emitters[i].world_position[0], emitters[i].world_position[1],
                          emitters[i].world_position[2], e.lifetime_sec};
            g.color = e.start_color;
            g.gravity_speed = {e.gravity[0], e.gravity[1], e.gravity[2], e.start_speed};
            g.size = {e.start_size, 0.0f, 0.0f, 0.0f};
            g.range = {total, count, 0u, 0u};
            st->emitters.push_back(g);
            total += count;
            if (count > 0) batches.push_back({count, e.lifetime_sec});
        }

        accumulators = std::move(next_acc);
        u32 alive_est = 0;
        for (const auto& b : batches) alive_est += b.count;
        stats = {.alive_estimate = (std::min)(alive_est, desc.max_particles), .emitters = active};

        st->emit = {.spawn_total = total,
                    .cursor = cursor,
                    .max_particles = desc.max_particles,
                    .emitter_count = static_cast<u32>(st->emitters.size()),
                    .seed_lo = static_cast<u32>(desc.seed & 0xFFFFFFFFu),
                    .seed_hi = static_cast<u32>(desc.seed >> 32u),
                    .frame_index = frame_index};
        cursor = (cursor + total) % desc.max_particles;
        ++frame_index;
        return st;
    }

    Result<void> record_emit(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const FrameState& st) {
        if (st.emit.spawn_total == 0) return {};
        auto ubo = ubo_ring.push(device, bytes_of(st.emit));
        if (!ubo) return std::unexpected(ubo.error());
        const u64 emitter_bytes = st.emitters.size() * kEmitterBytes;
        auto ssbo = emitter_ring.push(
            device, {reinterpret_cast<const u8*>(st.emitters.data()), static_cast<usize>(emitter_bytes)});
        if (!ssbo) return std::unexpected(ssbo.error());
        cmd.set_compute_pipeline(emit_pipe);
        cmd.set_uniform_buffer(0, 0, ubo_ring.buffer, *ubo, kUboSlotBytes);
        cmd.set_storage_buffer(0, 1, emitter_ring.buffer, *ssbo, emitter_bytes);
        cmd.set_storage_buffer(0, 2, particles);
        cmd.dispatch(div_ceil(st.emit.spawn_total, kGroupSize), 1, 1, "particle_emit");
        return {};
    }

    Result<void> record_simulate(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const FrameState& st) {
        const SimConstants sim{.dt = st.dt, .max_particles = desc.max_particles};
        auto ubo = ubo_ring.push(device, bytes_of(sim));
        if (!ubo) return std::unexpected(ubo.error());
        // index_count accumulates on the GPU (+6 per alive particle); reset it on the GPU
        // timeline so recording twice before submit cannot double-accumulate.
        cmd.set_compute_pipeline(reset_pipe);
        cmd.set_storage_buffer(0, 0, indirect);
        cmd.dispatch(1, 1, 1, "particle_reset");
        cmd.set_compute_pipeline(sim_pipe);
        cmd.set_uniform_buffer(0, 0, ubo_ring.buffer, *ubo, kUboSlotBytes);
        cmd.set_storage_buffer(0, 1, particles);
        cmd.set_storage_buffer(0, 2, alive);
        cmd.set_storage_buffer(0, 3, indirect);
        cmd.dispatch(div_ceil(desc.max_particles, kGroupSize), 1, 1, "particle_simulate");
        return {};
    }

    Result<void> record_render(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const FrameState& st,
                               const RdgExecutionContext& ctx) {
        const rhi::TextureHandle target = ctx.texture(desc.output_resource);
        if (!target.is_valid()) {
            return make_error(ErrorCode::NotFound, "Particle output texture is missing.", desc.output_resource);
        }
        const auto& v = st.camera.view;
        RenderConstants rc{.view_proj = st.camera.view_proj,
                           .cam_right = {v[0], v[4], v[8], 0.0f},
                           .cam_up = {v[1], v[5], v[9], 0.0f}};
        auto ubo = ubo_ring.push(device, bytes_of(rc));
        if (!ubo) return std::unexpected(ubo.error());

        const rhi::TextureHandle depth =
            desc.depth_resource.empty() ? rhi::TextureHandle{} : ctx.texture(desc.depth_resource);
        if (!desc.depth_resource.empty() && !depth.is_valid()) {
            return make_error(ErrorCode::NotFound, "Particle depth texture is missing.", desc.depth_resource);
        }
        cmd.begin_render_pass({.color_targets = {target},
                               .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f},
                                                 .should_clear = desc.clear_output}},
                               .depth_target = depth,
                               .clear_depth = false,
                               .width = ctx.width,
                               .height = ctx.height,
                               .debug_name = "particle_render"});
        cmd.set_pipeline(render_pipe);
        cmd.set_index_buffer(index_buffer, 0, true);
        cmd.set_uniform_buffer(0, 0, ubo_ring.buffer, *ubo, kUboSlotBytes);
        cmd.set_storage_buffer(0, 1, particles);
        cmd.set_storage_buffer(0, 2, alive);
        cmd.draw_indexed_indirect(indirect, 0, 1);
        cmd.end_render_pass();
        return {};
    }
};

GpuParticles::GpuParticles() : impl_(std::make_unique<Impl>()) {}
GpuParticles::~GpuParticles() = default;
GpuParticles::GpuParticles(GpuParticles&&) noexcept = default;
GpuParticles& GpuParticles::operator=(GpuParticles&&) noexcept = default;

Result<void> GpuParticles::initialize(rhi::IRhiDevice& device, const GpuParticlesDesc& desc) {
    if (desc.max_particles == 0 || desc.max_emitters == 0 || desc.output_resource.empty()) {
        return make_error(ErrorCode::InvalidArgument, "GpuParticlesDesc has zero capacity or no output.");
    }
    destroy(device);
    impl_->desc = desc;
    auto fail = [&](const Error& e) -> std::unexpected<Error> {
        device.wait_idle();
        impl_->release(device);
        return std::unexpected(e);
    };
    if (auto r = impl_->create_resources(device); !r) return fail(r.error());
    if (auto r = impl_->create_pipelines(device); !r) return fail(r.error());
    impl_->initialized = true;
    return {};
}

Result<void> GpuParticles::register_with_rdg(RenderGraph& graph,
                                             const PbrCameraData& camera,
                                             std::span<const GpuParticleEmitter> emitters,
                                             f32 dt) {
    Impl* impl = impl_.get();
    if (!impl->initialized) {
        return make_error(ErrorCode::InvalidArgument, "GpuParticles must be initialized first.");
    }
    if (!(dt >= 0.0f) || !std::isfinite(dt)) {
        return make_error(ErrorCode::InvalidArgument, "dt must be finite and non-negative.");
    }

    const std::array<RdgResourceDesc, 3> resources = {
        RdgResourceDesc{.name = "particle_pool", .kind = RdgResourceKind::Buffer},
        RdgResourceDesc{.name = "particle_alive", .kind = RdgResourceKind::Buffer},
        RdgResourceDesc{.name = impl->desc.output_resource,
                        .kind = RdgResourceKind::Texture2D,
                        .format = "RGBA16_FLOAT",
                        .render_target = true},
    };
    for (const auto& res : resources) {
        auto r = graph.add_resource(res);
        if (!r && r.error().code != ErrorCode::AlreadyExists) return std::unexpected(r.error());
    }

    std::shared_ptr<const Impl::FrameState> st = impl->plan_frame(camera, emitters, dt);
    std::vector<std::string> render_reads = {"particle_alive"};
    if (!impl->desc.depth_resource.empty()) render_reads.push_back(impl->desc.depth_resource);

    if (auto r = register_pass(
            graph,
            {.name = "particle_emit", .type = RdgPassType::Compute, .shader = "shaders/vfx/particle_emit.slang",
             .writes = {"particle_pool"}},
            [impl, st](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                return impl->record_emit(*ctx.device, cmd, *st);
            }, impl->desc.insert_before, impl->warned_anchor); !r) return r;
    if (auto r = register_pass(
            graph,
            {.name = "particle_simulate", .type = RdgPassType::Compute,
             .shader = "shaders/vfx/particle_simulate.slang", .reads = {"particle_pool"},
             .writes = {"particle_alive"}},
            [impl, st](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                return impl->record_simulate(*ctx.device, cmd, *st);
            }, impl->desc.insert_before, impl->warned_anchor); !r) return r;
    if (auto r = register_pass(
            graph,
            {.name = "particle_render", .type = RdgPassType::Graphics,
             .shader = "shaders/vfx/particle_render.slang", .reads = render_reads,
             .writes = {impl->desc.output_resource}},
            [impl, st](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
                return impl->record_render(*ctx.device, cmd, *st, ctx);
            }, impl->desc.insert_before, impl->warned_anchor); !r) return r;
    return graph.mark_output(impl->desc.output_resource);
}

Result<void> GpuParticles::reset(rhi::IRhiDevice& device) {
    Impl* impl = impl_.get();
    impl->cursor = 0;
    impl->frame_index = 0;
    impl->accumulators.clear();
    impl->batches.clear();
    impl->stats = {};
    if (!impl->initialized) return {};
    device.wait_idle(); // the pool may still be read by an in-flight frame
    const std::vector<u8> zeros(static_cast<usize>(u64{impl->desc.max_particles} * kParticleBytes), 0);
    return device.upload_buffer(impl->particles, zeros); // life 0 = dead
}

GpuParticleStats GpuParticles::stats() const noexcept { return impl_->stats; }

void GpuParticles::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    device.wait_idle();
    impl_->release(device);
    impl_->stats = {};
    impl_->cursor = 0;
    impl_->frame_index = 0;
    impl_->accumulators.clear();
    impl_->batches.clear();
}

} // namespace yr::render
