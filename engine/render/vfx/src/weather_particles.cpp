// Item 181 weather particles (weather_particles.hpp): fixed budget, camera-centred boxes, one
// compute pass + one draw. Shaders: shaders/vfx/weather_particles.slang.
#include "yunreal/render/weather_particles.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <vector>

namespace yr::render {

namespace {

constexpr u64 kParticleBytes = 32;
constexpr u64 kUboSlotBytes = 256;
constexpr u32 kUboSlots = 64; // fresh slot per frame: a recorded frame never sees a later upload
constexpr u32 kGroupSize = 64;

struct alignas(16) WeatherConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 4> cam_pos{};
    std::array<f32, 4> cam_right{};
    std::array<f32, 4> cam_up{};
    std::array<f32, 4> wind{};
    std::array<f32, 4> to_sun{};
    std::array<f32, 4> sun_radiance{};
    std::array<u32, 4> caps{};
    std::array<u32, 4> draws{};
    std::array<f32, 4> weights{};
};
static_assert(sizeof(WeatherConstantsGpu) <= kUboSlotBytes);

[[nodiscard]] f32 finite01(f32 v) noexcept { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }
[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

[[nodiscard]] Result<std::filesystem::path> resolve_shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "vfx";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate / "weather_particles.slang", ec)) {
                return candidate.lexically_normal();
            }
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
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/vfx/weather_particles.slang.");
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<void> add_pass(RenderGraph& graph, const RdgPassDesc& desc, RdgPassCallback cb,
                                    const std::string& insert_before) {
    auto set = graph.set_pass_callback(desc.name, cb);
    if (set || set.error().code != ErrorCode::NotFound) return set;
    if (!insert_before.empty()) {
        auto added = graph.add_pass_before(insert_before, desc, cb);
        if (added || added.error().code != ErrorCode::NotFound) return added;
    }
    return graph.add_pass(desc, std::move(cb));
}

} // namespace

struct WeatherParticles::Impl {
    WeatherParticlesDesc desc;
    WeatherParticleStats stats;
    bool ready = false;
    bool rescatter = true;
    u32 next_slot = 0;
    rhi::BufferHandle particles, ubo;
    rhi::ShaderHandle sim_cs, vs, fs;
    rhi::ComputePipelineHandle sim_pipe;
    rhi::PipelineHandle draw_pipe;
    rhi::SamplerHandle sampler;

    [[nodiscard]] u32 capacity() const noexcept {
        return desc.rain_particles + desc.mote_particles + desc.leaf_particles;
    }

    void release(rhi::IRhiDevice& device) {
        for (auto* b : {&particles, &ubo}) {
            if (b->is_valid()) device.destroy_buffer(*b);
            *b = {};
        }
        for (auto* s : {&sim_cs, &vs, &fs}) {
            if (s->is_valid()) device.destroy_shader(*s);
            *s = {};
        }
        if (sim_pipe.is_valid()) device.destroy_compute_pipeline(sim_pipe);
        if (draw_pipe.is_valid()) device.destroy_pipeline(draw_pipe);
        if (sampler.is_valid()) device.destroy_sampler(sampler);
        sim_pipe = {};
        draw_pipe = {};
        sampler = {};
        ready = false;
    }

    Result<void> create(rhi::IRhiDevice& device) {
        auto p = device.create_buffer({.size_bytes = u64{capacity()} * kParticleBytes, .storage_buffer = true,
                                       .debug_name = "weather_particles"});
        if (!p) return std::unexpected(p.error());
        particles = *p;
        auto u = device.create_buffer({.size_bytes = kUboSlotBytes * kUboSlots, .uniform_buffer = true,
                                       .debug_name = "weather_particles_ubo"});
        if (!u) return std::unexpected(u.error());
        ubo = *u;
        // Zero seeds never match a slot's hash: the first simulate scatters every particle.
        const std::vector<u8> zeros(static_cast<usize>(u64{capacity()} * kParticleBytes), 0);
        if (auto r = device.upload_buffer(particles, zeros); !r) return r;

        auto dir = resolve_shader_dir();
        if (!dir) return std::unexpected(dir.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        const auto compile = [&](rhi::ShaderHandle& out, std::string_view entry, rhi::ShaderStage stage) -> Result<void> {
            auto c = (*compiler)->compile({.source_path = utf8(*dir / "weather_particles.slang"),
                                           .entry_point = std::string(entry),
                                           .target = asset::ShaderTarget::SpirV,
                                           .include_dirs = {utf8(*dir)},
                                           .debug_info = true});
            if (!c) return std::unexpected(c.error());
            auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                           .debug_name = "weather_particles_" + std::string(entry)});
            if (!s) return std::unexpected(s.error());
            out = *s;
            return {};
        };
        if (auto r = compile(sim_cs, "cs_simulate", rhi::ShaderStage::Compute); !r) return r;
        if (auto r = compile(vs, "vs_main", rhi::ShaderStage::Vertex); !r) return r;
        if (auto r = compile(fs, "fs_main", rhi::ShaderStage::Fragment); !r) return r;

        using rhi::BindingKind;
        using B = rhi::ResourceBindingDesc;
        const B cbv{.binding = 0, .kind = BindingKind::ConstantBuffer};
        const B rw{.binding = 1, .kind = BindingKind::StorageBufferUav};
        const B ro{.binding = 2, .kind = BindingKind::StorageBufferSrv};
        const B irr{.binding = 3, .is_texture = true, .kind = BindingKind::TextureSrv};
        const B smp{.binding = 4, .kind = BindingKind::Sampler};
        auto sim = device.create_compute_pipeline(
            {.compute_shader = sim_cs, .bindings = {cbv, rw}, .debug_name = "weather_particles_simulate"});
        if (!sim) return std::unexpected(sim.error());
        sim_pipe = *sim;
        const bool depth = !desc.depth_resource.empty();
        auto draw = device.create_graphics_pipeline(
            {.vertex_shader = vs,
             .fragment_shader = fs,
             .bindings = {cbv, ro, irr, smp},
             .color_formats = {rhi::Format::RGBA16_FLOAT},
             .depth_format = depth ? rhi::Format::D32_FLOAT : rhi::Format::Unknown,
             .depth_test = depth,
             .depth_write = false,
             .cull_back = false,
             .debug_name = "weather_particles_draw",
             .blend_enable = true,
             .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
             .color_write_masks = {rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB},
             .blend_equation = rhi::BlendEquation::Premultiplied});
        if (!draw) return std::unexpected(draw.error());
        draw_pipe = *draw;
        auto s = device.create_sampler({.mip_filter = rhi::FilterMode::Linear, .debug_name = "weather_particles_linear"});
        if (!s) return std::unexpected(s.error());
        sampler = *s;
        return {};
    }

    [[nodiscard]] WeatherConstantsGpu constants(const PbrCameraData& cam, const WeatherParticleFrame& f) {
        const f32 density = finite01(f.density);
        const auto drawn = [density](u32 cap, f32 weight) {
            return static_cast<u32>(std::floor(static_cast<f32>(cap) * finite01(weight) * density));
        };
        stats = {.rain = drawn(desc.rain_particles, f.rain),
                 .motes = drawn(desc.mote_particles, f.fog),
                 .leaves = drawn(desc.leaf_particles, f.wind),
                 .capacity = capacity()};
        const auto& v = cam.view;
        // proj[1][1] = cot(fov_y / 2): one pixel spans 2 / (proj11 * height) metres per metre.
        const f32 proj11 = std::abs(cam.proj[5]) > 1e-6f ? std::abs(cam.proj[5]) : 1.0f;
        const f32 px = 2.0f / (proj11 * static_cast<f32>((std::max)(cam.height, 1u)));
        WeatherConstantsGpu c{
            .view_proj = cam.view_proj,
            .cam_pos = {cam.position[0], cam.position[1], cam.position[2], finite_or(f.time_seconds, 0.0f)},
            .cam_right = {v[0], v[4], v[8], (std::max)(finite_or(f.dt, 0.0f), 0.0f)},
            .cam_up = {v[1], v[5], v[9], (std::max)(finite_or(f.fog_density, 0.0f), 0.0f)},
            .wind = {finite_or(f.wind_velocity_mps[0], 0.0f), finite_or(f.wind_velocity_mps[1], 0.0f),
                     finite_or(f.wind_velocity_mps[2], 0.0f), rescatter ? 1.0f : 0.0f},
            .to_sun = {f.to_sun[0], f.to_sun[1], f.to_sun[2], px},
            .sun_radiance = {f.sun_radiance[0], f.sun_radiance[1], f.sun_radiance[2], 0.0f},
            .caps = {desc.rain_particles, desc.mote_particles, desc.leaf_particles, static_cast<u32>(desc.seed)},
            .draws = {stats.rain, stats.motes, stats.leaves, 0u},
            .weights = {finite01(f.rain), finite01(f.fog), finite01(f.wind), 0.0f},
        };
        rescatter = false;
        return c;
    }
};

WeatherParticles::WeatherParticles() : impl_(std::make_unique<Impl>()) {}
WeatherParticles::~WeatherParticles() = default;
WeatherParticles::WeatherParticles(WeatherParticles&&) noexcept = default;
WeatherParticles& WeatherParticles::operator=(WeatherParticles&&) noexcept = default;

Result<void> WeatherParticles::initialize(rhi::IRhiDevice& device, const WeatherParticlesDesc& desc) {
    if (desc.rain_particles + desc.mote_particles + desc.leaf_particles == 0 || desc.output_resource.empty()) {
        return make_error(ErrorCode::InvalidArgument, "WeatherParticlesDesc has no capacity or no output.");
    }
    destroy(device);
    impl_->desc = desc;
    if (auto r = impl_->create(device); !r) {
        device.wait_idle();
        impl_->release(device);
        return r;
    }
    impl_->ready = true;
    impl_->rescatter = true;
    return {};
}

bool WeatherParticles::initialized() const noexcept { return impl_ && impl_->ready; }

Result<bool> WeatherParticles::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 const WeatherParticleFrame& frame) {
    Impl* impl = impl_.get();
    if (!impl->ready) return make_error(ErrorCode::InvalidArgument, "WeatherParticles must be initialized first.");
    if (!weather_particles_wanted(frame) || !frame.irradiance_cubemap.is_valid()) {
        impl->stats = {.capacity = impl->capacity()};
        return false;
    }
    const WeatherConstantsGpu c = impl->constants(camera, frame);
    const u32 drawn = c.draws[0] + c.draws[1] + c.draws[2];
    const rhi::TextureHandle irradiance = frame.irradiance_cubemap;
    const auto res = graph.add_resource({.name = "weather_particle_pool", .kind = RdgResourceKind::Buffer});
    if (!res && res.error().code != ErrorCode::AlreadyExists) return std::unexpected(res.error());

    // Constants go into a fresh ring slot at registration; the upload lands before this frame's work.
    const u64 slot = u64{impl->next_slot} * kUboSlotBytes;
    impl->next_slot = (impl->next_slot + 1u) % kUboSlots;
    auto sim = [impl, c, slot](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        if (auto r = ctx.device->upload_buffer(impl->ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, slot); !r) return r;
        cmd.set_compute_pipeline(impl->sim_pipe);
        cmd.set_uniform_buffer(0, 0, impl->ubo, slot, kUboSlotBytes);
        cmd.set_storage_buffer(0, 1, impl->particles);
        cmd.dispatch((impl->capacity() + kGroupSize - 1u) / kGroupSize, 1, 1, "weather_particles_simulate");
        return {};
    };
    auto draw = [impl, slot, drawn, irradiance](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        const rhi::TextureHandle target = ctx.texture(impl->desc.output_resource);
        if (!target.is_valid()) {
            return make_error(ErrorCode::NotFound, "Weather particle target is missing.", impl->desc.output_resource);
        }
        const rhi::TextureHandle depth =
            impl->desc.depth_resource.empty() ? rhi::TextureHandle{} : ctx.texture(impl->desc.depth_resource);
        cmd.begin_render_pass({.color_targets = {target},
                               .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = false}},
                               .depth_target = depth,
                               .clear_depth = false,
                               .width = ctx.width,
                               .height = ctx.height,
                               .debug_name = "weather_particles_draw"});
        cmd.set_pipeline(impl->draw_pipe);
        cmd.set_uniform_buffer(0, 0, impl->ubo, slot, kUboSlotBytes);
        cmd.set_storage_buffer(0, 2, impl->particles);
        cmd.set_texture(0, 3, irradiance);
        cmd.set_sampler(0, 4, impl->sampler);
        cmd.draw({.vertex_count = drawn * 6u});
        cmd.end_render_pass();
        return {};
    };
    if (auto r = add_pass(graph,
                          {.name = "weather_particles_simulate", .type = RdgPassType::Compute,
                           .shader = "shaders/vfx/weather_particles.slang", .writes = {"weather_particle_pool"}},
                          std::move(sim), impl->desc.insert_before);
        !r) {
        return std::unexpected(r.error());
    }
    std::vector<std::string> reads = {"weather_particle_pool"};
    if (!impl->desc.depth_resource.empty()) reads.push_back(impl->desc.depth_resource);
    if (auto r = add_pass(graph,
                          {.name = "weather_particles_draw", .type = RdgPassType::Graphics,
                           .shader = "shaders/vfx/weather_particles.slang", .reads = std::move(reads),
                           .writes = {impl->desc.output_resource}},
                          std::move(draw), impl->desc.insert_before);
        !r) {
        return std::unexpected(r.error());
    }
    return true;
}

void WeatherParticles::reset() noexcept {
    if (impl_) impl_->rescatter = true;
}

WeatherParticleStats WeatherParticles::stats() const noexcept { return impl_ ? impl_->stats : WeatherParticleStats{}; }

void WeatherParticles::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    if (impl_->ready) device.wait_idle();
    impl_->release(device);
    impl_->stats = {};
    impl_->next_slot = 0;
    impl_->rescatter = true;
}

} // namespace yr::render
