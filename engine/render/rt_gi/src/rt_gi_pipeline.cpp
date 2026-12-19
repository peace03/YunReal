#include "rt_gi_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace yr::render {

namespace {

constexpr u64 kAlign = 256;
struct PsoSpec {
    const char* file;
    const char* define; // nullptr = none
    const char* name;
};
// Order matches RtGiPipeline::Impl::psos.
constexpr PsoSpec kPsoSpecs[RtGiPipeline::Impl::kPsoCount] = {
    {"rt_shadows.slang", nullptr, "rt_shadows"},
    {"rt_reflections.slang", nullptr, "rt_reflections"},
    {"rt_diffuse_gi.slang", nullptr, "rt_diffuse_gi"},
    {"rt_denoise.slang", "RT_DENOISE_TEMPORAL", "rt_denoise_temporal"},
    {"rt_denoise.slang", nullptr, "rt_denoise_atrous"},
    {"rt_denoise.slang", "RT_OUT_FORMAT=\"r16f\"", "rt_denoise_atrous_r16"},
    {"rt_composite.slang", nullptr, "rt_composite"},
};

u64 align_up(u64 v) noexcept { return (v + kAlign - 1) & ~(kAlign - 1); }

std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path search_upward(std::filesystem::path base) {
    std::error_code ec;
    for (int i = 0; i < 8; ++i) {
        const auto candidate = base / "shaders" / "rt";
        if (std::filesystem::is_regular_file(candidate / "rt_shadows.slang", ec)) {
            return candidate.lexically_normal();
        }
        if (!base.has_parent_path() || base.parent_path() == base) {
            break;
        }
        base = base.parent_path();
    }
    return {};
}

Result<std::filesystem::path> resolve_shader_dir() {
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto p = search_upward(cwd); !p.empty()) {
            return p;
        }
    }
    if (auto p = search_upward(yr::source_path(__FILE__).parent_path()); !p.empty()) {
        return p;
    }
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/rt directory.");
}

} // namespace

Result<void> RtUploadArena::initialize(rhi::IRhiDevice& device, u64 page_bytes, bool uniform,
                                       bool storage, std::string debug_name) {
    destroy(device);
    page_bytes_ = align_up((std::max)(page_bytes, kAlign));
    uniform_ = uniform;
    storage_ = storage;
    name_ = std::move(debug_name);
    return {};
}

Result<RtBufferSlice> RtUploadArena::upload(rhi::IRhiDevice& device, std::span<const u8> data) {
    const u64 size = align_up((std::max<u64>)(data.size(), 1));
    const u64 epoch = device.completed_submission_count();
    Page* target = nullptr;
    for (auto& p : pages_) {
        if (p.epoch == epoch && p.cursor + size <= p.capacity) {
            target = &p;
            break;
        }
    }
    if (!target) {
        for (auto& p : pages_) {
            if (p.epoch < epoch && size <= p.capacity) {
                p.cursor = 0;
                p.epoch = epoch;
                target = &p;
                break;
            }
        }
    }
    if (!target) {
        const u64 cap = (std::max)(page_bytes_, size);
        auto buf = device.create_buffer({.size_bytes = cap,
                                         .uniform_buffer = uniform_,
                                         .storage_buffer = storage_,
                                         .debug_name = name_ + "_p" + std::to_string(pages_.size())});
        if (!buf) {
            return std::unexpected(buf.error());
        }
        pages_.push_back({.buffer = *buf, .capacity = cap, .cursor = 0, .epoch = epoch});
        target = &pages_.back();
    }
    const u64 offset = target->cursor;
    if (!data.empty()) {
        if (auto r = device.upload_buffer(target->buffer, data, offset); !r) {
            return std::unexpected(r.error());
        }
    }
    target->cursor += size;
    return RtBufferSlice{.buffer = target->buffer, .offset_bytes = offset, .size_bytes = size};
}

void RtUploadArena::destroy(rhi::IRhiDevice& device) {
    for (auto& p : pages_) {
        if (p.buffer.is_valid()) {
            device.destroy_buffer(p.buffer);
        }
    }
    pages_.clear();
}

RtGiPipeline::RtGiPipeline() : impl_(std::make_unique<Impl>()) {}
RtGiPipeline::~RtGiPipeline() = default;
RtGiPipeline::RtGiPipeline(RtGiPipeline&&) noexcept = default;
RtGiPipeline& RtGiPipeline::operator=(RtGiPipeline&&) noexcept = default;

Result<void> RtGiPipeline::initialize(rhi::IRhiDevice& device, const RtGiPipelineDesc& desc) {
    destroy(device);
    impl_->desc = desc;
    impl_->stats = {};
    impl_->stats.ray_query_supported = device.capabilities().ray_query_supported;
    if (!impl_->stats.ray_query_supported) {
        return {}; // Safe fallback: build/trace report UnsupportedFeature.
    }

    auto dir = resolve_shader_dir();
    if (!dir) {
        return std::unexpected(dir.error());
    }
    auto compiler = asset::create_slang_compiler();
    if (!compiler) {
        return std::unexpected(compiler.error());
    }

    auto samp = device.create_sampler({.min_filter = rhi::FilterMode::Nearest,
                                       .mag_filter = rhi::FilterMode::Nearest,
                                       .mip_filter = rhi::FilterMode::Nearest,
                                       .debug_name = "rt_gi_point"});
    if (!samp) {
        return std::unexpected(samp.error());
    }
    impl_->sampler = *samp;
    auto linear = device.create_sampler({.debug_name = "rt_gi_linear"});
    if (!linear) {
        return std::unexpected(linear.error());
    }
    impl_->linear_sampler = *linear;
    auto cube = device.create_texture({.width = 1,
                                       .height = 1,
                                       .format = rhi::Format::RGBA16_FLOAT,
                                       .render_target = true,
                                       .debug_name = "rt_gi_fallback_cube",
                                       .array_size = 6,
                                       .is_cubemap = true});
    if (!cube) {
        return std::unexpected(cube.error());
    }
    impl_->fallback_cube = *cube;

    // Sky (rt_sky.slang): env cube, irradiance cube, linear sampler.
    const rhi::ResourceBindingDesc sky_bindings[3] = {
        {.set = 0, .binding = 8, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 9, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 10, .kind = rhi::BindingKind::Sampler},
    };
    // RT passes: cbuffer, depth/normal/rm SRVs, sampler, TLAS, instance SSBO, output UAV, sky.
    std::vector<rhi::ResourceBindingDesc> trace_bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 3, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 4, .kind = rhi::BindingKind::Sampler},
        {.set = 0, .binding = 5, .kind = rhi::BindingKind::AccelStruct},
        {.set = 0, .binding = 6, .kind = rhi::BindingKind::StorageBufferSrv},
        {.set = 0, .binding = 7, .is_texture = true, .kind = rhi::BindingKind::TextureUav},
    };
    trace_bindings.insert(trace_bindings.end(), std::begin(sky_bindings), std::end(sky_bindings));
    // Denoise: cbuffer, six SRVs, output UAV. Composite adds the sky bindings.
    std::vector<rhi::ResourceBindingDesc> filter_bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer}};
    for (u32 b = 1; b <= 6; ++b) {
        filter_bindings.push_back(
            {.set = 0, .binding = b, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    }
    filter_bindings.push_back(
        {.set = 0, .binding = 7, .is_texture = true, .kind = rhi::BindingKind::TextureUav});
    std::vector<rhi::ResourceBindingDesc> composite_bindings = filter_bindings;
    composite_bindings.insert(composite_bindings.end(), std::begin(sky_bindings),
                              std::end(sky_bindings));

    // Acceleration-structure-only pipeline: nothing traces through RT-GI, so nothing to compile.
    const bool accel_only = !desc.enable_shadows && !desc.enable_reflections && !desc.enable_diffuse_gi;
    for (u32 i = 0; i < (accel_only ? 0u : RtGiPipeline::Impl::kPsoCount); ++i) {
        const PsoSpec& spec = kPsoSpecs[i];
        std::vector<std::string> defines;
        if (spec.define) {
            defines.emplace_back(spec.define);
        }
        if (impl_->desc.reversed_z) {
            defines.emplace_back("YR_REVERSED_Z");
        }
        auto compiled = (*compiler)->compile({
            .source_path = to_utf8(*dir / spec.file),
            .entry_point = "cs_main",
            .target = asset::ShaderTarget::SpirV,
            .include_dirs = {to_utf8(*dir)},
            .defines = std::move(defines),
            .debug_info = true,
        });
        if (!compiled) {
            return std::unexpected(compiled.error());
        }
        auto sh = device.create_shader({.stage = rhi::ShaderStage::Compute,
                                        .spirv = std::move(compiled->bytecode),
                                        .entry_point = "main",
                                        .debug_name = spec.name});
        if (!sh) {
            return std::unexpected(sh.error());
        }
        impl_->shaders[i] = *sh;
        auto pso = device.create_compute_pipeline(
            {.compute_shader = *sh,
             .bindings = i < 3 ? trace_bindings
                         : i == RtGiPipeline::Impl::kPsoCount - 1 ? composite_bindings
                                                                  : filter_bindings,
             .debug_name = spec.name});
        if (!pso) {
            return std::unexpected(pso.error());
        }
        impl_->psos[i] = *pso;
    }
    if (auto r = impl_->ubo_arena.initialize(device, 64 * 1024, true, false, "rt_gi_ubo"); !r) {
        return r;
    }
    if (auto r = impl_->ssbo_arena.initialize(device, 64 * 1024, false, true, "rt_gi_inst"); !r) {
        return r;
    }
    impl_->initialized = true;
    return {};
}

RtGiStats RtGiPipeline::stats() const noexcept { return impl_->stats; }

PbrRayScene RtGiPipeline::ray_scene() const noexcept {
    const auto& s = *impl_;
    if (!s.tlas.is_valid() || !s.instance_slice.buffer.is_valid()) {
        return {};
    }
    return {.tlas = s.tlas,
            .instances = s.instance_slice.buffer,
            .instances_offset_bytes = s.instance_slice.offset_bytes,
            .instances_size_bytes = s.instance_slice.size_bytes,
            .max_distance = s.desc.max_ray_distance,
            .max_radiance = s.desc.max_radiance};
}

void RtGiPipeline::set_environment(const IblResources& ibl) noexcept { impl_->environment = ibl; }

bool rt_bind_environment(const RtGiPipeline::Impl& s, rhi::IRhiCommandList& cmd) {
    const bool has_ibl =
        s.environment.env_cubemap.is_valid() && s.environment.irradiance_cubemap.is_valid();
    cmd.set_texture(0, 8, has_ibl ? s.environment.env_cubemap : s.fallback_cube);
    cmd.set_texture(0, 9, has_ibl ? s.environment.irradiance_cubemap : s.fallback_cube);
    cmd.set_sampler(0, 10, s.linear_sampler);
    return has_ibl;
}

void RtGiPipeline::destroy(rhi::IRhiDevice& device) {
    auto& s = *impl_;
    const bool has_gpu = s.initialized || s.tlas.is_valid() || !s.blas_cache.empty() ||
                         !s.retired_accels.empty() || s.sampler.is_valid();
    if (has_gpu) {
        device.wait_idle();
    }
    s.release_retired_accels(device, true);
    if (s.tlas.is_valid()) {
        device.destroy_accel_struct(s.tlas);
    }
    for (auto& entry : s.blas_cache) {
        device.destroy_accel_struct(entry.second.blas);
    }
    s.blas_cache.clear();
    s.tlas = {};
    s.tlas_capacity = 0;
    for (auto& p : s.psos) {
        if (p.is_valid()) {
            device.destroy_compute_pipeline(p);
        }
        p = {};
    }
    for (auto& sh : s.shaders) {
        if (sh.is_valid()) {
            device.destroy_shader(sh);
        }
        sh = {};
    }
    if (s.sampler.is_valid()) {
        device.destroy_sampler(s.sampler);
    }
    s.sampler = {};
    if (s.linear_sampler.is_valid()) {
        device.destroy_sampler(s.linear_sampler);
    }
    s.linear_sampler = {};
    if (s.fallback_cube.is_valid()) {
        device.destroy_texture(s.fallback_cube);
    }
    s.fallback_cube = {};
    rt_destroy_denoise_targets(s, device);
    s.ubo_arena.destroy(device);
    s.ssbo_arena.destroy(device);
    s.instance_slice = {};
    s.initialized = false;
    s.stats.blas_count = 0;
    s.stats.tlas_instance_count = 0;
}

} // namespace yr::render
