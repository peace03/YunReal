// 2.5-B2 acceptance tests: rain wetness on the terrain (porous darkening, puddles flattening the
// normal and dropping the roughness, rain ripples), the mesh terrain blend (ground layers creep up a
// mesh near the contact line) and parallax occlusion mapping with pixel depth offset.
#include "terrain_test_helpers.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <optional>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;

namespace {

using Rgba = std::array<u8, 4>;

/// Textures created for one test, destroyed before the rig tears the device down.
struct Textures {
    rhi::IRhiDevice* device = nullptr;
    std::vector<rhi::TextureHandle> list;

    rhi::TextureHandle make(u32 res, u32 slices, const std::function<Rgba(u32, u32, u32)>& fn) {
        auto tex = device->create_texture({.width = res, .height = res, .format = rhi::Format::RGBA8_UNORM,
                                           .debug_name = "test_surface_tex", .array_size = slices});
        REQUIRE(tex.has_value());
        std::vector<u8> texels(static_cast<usize>(res) * res * 4u);
        for (u32 s = 0; s < slices; ++s) {
            for (u32 y = 0; y < res; ++y) {
                for (u32 x = 0; x < res; ++x) {
                    const Rgba c = fn(s, x, y);
                    std::copy(c.begin(), c.end(), texels.begin() + (static_cast<usize>(y) * res + x) * 4u);
                }
            }
            REQUIRE(device->upload_texture_slice(*tex, texels, 0, s).has_value());
        }
        list.push_back(*tex);
        return *tex;
    }

    ~Textures() {
        if (!device) return;
        device->wait_idle();
        for (const auto t : list) device->destroy_texture(t);
    }
};

constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kFlatNormal{128, 128, 255, 255};
constexpr Rgba kRoughOrm{255, 230, 0, 255}; // no occlusion, rough (0.9), dielectric

/// Flat terrain (height 0, 129 x 129 samples, 1 m) with one red rough layer.
render::PbrTerrainData red_terrain(TerrainRig& rig, Textures& tx) {
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    t.layer_count = 1;
    t.cliff_layer = 7;
    t.layer_albedo_height = tx.make(4, 2, [](u32, u32, u32) { return kRed; });
    t.layer_normal = tx.make(4, 2, [](u32, u32, u32) { return kFlatNormal; });
    t.layer_orm = tx.make(4, 2, [](u32, u32, u32) { return kRoughOrm; });
    t.splatmaps[0] = tx.make(4, 1, [](u32, u32, u32) { return Rgba{255, 0, 0, 0}; });
    return t;
}

struct Frame {
    std::vector<u8> albedo;
    std::vector<u8> normal;
    std::vector<u8> rm;
};

Frame draw_frame(TerrainRig& rig, const render::PbrCameraData& cam, const std::vector<render::PbrDrawItem>& draws,
             DepthReader* depth = nullptr) {
    auto cmd = rig.device->create_command_list();
    REQUIRE(cmd.has_value());
    (*cmd)->begin();
    REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, draws, rig.bundle.targets).has_value());
    if (depth) depth->record(*rig.device, **cmd, rig.bundle.targets.depth, rig.width, rig.height);
    (*cmd)->end();
    REQUIRE(rig.device->submit(**cmd).has_value());
    rig.device->wait_idle();
    Frame f;
    auto a = rig.device->readback_texture(rig.bundle.targets.albedo);
    auto n = rig.device->readback_texture(rig.bundle.targets.normal);
    auto r = rig.device->readback_texture(rig.bundle.targets.roughness_metallic);
    REQUIRE(a.has_value());
    REQUIRE(n.has_value());
    REQUIRE(r.has_value());
    f.albedo = std::move(*a);
    f.normal = std::move(*n);
    f.rm = std::move(*r);
    return f;
}

/// Pixel of a world point (reversed-Z camera of the rig), nullopt off screen.
std::optional<std::array<u32, 2>> pixel_of(const render::PbrCameraData& cam, u32 w, u32 h, Vec3 p) {
    Mat4 vp{};
    std::memcpy(&vp[0][0], cam.view_proj.data(), sizeof(f32) * 16);
    const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
    if (clip.w <= 1e-4f) return std::nullopt;
    const f32 sx = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(w);
    const f32 sy = (0.5f - clip.y / clip.w * 0.5f) * static_cast<f32>(h);
    if (sx < 0.0f || sy < 0.0f || sx >= static_cast<f32>(w) || sy >= static_cast<f32>(h)) return std::nullopt;
    return std::array<u32, 2>{static_cast<u32>(sx), static_cast<u32>(sy)};
}

render::PbrDrawItem cube_draw(const UploadedMesh& cube, Vec3 center, Vec3 size, const render::PbrMaterialData& mat) {
    const Mat4 m = glm::scale(glm::translate(Mat4(1.0f), center), size);
    return render::PbrDrawItem{.model_matrix = to_array(m), .prev_model_matrix = to_array(m), .vertex_buffer = cube.vb,
                               .index_buffer = cube.ib, .index_count = cube.index_count, .material = mat};
}

} // namespace

TEST_CASE("2.5-B2 rain wetness: off is unchanged, wet darkens, puddles flatten and smooth, rain ripples",
          "[pbr][terrain][wetness][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    rig.pbr.set_terrain(red_terrain(rig, tx));
    const auto cam = camera_at(Vec3(64.0f, 6.0f, 72.0f), Vec3(64.0f, 0.0f, 60.0f), rig.width, rig.height);
    const u32 cx = rig.width / 2u;
    const u32 cy = rig.height / 2u;

    const Frame dry = draw_frame(rig, cam, {});
    // Explicitly disabled = default: bit for bit.
    rig.pbr.set_surface_wetness({.enabled = false, .wetness = 1.0f, .puddle_coverage = 1.0f});
    const Frame off = draw_frame(rig, cam, {});
    CHECK((off.albedo == dry.albedo));
    CHECK((off.rm == dry.rm));
    CHECK((off.normal == dry.normal));

    // Wet, no puddles: darker red, lower roughness (film), normal unchanged.
    rig.pbr.set_surface_wetness({.enabled = true, .wetness = 1.0f, .puddle_coverage = 0.0f});
    const Frame wet = draw_frame(rig, cam, {});
    const Rgba dry_px = read_rgba8(dry.albedo, rig.width, cx, cy);
    const Rgba wet_px = read_rgba8(wet.albedo, rig.width, cx, cy);
    INFO("dry r " << int(dry_px[0]) << " wet r " << int(wet_px[0]));
    CHECK(wet_px[0] < dry_px[0] * 0.75f);
    CHECK(read_rgba8(wet.rm, rig.width, cx, cy)[1] < 40u); // 0.9 -> film ~0.12

    // Full puddle coverage on flat ground: roughness = puddle roughness, normal straight up.
    rig.pbr.set_surface_wetness({.enabled = true, .wetness = 0.0f, .puddle_coverage = 1.0f, .puddle_roughness = 0.05f});
    const Frame pud = draw_frame(rig, cam, {});
    CHECK(std::abs(int(read_rgba8(pud.rm, rig.width, cx, cy)[1]) - 13) <= 2);
    CHECK(read_rgba16f(pud.normal, rig.width, cx, cy)[1] > 0.999f);

    // Rain: ripple rings tilt the puddle normal somewhere; same clock = same image, a later one differs.
    // Ripples fade out once a ring band nears two pixels: big cells seen from close by.
    const auto rain_cam = camera_at(Vec3(64.0f, 1.5f, 66.0f), Vec3(64.0f, 0.0f, 62.0f), rig.width, rig.height);
    const render::PbrSurfaceWetness rain{.enabled = true, .wetness = 0.0f, .puddle_coverage = 1.0f,
                                         .rain_intensity = 1.0f, .ripple_size_m = 2.0f, .ripple_strength = 0.5f,
                                         .time_seconds = 3.0f};
    rig.pbr.set_surface_wetness(rain);
    const Frame r1 = draw_frame(rig, rain_cam, {});
    const Frame r2 = draw_frame(rig, rain_cam, {});
    auto later = rain;
    later.time_seconds = 3.37f;
    rig.pbr.set_surface_wetness(later);
    const Frame r3 = draw_frame(rig, rain_cam, {});
    CHECK((r1.normal == r2.normal));
    CHECK((r1.normal != r3.normal));
    u32 tilted = 0;
    for (u32 y = rig.height / 2u; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const auto n = read_rgba16f(r1.normal, rig.width, x, y);
            CHECK(std::isfinite(n[0]));
            tilted += n[1] < 0.995f ? 1u : 0u;
        }
    }
    CHECK(tilted > 50u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("2.5-B2 terrain blend: the ground layers creep up a mesh near the contact line",
          "[pbr][terrain][terrain_blend][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    Textures tx{rig.device.get()};
    rig.pbr.set_terrain(red_terrain(rig, tx));
    UploadedMesh cube = upload_mesh(*rig.device, asset::create_procedural_cube(1.0f));

    // A blue 2 m cube on the ground, seen from the side (+Z face).
    render::PbrMaterialData blue{.base_color_factor = {0.0f, 0.0f, 1.0f, 1.0f}, .metallic_factor = 0.0f,
                                 .roughness_factor = 0.5f};
    const auto cam = camera_at(Vec3(64.0f, 1.0f, 70.0f), Vec3(64.0f, 0.8f, 64.0f), rig.width, rig.height);
    const auto low = pixel_of(cam, rig.width, rig.height, Vec3(64.0f, 0.15f, 65.0f));
    const auto high = pixel_of(cam, rig.width, rig.height, Vec3(64.0f, 1.5f, 65.0f));
    REQUIRE(low.has_value());
    REQUIRE(high.has_value());

    const Frame plain = draw_frame(rig, cam, {cube_draw(cube, Vec3(64.0f, 1.0f, 64.0f), Vec3(2.0f), blue)});
    const Rgba plain_low = read_rgba8(plain.albedo, rig.width, (*low)[0], (*low)[1]);
    CHECK(plain_low[2] > 200u);
    CHECK(plain_low[0] < 20u);

    render::PbrMaterialData blended = blue;
    blended.terrain_blend_height_m = 1.0f;
    const Frame bf = draw_frame(rig, cam, {cube_draw(cube, Vec3(64.0f, 1.0f, 64.0f), Vec3(2.0f), blended)});
    const Rgba b_low = read_rgba8(bf.albedo, rig.width, (*low)[0], (*low)[1]);
    const Rgba b_high = read_rgba8(bf.albedo, rig.width, (*high)[0], (*high)[1]);
    INFO("low " << int(b_low[0]) << "," << int(b_low[2]) << " high " << int(b_high[0]) << "," << int(b_high[2]));
    CHECK(b_low[0] > 200u);  // terrain red at the contact
    CHECK(b_low[2] < 40u);
    CHECK(b_high[2] > 200u); // mesh untouched above the band
    CHECK((b_high == read_rgba8(plain.albedo, rig.width, (*high)[0], (*high)[1])));
    CHECK(rig.device->validation_error_count() == 0u);
    rig.device->wait_idle();
    cube.destroy(*rig.device);
}

TEST_CASE("2.5-B2 parallax occlusion shifts the relief and the pixel depth offset pushes depth inward",
          "[pbr][parallax][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32, f32) { return -5.0f; })) return; // terrain out of the way
    Textures tx{rig.device.get()};
    UploadedMesh cube = upload_mesh(*rig.device, asset::create_procedural_cube(1.0f));
    DepthReader depth;
    depth.init(*rig.device);

    // Stripes: albedo white on the raised half, black in the grooves; height 1 / 0 alike.
    const auto stripes = [](u32 bright, u32 dark) {
        return [bright, dark](u32, u32 x, u32) {
            const u8 v = static_cast<u8>((x / 8u) % 2u == 0u ? bright : dark);
            return Rgba{v, v, v, 255};
        };
    };
    render::PbrMaterialData flat{.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f}, .metallic_factor = 0.0f,
                                 .roughness_factor = 0.8f};
    flat.double_sided = false; // PDO pushes grazing hits deeper than the slab's back faces
    flat.albedo_tex = tx.make(64, 1, stripes(255, 0));
    render::PbrMaterialData pom = flat;
    pom.height_tex = tx.make(64, 1, stripes(255, 0));
    pom.parallax_depth_m = 0.2f;
    pom.parallax_steps = 32.0f;
    render::PbrMaterialData pdo = pom;
    pdo.pixel_depth_offset = true;

    // A 4 m slab, top face at y = 0, seen at a grazing angle.
    const auto slab = [&](const render::PbrMaterialData& m) {
        return std::vector<render::PbrDrawItem>{cube_draw(cube, Vec3(64.0f, -0.5f, 64.0f), Vec3(4.0f, 1.0f, 4.0f), m)};
    };
    const auto cam = camera_at(Vec3(64.0f, 1.2f, 68.5f), Vec3(64.0f, 0.0f, 64.0f), rig.width, rig.height);
    const Frame f_flat = draw_frame(rig, cam, slab(flat), &depth);
    const auto d_flat = depth.read(*rig.device);
    const Frame f_pom = draw_frame(rig, cam, slab(pom), &depth);
    const auto d_pom = depth.read(*rig.device);
    const Frame f_pdo = draw_frame(rig, cam, slab(pdo), &depth);
    const auto d_pdo = depth.read(*rig.device);

    CHECK((f_pom.albedo != f_flat.albedo)); // the grooves hide part of the raised stripes
    CHECK((d_pom == d_flat));               // without PDO the rasterized depth stays
    CHECK((f_pdo.albedo == f_pom.albedo));  // PDO only changes depth
    u32 deeper = 0, in_front = 0, covered = 0;
    for (usize i = 0; i < d_flat.size(); ++i) {
        if (d_flat[i] <= 0.0f) continue; // reversed-Z: 0 = far (no slab)
        ++covered;
        deeper += d_pdo[i] < d_flat[i] - 1e-7f ? 1u : 0u;
        in_front += d_pdo[i] > d_flat[i] + 1e-7f ? 1u : 0u;
    }
    INFO("covered " << covered << " deeper " << deeper);
    CHECK(covered > 1000u);
    CHECK(deeper > covered / 4u);
    CHECK(in_front == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
    rig.device->wait_idle();
    depth.destroy(*rig.device);
    cube.destroy(*rig.device);
}
