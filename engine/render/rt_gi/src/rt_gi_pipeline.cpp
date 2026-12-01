#include "rt_gi_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace yr::render {

namespace {

constexpr u64 kAlign = 256;
constexpr const char* kShaderFiles[3] = {"rt_shadows.slang", "rt_reflections.slang",
                                         "rt_diffuse_gi.slang"};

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
    if (auto p = search_upward(std::filesystem::path(__FILE__).parent_path()); !p.empty()) {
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

    const std::vector<rhi::ResourceBindingDesc> bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 3, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 4, .kind = rhi::BindingKind::Sampler},
        {.set = 0, .binding = 5, .kind = rhi::BindingKind::AccelStruct},
        {.set = 0, .binding = 6, .kind = rhi::BindingKind::StorageBufferSrv},
        {.set = 0, .binding = 7, .is_texture = true, .kind = rhi::BindingKind::TextureUav},
    };
    for (int i = 0; i < 3; ++i) {
        auto compiled = (*compiler)->compile({
            .source_path = to_utf8(*dir / kShaderFiles[i]),
            .entry_point = "cs_main",
            .target = asset::ShaderTarget::SpirV,
            .include_dirs = {to_utf8(*dir)},
            .debug_info = true,
        });
        if (!compiled) {
            return std::unexpected(compiled.error());
        }
        auto sh = device.create_shader({.stage = rhi::ShaderStage::Compute,
                                        .spirv = std::move(compiled->bytecode),
                                        .entry_point = "main",
                                        .debug_name = kShaderFiles[i]});
        if (!sh) {
            return std::unexpected(sh.error());
        }
        impl_->shaders[i] = *sh;
        auto pso = device.create_compute_pipeline(
            {.compute_shader = *sh, .bindings = bindings, .debug_name = kShaderFiles[i]});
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

void RtGiPipeline::destroy(rhi::IRhiDevice& device) {
    auto& s = *impl_;
    const bool has_gpu = s.initialized || s.tlas.is_valid() || !s.blas_cache.empty() ||
                         s.sampler.is_valid();
    if (has_gpu) {
        device.wait_idle();
    }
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
    s.ubo_arena.destroy(device);
    s.ssbo_arena.destroy(device);
    s.instance_slice = {};
    s.initialized = false;
    s.stats.blas_count = 0;
    s.stats.tlas_instance_count = 0;
}

} // namespace yr::render
