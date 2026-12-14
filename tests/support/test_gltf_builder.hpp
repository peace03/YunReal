#pragma once

// Writes small glTF 2.0 files (one mesh, several primitives, external .bin) for asset tests, and
// builds a leaf-card "tree": a card primitive of separate quads plus a solid bark primitive.

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace yr::test {

struct GltfPrim {
    std::vector<std::array<float, 3>> pos;
    std::vector<std::array<float, 3>> nrm;
    std::vector<std::array<float, 2>> uv;
    std::vector<std::array<float, 4>> col; ///< COLOR_0 (float VEC4) when not empty
    std::vector<std::uint32_t> idx;
    int material = -1;
};

/// `materials_json` / `extra_json`: the JSON text of the "materials" array and of extra top-level
/// members (e.g. `"images":[...],"textures":[...]`), empty to omit. `node_names`: one named node
/// per entry placing the mesh 10 m apart along X (default: one unnamed node).
inline void write_gltf(const std::filesystem::path& gltf, const std::vector<GltfPrim>& prims,
                       const std::string& materials_json = {}, const std::string& extra_json = {},
                       const std::vector<std::string>& node_names = {}) {
    std::string bin;
    std::string views;
    std::string accessors;
    std::string primitives;
    int view_count = 0;
    const auto add = [&](const void* data, std::size_t bytes, int comps, const char* type, int component_type,
                         std::size_t count, const std::string& minmax = {}) {
        while (bin.size() % 4) bin.push_back('\0');
        views += (view_count ? "," : "") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(bin.size()) +
                 ",\"byteLength\":" + std::to_string(bytes) + "}";
        bin.append(static_cast<const char*>(data), bytes);
        accessors += (view_count ? "," : "") + std::string("{\"bufferView\":") + std::to_string(view_count) +
                     ",\"componentType\":" + std::to_string(component_type) + ",\"count\":" + std::to_string(count) +
                     ",\"type\":\"" + type + "\"" + minmax + "}";
        (void)comps;
        return view_count++;
    };
    for (std::size_t p = 0; p < prims.size(); ++p) {
        const GltfPrim& g = prims[p];
        std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const auto& v : g.pos) {
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], v[a]);
                hi[a] = std::max(hi[a], v[a]);
            }
        }
        const std::string mm = ",\"min\":[" + std::to_string(lo[0]) + "," + std::to_string(lo[1]) + "," +
                               std::to_string(lo[2]) + "],\"max\":[" + std::to_string(hi[0]) + "," +
                               std::to_string(hi[1]) + "," + std::to_string(hi[2]) + "]";
        std::string attrs = "\"POSITION\":" + std::to_string(add(g.pos.data(), g.pos.size() * 12, 3, "VEC3", 5126,
                                                                     g.pos.size(), mm));
        if (!g.nrm.empty()) attrs += ",\"NORMAL\":" + std::to_string(add(g.nrm.data(), g.nrm.size() * 12, 3, "VEC3", 5126, g.nrm.size()));
        if (!g.uv.empty()) attrs += ",\"TEXCOORD_0\":" + std::to_string(add(g.uv.data(), g.uv.size() * 8, 2, "VEC2", 5126, g.uv.size()));
        if (!g.col.empty()) attrs += ",\"COLOR_0\":" + std::to_string(add(g.col.data(), g.col.size() * 16, 4, "VEC4", 5126, g.col.size()));
        const int ind = add(g.idx.data(), g.idx.size() * 4, 1, "SCALAR", 5125, g.idx.size());
        primitives += (p ? "," : "") + std::string("{\"attributes\":{") + attrs + "},\"indices\":" + std::to_string(ind) +
                      (g.material >= 0 ? ",\"material\":" + std::to_string(g.material) : std::string()) + "}";
    }
    while (bin.size() % 4) bin.push_back('\0');
    const std::string bin_name = gltf.stem().string() + ".bin";
    std::ofstream(gltf.parent_path() / bin_name, std::ios::binary).write(bin.data(), static_cast<std::streamsize>(bin.size()));
    std::ofstream out(gltf, std::ios::binary);
    std::string scene_nodes = "0";
    std::string nodes = "{\"mesh\":0}";
    for (std::size_t i = 0; i < node_names.size(); ++i) {
        scene_nodes = i == 0 ? "0" : scene_nodes + "," + std::to_string(i);
        nodes = (i == 0 ? std::string() : nodes + ",") + "{\"name\":\"" + node_names[i] +
                "\",\"mesh\":0,\"translation\":[" + std::to_string(10 * i) + ",0,0]}";
    }
    out << "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[" << scene_nodes
        << "]}],\"nodes\":[" << nodes << "],"
        << "\"buffers\":[{\"byteLength\":" << bin.size() << ",\"uri\":\"" << bin_name << "\"}],"
        << "\"bufferViews\":[" << views << "],\"accessors\":[" << accessors << "],"
        << "\"meshes\":[{\"name\":\"tree\",\"primitives\":[" << primitives << "]}]";
    if (!materials_json.empty()) out << ",\"materials\":" << materials_json;
    if (!extra_json.empty()) out << "," << extra_json;
    out << "}";
}

/// `cards` separate square cards (edge `size`, two triangles each, facing +Z) on a jittered grid
/// around the Y axis, every vertex coloured `ao` (a scan's AO in COLOR_0), material `material`.
inline GltfPrim card_prim(int cards, float size, int material, float ao = 0.3f) {
    GltfPrim g;
    g.material = material;
    for (int c = 0; c < cards; ++c) {
        const float x = static_cast<float>(c % 16) * 0.5f - 4.0f;
        const float y = 1.0f + static_cast<float>(c / 16) * 0.5f;
        const float z = static_cast<float>((c * 7) % 5) * 0.2f - 0.4f;
        const auto base = static_cast<std::uint32_t>(g.pos.size());
        const float h = size * 0.5f;
        g.pos.insert(g.pos.end(), {{x - h, y - h, z}, {x + h, y - h, z}, {x + h, y + h, z}, {x - h, y + h, z}});
        g.nrm.insert(g.nrm.end(), 4, {0.0f, 0.0f, 1.0f});
        g.uv.insert(g.uv.end(), {{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}});
        g.col.insert(g.col.end(), 4, {ao, ao, ao, 1.0f});
        g.idx.insert(g.idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    return g;
}

/// A vertical `n` x `n` quad grid (2 x 4 m, facing +Z) at the origin: the solid "bark".
inline GltfPrim grid_prim(int n, int material) {
    GltfPrim g;
    g.material = material;
    for (int j = 0; j <= n; ++j) {
        for (int i = 0; i <= n; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(n);
            const float v = static_cast<float>(j) / static_cast<float>(n);
            g.pos.push_back({u * 2.0f - 1.0f, v * 4.0f, 0.0f});
            g.nrm.push_back({0.0f, 0.0f, 1.0f});
            g.uv.push_back({u, 1.0f - v});
            g.col.push_back({0.3f, 0.3f, 0.3f, 1.0f});
        }
    }
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const auto a = static_cast<std::uint32_t>(j * (n + 1) + i);
            const auto b = a + 1;
            const auto c = a + static_cast<std::uint32_t>(n + 1);
            const auto d = c + 1;
            g.idx.insert(g.idx.end(), {a, b, d, a, d, c});
        }
    }
    return g;
}

} // namespace yr::test
