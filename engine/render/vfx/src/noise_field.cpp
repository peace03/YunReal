#include "yunreal/render/noise_field.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace yr::render {

namespace {

constexpr u32 kSlotBytes = 256;
constexpr u32 kSlots = 16;

struct NoiseFieldConstantsGpu {
    std::array<i32, 4> ints0{};
    std::array<i32, 4> ints1{};
    std::array<f32, 4> f0{};
    std::array<f32, 4> f1{};
    std::array<f32, 4> origin{};
};
static_assert(sizeof(NoiseFieldConstantsGpu) <= kSlotBytes);

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> resolve_shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "vfx";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate / "noise_field.slang", ec)) return candidate.lexically_normal();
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
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/vfx/noise_field.slang.");
}

} // namespace

struct GpuNoiseField::Impl {
    rhi::ShaderHandle cs;
    rhi::ComputePipelineHandle pipe;
    rhi::BufferHandle ubo;
    u32 slot = 0;
    bool ready = false;
};

GpuNoiseField::GpuNoiseField() : impl_(std::make_unique<Impl>()) {}
GpuNoiseField::~GpuNoiseField() = default;
GpuNoiseField::GpuNoiseField(GpuNoiseField&&) noexcept = default;
GpuNoiseField& GpuNoiseField::operator=(GpuNoiseField&&) noexcept = default;

Result<void> GpuNoiseField::initialize(rhi::IRhiDevice& device) {
    Impl& im = *impl_;
    if (im.ready) return {};
    auto dir = resolve_shader_dir();
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto c = (*compiler)->compile({.source_path = utf8(*dir / "noise_field.slang"),
                                   .entry_point = "cs_noise_field",
                                   .target = asset::ShaderTarget::SpirV,
                                   .include_dirs = {utf8(*dir)},
                                   .debug_info = true});
    if (!c) return std::unexpected(c.error());
    auto s = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                   .entry_point = "main", .debug_name = "noise_field_cs"});
    if (!s) return std::unexpected(s.error());
    im.cs = *s;
    using rhi::BindingKind;
    auto pso = device.create_compute_pipeline(
        {.compute_shader = im.cs,
         .bindings = {{.binding = 0, .kind = BindingKind::ConstantBuffer}, {.binding = 1, .kind = BindingKind::StorageBufferUav}},
         .debug_name = "noise_field"});
    if (!pso) return std::unexpected(pso.error());
    im.pipe = *pso;
    auto u = device.create_buffer({.size_bytes = u64{kSlotBytes} * kSlots, .uniform_buffer = true, .debug_name = "noise_field_ubo"});
    if (!u) return std::unexpected(u.error());
    im.ubo = *u;
    im.ready = true;
    return {};
}

Result<void> GpuNoiseField::record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const noise::NoiseDesc& d,
                                   const noise::NoiseGrid& g, rhi::BufferHandle out) {
    Impl& im = *impl_;
    if (!im.ready) return make_error(ErrorCode::InvalidArgument, "GpuNoiseField is not initialized.");
    if (auto r = noise::validate(d); !r) return r;
    if (g.width == 0 || g.height == 0 || g.width > 16384 || g.height > 16384) {
        return make_error(ErrorCode::InvalidArgument, "GpuNoiseField grid must be 1..16384 on each side.");
    }
    const NoiseFieldConstantsGpu c{
        .ints0 = {d.seed, static_cast<i32>(d.type), static_cast<i32>(d.fractal), d.octaves},
        .ints1 = {static_cast<i32>(d.cellular_distance), static_cast<i32>(d.cellular_return), static_cast<i32>(g.width),
                  static_cast<i32>(g.height)},
        .f0 = {d.frequency, d.lacunarity, d.gain, d.weighted_strength},
        .f1 = {d.ping_pong_strength, d.cellular_jitter, g.step, 0.0f},
        .origin = {g.origin[0], g.origin[1], 0.0f, 0.0f},
    };
    const u64 offset = u64{im.slot} * kSlotBytes;
    im.slot = (im.slot + 1) % kSlots;
    if (auto r = device.upload_buffer(im.ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, offset); !r) return r;
    cmd.set_compute_pipeline(im.pipe);
    cmd.set_uniform_buffer(0, 0, im.ubo, offset, kSlotBytes);
    cmd.set_storage_buffer(0, 1, out, 0, u64{g.width} * g.height * sizeof(f32));
    cmd.dispatch((g.width + 7u) / 8u, (g.height + 7u) / 8u, 1u, "noise_field");
    return {};
}

Result<std::vector<f32>> GpuNoiseField::generate(rhi::IRhiDevice& device, const noise::NoiseDesc& desc,
                                                 const noise::NoiseGrid& grid, f64* gpu_ms) {
    if (auto r = initialize(device); !r) return std::unexpected(r.error());
    const u64 bytes = u64{grid.width} * grid.height * sizeof(f32);
    auto out = device.create_buffer({.size_bytes = (std::max)(bytes, u64{16}), .storage_buffer = true, .debug_name = "noise_field_out"});
    if (!out) return std::unexpected(out.error());
    auto staging = device.create_buffer({.size_bytes = (std::max)(bytes, u64{16}), .cpu_readable = true, .debug_name = "noise_field_read"});
    if (!staging) {
        device.destroy_buffer(*out);
        return std::unexpected(staging.error());
    }
    const auto cleanup = [&] {
        device.destroy_buffer(*staging);
        device.destroy_buffer(*out);
    };
    auto cmd = device.create_command_list();
    if (!cmd) {
        cleanup();
        return std::unexpected(cmd.error());
    }
    (*cmd)->begin();
    if (auto r = record(device, **cmd, desc, grid, *out); !r) {
        cleanup();
        return std::unexpected(r.error());
    }
    (*cmd)->copy_buffer(*out, *staging, bytes);
    (*cmd)->end();
    if (auto r = device.submit(**cmd); !r) {
        cleanup();
        return std::unexpected(r.error());
    }
    std::vector<f32> values(usize{grid.width} * grid.height);
    auto ok = device.read_buffer(*staging, {reinterpret_cast<u8*>(values.data()), bytes});
    if (gpu_ms) {
        *gpu_ms = 0.0;
        for (const auto& t : device.last_pass_timings()) {
            if (t.pass_name == "noise_field") *gpu_ms += t.gpu_time_ms;
        }
    }
    cleanup();
    if (!ok) return std::unexpected(ok.error());
    if (!*ok) return make_error(ErrorCode::RhiError, "Noise field copy did not complete.");
    return values;
}

void GpuNoiseField::destroy(rhi::IRhiDevice& device) {
    if (!impl_ || !impl_->ready) return;
    Impl& im = *impl_;
    device.wait_idle();
    device.destroy_compute_pipeline(im.pipe);
    device.destroy_shader(im.cs);
    device.destroy_buffer(im.ubo);
    im = {};
}

} // namespace yr::render
