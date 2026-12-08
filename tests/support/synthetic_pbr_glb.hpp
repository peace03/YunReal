#pragma once

// A high-poly PBR .glb like a generator returns: one closed UV sphere with a single material and
// embedded PNG albedo / normal / metallic-roughness textures. Used by the generated-asset tests.

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

namespace yr::test {

struct SyntheticGlb {
    std::string json;
    std::vector<u8> bin;

    void write(const std::filesystem::path& path) const {
        std::string text = json;
        text.resize((text.size() + 3u) / 4u * 4u, ' ');
        std::vector<u8> out;
        const auto put = [&](u32 v) {
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<u8>(v >> (8 * i)));
        };
        put(0x46546C67u);
        put(2u);
        put(static_cast<u32>(28u + text.size() + bin.size()));
        put(static_cast<u32>(text.size()));
        put(0x4E4F534Au);
        out.insert(out.end(), text.begin(), text.end());
        put(static_cast<u32>(bin.size()));
        put(0x004E4942u);
        out.insert(out.end(), bin.begin(), bin.end());
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    }
};

/// Encoded PNG of a size x size checker of the two colors (8 x 8 squares).
inline std::vector<u8> checker_png(const std::filesystem::path& scratch, u32 size, std::array<u8, 4> a,
                                   std::array<u8, 4> b) {
    asset::ImageRgba8 image{.width = size, .height = size, .pixels = {}};
    image.pixels.reserve(static_cast<usize>(size) * size * 4u);
    const u32 square = size >= 8 ? size / 8 : 1;
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const auto& c = ((x / square + y / square) % 2u) == 0u ? a : b;
            image.pixels.insert(image.pixels.end(), c.begin(), c.end());
        }
    }
    std::filesystem::create_directories(scratch);
    const std::filesystem::path file = scratch / "checker.tmp.png";
    if (!asset::write_png_rgba8(file.string(), image)) {
        return {};
    }
    std::ifstream in(file, std::ios::binary);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::filesystem::remove(file);
    return bytes;
}

/// `rings` x `sectors` sphere of radius 0.5: 2 * sectors * (rings - 1) triangles, closed (seam and
/// pole positions are bit-identical), CCW outward, glTF UVs (V down).
inline SyntheticGlb synthetic_pbr_glb(const std::filesystem::path& scratch, u32 rings, u32 sectors,
                                      u32 texture_size, bool normals = true) {
    std::vector<f32> positions, normal_data, uvs;
    std::vector<u32> indices;
    constexpr f32 kPi = std::numbers::pi_v<f32>;
    for (u32 r = 0; r <= rings; ++r) {
        const f32 phi = kPi * static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 ring = (r == 0 || r == rings) ? 0.0f : std::sin(phi);
        for (u32 s = 0; s <= sectors; ++s) {
            const f32 theta = 2.0f * kPi * static_cast<f32>(s % sectors) / static_cast<f32>(sectors);
            const std::array<f32, 3> n{ring == 0.0f ? 0.0f : ring * std::cos(theta), std::cos(phi),
                                       ring == 0.0f ? 0.0f : -ring * std::sin(theta)};
            for (const f32 v : n) {
                positions.push_back(v * 0.5f);
                normal_data.push_back(v);
            }
            uvs.push_back(static_cast<f32>(s) / static_cast<f32>(sectors));
            uvs.push_back(static_cast<f32>(r) / static_cast<f32>(rings));
        }
    }
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < sectors; ++s) {
            const u32 a = r * (sectors + 1) + s;
            const u32 b = a + sectors + 1;
            if (r != 0) indices.insert(indices.end(), {a, b, a + 1});
            if (r != rings - 1) indices.insert(indices.end(), {a + 1, b, b + 1});
        }
    }

    SyntheticGlb glb;
    std::string views;
    const auto view = [&](const void* data, usize bytes) {
        glb.bin.resize((glb.bin.size() + 3u) / 4u * 4u, 0);
        views += std::format(R"({}{{"buffer":0,"byteOffset":{},"byteLength":{}}})", views.empty() ? "" : ",",
                             glb.bin.size(), bytes);
        const auto* p = static_cast<const u8*>(data);
        glb.bin.insert(glb.bin.end(), p, p + bytes);
    };
    view(positions.data(), positions.size() * 4u);
    view(normal_data.data(), normal_data.size() * 4u);
    view(uvs.data(), uvs.size() * 4u);
    view(indices.data(), indices.size() * 4u);
    const std::vector<u8> images[] = {
        checker_png(scratch, texture_size, {200, 90, 40, 255}, {60, 140, 200, 255}),   // albedo
        checker_png(scratch, texture_size, {170, 150, 240, 255}, {170, 150, 240, 255}), // normal (uniform tilt)
        checker_png(scratch, texture_size, {255, 200, 20, 255}, {255, 90, 20, 255}),    // metallic-roughness
    };
    for (const auto& image : images) {
        view(image.data(), image.size());
    }
    glb.bin.resize((glb.bin.size() + 3u) / 4u * 4u, 0);

    const usize vertices = positions.size() / 3;
    glb.json = std::format(
        R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],)"
        R"("meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,{}"TEXCOORD_0":2}},"indices":3,"material":0}}]}}],)"
        R"("materials":[{{"pbrMetallicRoughness":{{"baseColorTexture":{{"index":0}},"metallicRoughnessTexture":{{"index":2}},)"
        R"("metallicFactor":0.25,"roughnessFactor":0.8}},"normalTexture":{{"index":1}}}}],)"
        R"("textures":[{{"source":0}},{{"source":1}},{{"source":2}}],)"
        R"("images":[{{"bufferView":4,"mimeType":"image/png"}},{{"bufferView":5,"mimeType":"image/png"}},{{"bufferView":6,"mimeType":"image/png"}}],)"
        R"("accessors":[{{"bufferView":0,"componentType":5126,"count":{},"type":"VEC3","min":[-0.5,-0.5,-0.5],"max":[0.5,0.5,0.5]}},)"
        R"({{"bufferView":1,"componentType":5126,"count":{},"type":"VEC3"}},)"
        R"({{"bufferView":2,"componentType":5126,"count":{},"type":"VEC2"}},)"
        R"({{"bufferView":3,"componentType":5125,"count":{},"type":"SCALAR"}}],)"
        R"("bufferViews":[{}],"buffers":[{{"byteLength":{}}}]}})",
        normals ? R"("NORMAL":1,)" : "", vertices, vertices, vertices, indices.size(), views, glb.bin.size());
    return glb;
}

} // namespace yr::test
