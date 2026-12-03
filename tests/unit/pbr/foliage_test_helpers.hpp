#pragma once

#include "terrain_test_helpers.hpp"

#include "yunreal/render/foliage.hpp"

namespace yr::foliage_test {

/// Plant mesh: two crossed vertical quads (x/z planes), 1 m wide, `h` m tall, base at y = 0.
inline std::vector<render::FoliageVertex> cross_quads(f32 h, u32 color = 0xFFFFFFFFu) {
    std::vector<render::FoliageVertex> v;
    const auto quad = [&](Vec3 axis, Vec3 n) {
        for (const auto& [s, y, u, t] : {std::array<f32, 4>{-0.5f, 0.0f, 0.0f, 1.0f}, {0.5f, 0.0f, 1.0f, 1.0f},
                                         {0.5f, h, 1.0f, 0.0f}, {-0.5f, h, 0.0f, 0.0f}}) {
            const Vec3 p = axis * s + Vec3(0.0f, y, 0.0f);
            v.push_back({.position = {p.x, p.y, p.z}, .normal = {n.x, n.y, n.z},
                         .tangent = {axis.x, axis.y, axis.z, 1.0f}, .uv0 = {u, t}, .color = color});
        }
    };
    quad(Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
    quad(Vec3(0.0f, 0.0f, 1.0f), Vec3(-1.0f, 0.0f, 0.0f));
    return v;
}

inline const std::vector<u32> kCrossIndices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};

/// TerrainRig + one foliage species whose instances are uploaded by `set_instances`.
struct FoliageRig : terrain_test::TerrainRig {
    rhi::BufferHandle vb{};
    rhi::BufferHandle ib{};
    rhi::BufferHandle instances{};
    render::PbrFoliageData data{};
    f32 plant_height = 2.0f;

    bool init_foliage(bool csm, const std::function<f32(f32, f32)>& ground, u32 color = 0xFFFFFFFFu,
                      bool has_colors = false) {
        if (!init(csm, 257, 1.0f, Vec3(-128.0f, 0.0f, -128.0f), ground)) return false;
        const auto verts = cross_quads(plant_height, color);
        vb = upload(std::span<const u8>(reinterpret_cast<const u8*>(verts.data()), verts.size() * sizeof(verts[0])),
                    true, false);
        ib = upload(std::span<const u8>(reinterpret_cast<const u8*>(kCrossIndices.data()), kCrossIndices.size() * 4u),
                    false, true);
        render::PbrMaterialData mat{};
        mat.base_color_factor = {0.2f, 0.8f, 0.2f, 1.0f};
        mat.metallic_factor = 0.0f;
        mat.roughness_factor = 0.8f;
        mat.alpha_cutoff = 0.5f;
        render::PbrFoliageSpecies sp{};
        sp.lod0 = {.vertex_buffer = vb, .index_buffer = ib,
                   .parts = {{.first_index = 0, .index_count = 12, .material = mat}}, .has_colors = has_colors};
        sp.bounds = {.center = {0.0f, plant_height * 0.5f, 0.0f},
                     .radius = std::sqrt(0.5f + 0.25f * plant_height * plant_height), .height = plant_height};
        sp.fade_width_m = 2.0f;
        data.species = {sp};
        return true;
    }

    rhi::BufferHandle upload(std::span<const u8> bytes, bool vertex, bool index) {
        auto b = device->create_buffer({.size_bytes = bytes.size(), .vertex_buffer = vertex, .index_buffer = index,
                                        .storage_buffer = !vertex && !index, .debug_name = "test_foliage_buffer"});
        REQUIRE(b.has_value());
        REQUIRE(device->upload_buffer(*b, bytes).has_value());
        return *b;
    }

    void set_instances(const std::vector<render::FoliageInstance>& inst) {
        if (instances.is_valid()) {
            device->wait_idle();
            device->destroy_buffer(instances);
        }
        instances = upload(std::span<const u8>(reinterpret_cast<const u8*>(inst.data()), inst.size() * 32u), false,
                           false);
        data.instances = instances;
        data.instance_count = static_cast<u32>(inst.size());
        data.species[0].first_instance = 0;
        data.species[0].instance_count = data.instance_count;
        pbr.set_foliage(data);
    }

    /// Shadows (optional) + G-Buffer (+ deferred lighting when `lights`), then waits.
    void frame(const render::PbrCameraData& cam, const render::PbrLightData* lights = nullptr) {
        pbr.set_foliage(data);
        auto cmd = device->create_command_list();
        REQUIRE(cmd.has_value());
        render::CsmCascadeData csm{};
        (*cmd)->begin();
        if (lights) REQUIRE(pbr.render_shadow_cascades(*device, **cmd, cam, *lights, {}, csm).has_value());
        REQUIRE(pbr.render_gbuffer(*device, **cmd, cam, {}, bundle.targets).has_value());
        if (lights) {
            REQUIRE(pbr.render_deferred_lighting(*device, **cmd, cam, *lights, bundle.targets, {}, csm, bundle.hdr_lit)
                        .has_value());
        }
        (*cmd)->end();
        REQUIRE(device->submit(**cmd).has_value());
        device->wait_idle();
    }

    render::FoliageStats stats() {
        const auto s = pbr.last_foliage_stats(*device);
        REQUIRE(s.valid);
        return s;
    }

    /// Sum of draw calls of the foliage_* passes of the last submission.
    u64 foliage_draw_calls() const {
        u64 n = 0;
        for (const auto& t : device->last_pass_timings()) {
            if (t.pass_name.starts_with("foliage_")) n += t.draw_calls;
        }
        return n;
    }

    ~FoliageRig() {
        if (!device) return;
        device->wait_idle();
        pbr.set_foliage(std::nullopt);
        for (auto b : {vb, ib, instances}) {
            if (b.is_valid()) device->destroy_buffer(b);
        }
    }
};

/// Number of texels (of `texel_bytes`) that differ between two readbacks.
inline usize differing_texels(const std::vector<u8>& a, const std::vector<u8>& b, usize texel_bytes) {
    REQUIRE(a.size() == b.size());
    usize n = 0;
    for (usize i = 0; i < a.size(); i += texel_bytes) {
        n += std::memcmp(a.data() + i, b.data() + i, texel_bytes) != 0 ? 1u : 0u;
    }
    return n;
}

/// `nx * nz` plants on a grid starting at (x0, z0) with `step` meters spacing.
inline std::vector<render::FoliageInstance> grid(u32 nx, u32 nz, f32 x0, f32 z0, f32 step, f32 y = 0.0f) {
    std::vector<render::FoliageInstance> out;
    out.reserve(static_cast<usize>(nx) * nz);
    for (u32 z = 0; z < nz; ++z) {
        for (u32 x = 0; x < nx; ++x) {
            out.push_back({.position = {x0 + static_cast<f32>(x) * step, y, z0 + static_cast<f32>(z) * step},
                           .seed = x * 7919u + z * 104729u});
        }
    }
    return out;
}

} // namespace yr::foliage_test
