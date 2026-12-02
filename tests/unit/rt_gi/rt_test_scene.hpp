#pragma once
// Shared RT-GI test scene: a floor, a hovering slab and a red emissive wall, plus readback helpers.

#include "../pbr/pbr_test_helpers.hpp"

#include "yunreal/render/rt_gi_pipeline.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>

namespace rt_test {

using namespace yr;
using namespace yr::pbr_test;


inline constexpr u32 kW = 128;
inline constexpr u32 kH = 128;

struct GpuMesh {
    rhi::BufferHandle vb{};
    rhi::BufferHandle ib{};
    u32 vertex_count = 0;
    u32 index_count = 0;
};

inline GpuMesh upload_rt_mesh(rhi::IRhiDevice& device, const asset::MeshAsset& mesh) {
    const auto vb_bytes = std::span<const u8>(reinterpret_cast<const u8*>(mesh.vertices.data()),
                                              mesh.vertices.size() * sizeof(asset::Vertex));
    const auto ib_bytes = std::span<const u8>(reinterpret_cast<const u8*>(mesh.indices.data()),
                                              mesh.indices.size() * sizeof(u32));
    auto vb = device.create_buffer({.size_bytes = vb_bytes.size(),
                                    .vertex_buffer = true,
                                    .accel_struct_build_input = true,
                                    .debug_name = "rt_test_vb"});
    auto ib = device.create_buffer({.size_bytes = ib_bytes.size(),
                                    .index_buffer = true,
                                    .accel_struct_build_input = true,
                                    .debug_name = "rt_test_ib"});
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device.upload_buffer(*vb, vb_bytes).has_value());
    REQUIRE(device.upload_buffer(*ib, ib_bytes).has_value());
    return {*vb, *ib, static_cast<u32>(mesh.vertices.size()), static_cast<u32>(mesh.indices.size())};
}

inline Mat4 trs(Vec3 pos, Vec3 scale) {
    return glm::translate(Mat4(1.0f), pos) * glm::scale(Mat4(1.0f), scale);
}

struct Scene {
    GpuMesh cube;
    std::vector<render::RtDrawItem> rt;
    std::vector<render::PbrDrawItem> pbr;

    void add(const Mat4& m, std::array<f32, 4> color, std::array<f32, 3> emissive = {0, 0, 0},
             f32 roughness = 0.5f, f32 metallic = 0.0f) {
        rt.push_back({.vertex_buffer = cube.vb,
                      .index_buffer = cube.ib,
                      .vertex_count = cube.vertex_count,
                      .vertex_stride_bytes = sizeof(asset::Vertex),
                      .index_count = cube.index_count,
                      .model_matrix = to_array(m),
                      .base_color = color,
                      .emissive = emissive,
                      .roughness = roughness,
                      .metallic = metallic});
        pbr.push_back({.model_matrix = to_array(m),
                       .prev_model_matrix = to_array(m),
                       .vertex_buffer = cube.vb,
                       .index_buffer = cube.ib,
                       .index_count = cube.index_count,
                       .material = {.base_color_factor = color,
                                    .metallic_factor = metallic,
                                    .roughness_factor = roughness,
                                    .emissive_factor = emissive}});
    }
};

// Floor top at y=0, slab hovering at y=1, red emissive wall at x=-3.
inline void build_scene(rhi::IRhiDevice& device, Scene& s, f32 floor_roughness = 0.5f,
                 f32 floor_metallic = 0.0f) {
    // Distinct buffers per instance would hide BLAS caching; the shared cube exercises it.
    s.cube = upload_rt_mesh(device, asset::create_procedural_cube(1.0f));
    s.add(trs({0, -0.1f, 0}, {10, 0.2f, 10}), {0.6f, 0.6f, 0.6f, 1}, {0, 0, 0}, floor_roughness,
          floor_metallic);
    s.add(trs({0, 1.0f, 0}, {2, 0.2f, 2}), {0.8f, 0.8f, 0.2f, 1});
    s.add(trs({-3, 2, 0}, {0.2f, 4, 10}), {0.9f, 0.1f, 0.1f, 1}, {1.5f, 0.1f, 0.1f});
}

inline render::PbrLightData sun_down() {
    render::PbrLightData l{};
    l.sun.color = {1.0f, 1.0f, 1.0f};
    l.sun.intensity_lux = 100000.0f;
    l.sun_direction = {0.0f, -1.0f, 0.0f};
    return l;
}

// Maps a world point to the pixel the RT shader samples (ndc.y flipped).
inline std::array<u32, 2> project(const render::PbrCameraData& cam, Vec3 p, u32 w = kW,
                                  u32 h = kH) {
    const Mat4 vp = glm::make_mat4(cam.view_proj.data());
    const Vec4 c = vp * Vec4(p, 1.0f);
    const f32 nx = c.x / c.w;
    const f32 ny = c.y / c.w;
    return {static_cast<u32>((nx * 0.5f + 0.5f) * static_cast<f32>(w)),
            static_cast<u32>((1.0f - ny) * 0.5f * static_cast<f32>(h))};
}

inline f32 read_r16(const std::vector<u8>& buf, u32 x, u32 y) {
    u16 raw = 0;
    std::memcpy(&raw, buf.data() + (static_cast<size_t>(y) * kW + x) * 2u, 2u);
    return half_to_float(raw);
}

struct Targets {
    GbufferTargetBundle gbuf;
    rhi::TextureHandle shadows{}, refl{}, gi{};
};

inline Targets make_targets(rhi::IRhiDevice& device) {
    Targets t;
    t.gbuf = GbufferTargetBundle::create(device, kW, kH);
    auto mk = [&](rhi::Format f, const char* n) {
        auto r = device.create_texture(
            {.width = kW, .height = kH, .format = f, .uav = true, .debug_name = n});
        REQUIRE(r.has_value());
        return *r;
    };
    t.shadows = mk(rhi::Format::R16_FLOAT, "rt_shadows_t");
    t.refl = mk(rhi::Format::RGBA16_FLOAT, "rt_refl_t");
    t.gi = mk(rhi::Format::RGBA16_FLOAT, "rt_gi_t");
    return t;
}

inline std::unique_ptr<rhi::IRhiDevice> make_device() {
    auto d = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    REQUIRE(d.has_value());
    return std::move(*d);
}


} // namespace rt_test
