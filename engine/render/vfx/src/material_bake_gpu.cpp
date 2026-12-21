#include "yunreal/render/material_bake_gpu.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace yr::render {

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> resolve_third_party_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "third_party";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate / "FastNoiseLite.hlsl", ec)) return candidate.lexically_normal();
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
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/third_party/FastNoiseLite.hlsl.");
}

struct Constants {
    std::array<i32, 4> dims{};
};

} // namespace

Result<std::vector<f32>> bake_material_graph_gpu(rhi::IRhiDevice& device, const asset::MatGraph& graph, u32 size,
                                                 MaterialBakeGpuStats* stats) {
    if (size == 0) size = graph.size;
    if (size == 0 || size > 8192) return make_error(ErrorCode::InvalidArgument, "material GPU bake size must be 1..8192.");
    MaterialBakeGpuStats st;
    const auto t_compile = Clock::now();
    auto third_party = resolve_third_party_dir();
    if (!third_party) return std::unexpected(third_party.error());
    const std::string source = asset::material_graph_slang_source(graph);
    st.source_bytes = source.size();
    std::error_code ec;
    const auto tmp = std::filesystem::temp_directory_path(ec) /
                     std::format("yr_matgraph_{:016x}_{}.slang", graph.hash, static_cast<u64>(Clock::now().time_since_epoch().count()));
    if (ec) return make_error(ErrorCode::IoError, "No temporary directory for the material shader.");
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(source.data(), static_cast<std::streamsize>(source.size()));
        if (!f) return make_error(ErrorCode::IoError, "Cannot write the material shader.", utf8(tmp));
    }
    auto compiler = asset::create_slang_compiler();
    if (!compiler) {
        std::filesystem::remove(tmp, ec);
        return std::unexpected(compiler.error());
    }
    auto c = (*compiler)->compile({.source_path = utf8(tmp),
                                   .entry_point = "cs_material_bake",
                                   .target = asset::ShaderTarget::SpirV,
                                   .include_dirs = {utf8(*third_party)},
                                   .use_cache = false});
    std::filesystem::remove(tmp, ec);
    if (!c) return std::unexpected(c.error());
    auto cs = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                    .entry_point = "main", .debug_name = "material_bake_cs"});
    if (!cs) return std::unexpected(cs.error());
    using rhi::BindingKind;
    auto pipe = device.create_compute_pipeline(
        {.compute_shader = *cs,
         .bindings = {{.binding = 0, .kind = BindingKind::ConstantBuffer}, {.binding = 1, .kind = BindingKind::StorageBufferUav}},
         .debug_name = "material_bake"});
    if (!pipe) {
        device.destroy_shader(*cs);
        return std::unexpected(pipe.error());
    }
    st.compile_ms = ms_since(t_compile);

    const u64 bytes = u64{size} * size * asset::kMatBakeChannels * sizeof(f32);
    auto ubo = device.create_buffer({.size_bytes = 256, .uniform_buffer = true, .debug_name = "material_bake_ubo"});
    auto out = device.create_buffer({.size_bytes = bytes, .storage_buffer = true, .debug_name = "material_bake_out"});
    auto staging = device.create_buffer({.size_bytes = bytes, .cpu_readable = true, .debug_name = "material_bake_read"});
    const auto cleanup = [&] {
        if (staging) device.destroy_buffer(*staging);
        if (out) device.destroy_buffer(*out);
        if (ubo) device.destroy_buffer(*ubo);
        device.destroy_compute_pipeline(*pipe);
        device.destroy_shader(*cs);
    };
    if (!ubo || !out || !staging) {
        const Error e = !ubo ? ubo.error() : (!out ? out.error() : staging.error());
        cleanup();
        return std::unexpected(e);
    }
    const auto t_run = Clock::now();
    const Constants k{.dims = {static_cast<i32>(size), static_cast<i32>(size), 0, 0}};
    if (auto r = device.upload_buffer(*ubo, {reinterpret_cast<const u8*>(&k), sizeof(k)}, 0); !r) {
        cleanup();
        return std::unexpected(r.error());
    }
    auto cmd = device.create_command_list();
    if (!cmd) {
        cleanup();
        return std::unexpected(cmd.error());
    }
    (*cmd)->begin();
    (*cmd)->set_compute_pipeline(*pipe);
    (*cmd)->set_uniform_buffer(0, 0, *ubo, 0, 256);
    (*cmd)->set_storage_buffer(0, 1, *out, 0, bytes);
    (*cmd)->dispatch((size + 7u) / 8u, (size + 7u) / 8u, 1u, "material_bake");
    (*cmd)->copy_buffer(*out, *staging, bytes);
    (*cmd)->end();
    if (auto r = device.submit(**cmd); !r) {
        cleanup();
        return std::unexpected(r.error());
    }
    std::vector<f32> values(usize{size} * size * asset::kMatBakeChannels);
    auto ok = device.read_buffer(*staging, {reinterpret_cast<u8*>(values.data()), bytes});
    st.total_ms = ms_since(t_run);
    for (const auto& t : device.last_pass_timings()) {
        if (t.pass_name == "material_bake") st.gpu_ms += t.gpu_time_ms;
    }
    cleanup();
    if (!ok) return std::unexpected(ok.error());
    if (!*ok) return make_error(ErrorCode::RhiError, "Material bake copy did not complete.");
    if (stats) *stats = st;
    return values;
}

} // namespace yr::render
