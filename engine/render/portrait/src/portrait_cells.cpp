// 3D skin cells of the "Nobody" renderer (EddizEge/nobody, MIT): dart throwing, pores, neighbours, cell records.
#include "portrait_bake.hpp"

#include <algorithm>
#include <array>

namespace yr::render::portrait {
namespace {

constexpr u32 kNodes = kSkinMapSize * kSkinMapSize;
constexpr u32 kTileBytes = 32 * 32 * 16; ///< KARO x KARO records

/// Uniform `u` of cell_generator.slang.
struct CellConstants {
    u32 size = kSkinMapSize;
    f32 cell_mm = 400.0f / static_cast<f32>(kSkinMapSize);
    u32 seed = 0;
    u32 unused = 0;
    u32 phase_x = 0, phase_y = 0, attempt = 0, order = 0;
};

} // namespace

PackageArray read_entry(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name) {
    auto a = package.read(name);
    if (a) return std::move(*a);
    gpu.fail(a.error());
    return {.type = "u8", .shape = {1, 1, 1, 1}, .bytes = std::vector<u8>(64)};
}

rhi::TextureHandle entry_texture(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name, rhi::Format format, bool volume) {
    const PackageArray a = read_entry(gpu, package, name);
    if (!gpu.ok()) return {};
    const auto t = gpu.texture({.width = a.shape[2], .height = a.shape[1], .depth = volume ? a.shape[0] : 1, .format = format,
                                .debug_name = "portrait_" + std::string(name), .array_size = volume ? 1 : a.shape[0]});
    const u32 layers = volume ? 1 : a.shape[0];
    const usize bytes = a.bytes.size() / layers;
    for (u32 l = 0; l < layers; ++l) gpu.upload(t, std::span(a.bytes).subspan(l * bytes, bytes), l);
    return t;
}

SkinCells bake_skin_cells(PortraitGpu& gpu, const PortraitPackage& package, std::string_view fields, u32 seed) {
    SkinCells out;
    BakeScratch scratch(gpu);
    const auto tiles = read_entry(gpu, package, "cell_tiles");
    std::vector<u8> nodes(usize{kNodes} * 4);
    if (package.has("follicles")) nodes = read_entry(gpu, package, "follicles").bytes;
    nodes.insert(nodes.end(), tiles.bytes.begin(), tiles.bytes.end());
    if (package.has("dome_table")) {
        const auto dome = read_entry(gpu, package, "dome_table").bytes;
        nodes.insert(nodes.end(), dome.begin(), dome.end());
    }
    if (!gpu.ok()) return out;
    out.nodes = gpu.buffer("skin_nodes", nodes);
    out.records = gpu.buffer("skin_cells", u64{std::max(1u, std::ranges::max(tiles.as<u32>()))} * kTileBytes, BufferUse::Storage);
    out.pore_list = gpu.buffer("skin_pores", kNodes, BufferUse::Storage); // room for a pore on every fourth node

    const auto constants = [&](const CellConstants& c) { return scratch.keep(gpu.uniform("bake_constants", c)); };
    const auto neighbours = scratch.keep(gpu.buffer("cell_neighbours", u64{kNodes} * 8, BufferUse::Storage));
    const auto counters = scratch.keep(gpu.buffer("cell_counters", 64, BufferUse::Storage));
    gpu.table["P"] = scratch.keep(entry_texture(gpu, package, fields, rhi::Format::RGBA16_FLOAT));
    gpu.table["linear_sampler"] = gpu.sampler({.max_anisotropy = 8.0f, .debug_name = "portrait_bake"});
    gpu.table["node_table"] = out.nodes;
    gpu.table["cell_records"] = out.records;
    gpu.table["follicle_grid"] = out.pore_list;
    // Dart throwing in 16 interleaved phases, 8 attempts; every dispatch sees the earlier ones.
    for (u32 attempt = 0; attempt < 8; ++attempt) {
        std::vector<rhi::BufferHandle> uniforms;
        for (u32 f = 0; f < 16; ++f) {
            const u32 s = (f * 5 + attempt * 3) % 16;
            uniforms.push_back(constants({.seed = seed, .phase_x = s % 4, .phase_y = s / 4, .attempt = attempt}));
        }
        gpu.run([&](rhi::IRhiCommandList& cmd) {
            for (const auto u : uniforms) gpu.dispatch(cmd, {"cell_generator", "node_scatter"}, {{"u", u}}, 64, 64);
        });
    }
    const ResourceTable resources{{"u", constants({.seed = seed})}, {"K", neighbours}, {"S", counters}};
    for (const char* entry : {"node_select", "pore_list", "cell_neighbours", "cell_build"}) {
        gpu.run([&](rhi::IRhiCommandList& cmd) { gpu.dispatch(cmd, {"cell_generator", entry}, resources, kSkinMapSize / 8, kSkinMapSize / 8); });
    }
    const auto readback = scratch.keep(gpu.buffer("cell_counters_readback", 64, BufferUse::Readback));
    gpu.run([&](rhi::IRhiCommandList& cmd) { cmd.copy_buffer(counters, readback, 64); });
    std::array<u32, 16> values{};
    gpu.read(readback, {reinterpret_cast<u8*>(values.data()), sizeof(values)});
    out.pores = std::min(values[2], kNodes / 4);
    if (gpu.ok() && out.pores == 0) gpu.fail({.code = ErrorCode::RhiError, .message = "Portrait bake: no pores were generated."});
    gpu.table.clear();
    return out;
}

} // namespace yr::render::portrait
