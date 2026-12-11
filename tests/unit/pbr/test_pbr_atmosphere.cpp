// ECR-G07 acceptance (PbrPipeline side): T2 CPU sun / moon, T3 Hillaire LUTs, T5 cloud noise,
// T8 cloud shadow, T9 Sky-SH, T10 round-robin specular IBL. Every GPU case ends with zero
// validation errors (T13).
#include "test_pbr_water_rig.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "test_temp.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace yr;

namespace {

constexpr f32 kDeg = 0.017453292519943295f;
constexpr u32 kW = 96;
constexpr u32 kH = 64;

std::array<f32, 3> sun_at(f32 elev_deg, f32 azim_deg = 0.0f) {
    const f32 e = elev_deg * kDeg, a = azim_deg * kDeg;
    return {std::cos(e) * std::cos(a), std::sin(e), std::cos(e) * std::sin(a)};
}

ecs::SkyAtmosphere sky_with(bool dynamic, bool clouds, f32 coverage = 0.5f) {
    ecs::SkyAtmosphere s{};
    s.dynamic_sky = dynamic;
    s.cloud_enabled = clouds;
    s.cloud_coverage = coverage;
    return s;
}

/// Half-float texels as floats; every value must be finite.
std::vector<f32> halves(const std::vector<u8>& bytes) {
    std::vector<f32> out(bytes.size() / 2);
    for (usize i = 0; i < out.size(); ++i) {
        u16 v = 0;
        std::memcpy(&v, bytes.data() + i * 2, 2);
        REQUIRE((v & 0x7C00u) != 0x7C00u);
        out[i] = glm::unpackHalf1x16(v);
    }
    return out;
}

f32 mean_luminance(const std::vector<f32>& rgba) {
    double sum = 0.0;
    for (usize i = 0; i + 3 < rgba.size(); i += 4) sum += 0.2126 * rgba[i] + 0.7152 * rgba[i + 1] + 0.0722 * rgba[i + 2];
    return static_cast<f32>(sum / static_cast<double>(rgba.size() / 4));
}

struct AtmoRig {
    std::unique_ptr<rhi::IRhiDevice> device;
    render::PbrPipeline pbr;
    render::PbrCameraData cam{};

    bool init(std::unique_ptr<rhi::IRhiDevice> shared = nullptr) {
        device = shared ? std::move(shared) : water_test::make_sync_device();
        if (!device) {
            WARN("Skipping ECR-G07 atmosphere GPU test: no Vulkan device");
            return false;
        }
        REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 256, .ibl_env_size = 32, .enable_gtao = false,
                                         .enable_csm = false})
                    .has_value());
        cam = water_test::camera(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, -10.0f), kW, kH, false);
        return true;
    }

    void frame(const render::AtmosphereSettings& s) {
        REQUIRE(pbr.set_atmosphere(*device, s).has_value());
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        (*c)->begin();
        REQUIRE(pbr.render_atmosphere(*device, **c, cam).has_value());
        (*c)->end();
        REQUIRE(device->submit(**c).has_value());
        device->wait_idle();
    }

    std::vector<f32> read(rhi::TextureHandle t, usize texels) {
        auto bytes = device->readback_texture(t);
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == texels * 8u);
        return halves(*bytes);
    }

    void finish() {
        device->wait_idle();
        pbr.destroy(*device);
        REQUIRE(device->validation_error_count() == 0);
    }
};

/// R / B of the Sky-View row just above the horizon, sun-side half.
f32 horizon_rb(const std::vector<f32>& sv) {
    double r = 0.0, b = 0.0;
    constexpr u32 kRow = 50;
    for (u32 x = 0; x < 96; ++x) {
        r += sv[(kRow * 192u + x) * 4u + 0u];
        b += sv[(kRow * 192u + x) * 4u + 2u];
    }
    return static_cast<f32>(r / std::max(b, 1e-9));
}

} // namespace

TEST_CASE("ECR-G07 T2: CPU sun transmittance and moon hand-off", "[pbr][atmosphere]") {
    const ecs::SkyAtmosphere sky{};
    Vec3 prev(0.0f);
    for (f32 e = 0.5f; e <= 90.0f; e += 0.5f) {
        const Vec3 t = render::atmosphere::sun_transmittance(sky, e * kDeg);
        for (int c = 0; c < 3; ++c) {
            REQUIRE(std::isfinite(t[c]));
            REQUIRE(t[c] >= 0.0f);
            REQUIRE(t[c] <= 1.0f);
            REQUIRE(t[c] + 1e-6f >= prev[c]); // monotonic: lower sun, less light
        }
        prev = t;
    }
    const Vec3 low = render::atmosphere::sun_transmittance(sky, 2.0f * kDeg);
    const Vec3 high = render::atmosphere::sun_transmittance(sky, 45.0f * kDeg);
    CHECK(low.x / low.z > high.x / high.z);
    CHECK(render::atmosphere::sun_transmittance(sky, -2.0f * kDeg) == Vec3(0.0f));

    // Sun -> moon: the light (direction * color) never jumps across the sweep.
    Vec3 prev_light(0.0f);
    bool saw_moon = false;
    for (f32 e = 10.0f; e >= -20.0f; e -= 0.05f) {
        const auto l = render::atmosphere::direct_light(sky, sun_at(e));
        const Vec3 dir(l.direction_to_light[0], l.direction_to_light[1], l.direction_to_light[2]);
        const Vec3 light = dir * glm::length(Vec3(l.color_scale[0], l.color_scale[1], l.color_scale[2]));
        if (e < 10.0f) CHECK(glm::length(light - prev_light) < 0.03f);
        saw_moon = saw_moon || l.moon;
        prev_light = light;
    }
    CHECK(saw_moon);
    CHECK((render::atmosphere::moon_weight(0.0f) == 0.0f && render::atmosphere::moon_weight(-12.0f * kDeg) == 1.0f));
    const auto night = render::atmosphere::direct_light(sky, sun_at(-30.0f));
    CHECK(night.moon);
    CHECK(night.direction_to_light[1] > 0.0f);
    CHECK(night.color_scale[2] > night.color_scale[0]);
    // Non-finite input never escapes.
    const auto bad = render::atmosphere::direct_light(sky, {NAN, INFINITY, 0.0f});
    for (f32 v : bad.color_scale) CHECK(std::isfinite(v));
}

TEST_CASE("ECR-G07 T3: Hillaire LUTs are finite and redden toward sunset", "[pbr][atmosphere]") {
    AtmoRig rig;
    if (!rig.init()) return;
    f32 rb_sunset = 0.0f, rb_noon = 0.0f;
    for (f32 e : {-10.0f, 0.0f, 5.0f, 45.0f, 90.0f}) {
        rig.frame({.sky = sky_with(true, false), .sun_direction = sun_at(e)});
        const auto f = rig.pbr.atmosphere_frame();
        REQUIRE(f.atmosphere);
        REQUIRE(f.dynamic_sky);
        REQUIRE_FALSE(f.clouds);
        const auto sv = rig.read(f.sky_view_lut, 192u * 108u);
        const auto tr = rig.read(f.transmittance_lut, 256u * 64u);
        rig.read(f.multi_scatter_lut, 32u * 32u);
        CHECK(std::ranges::all_of(sv, [](f32 v) { return v >= 0.0f; }));
        CHECK(std::ranges::all_of(tr, [](f32 v) { return v >= 0.0f && v <= 1.0f + 1e-3f; }));
        if (e == 5.0f) rb_sunset = horizon_rb(sv);
        if (e == 90.0f) rb_noon = horizon_rb(sv);
    }
    CHECK(rb_sunset > rb_noon);
    rig.finish();
}

TEST_CASE("ECR-G07 T5: cloud noise is deterministic, tileable and varied", "[pbr][atmosphere][clouds]") {
    AtmoRig a, b;
    if (!a.init()) return;
    REQUIRE(b.init(water_test::make_sync_device()));
    const render::AtmosphereSettings s{.sky = sky_with(false, true, 0.5f), .sun_direction = sun_at(50.0f)};
    a.frame(s);
    b.frame(s);

    // Copy the 3D shape noise into an N x N^2 2D texture (z-major) so it can be read back.
    const auto shader_path = yr::test::unique_temp_path("yr_g07_noise_slices.slang");
    {
        std::ofstream out(shader_path);
        out << "[[vk::binding(0, 0)]] Texture3D<float4> g_src;\n"
               "[[vk::binding(1, 0)]] [[vk::image_format(\"rgba8\")]] RWTexture2D<float4> g_dst;\n"
               "[shader(\"compute\")] [numthreads(4, 4, 4)] void cs_slices(uint3 id : SV_DispatchThreadID) {\n"
               "    uint3 n; g_src.GetDimensions(n.x, n.y, n.z);\n"
               "    if (any(id >= n)) return;\n"
               "    g_dst[uint2(id.x, id.z * n.y + id.y)] = g_src.Load(int4(int3(id), 0));\n"
               "}\n";
    }
    auto compiler = asset::create_slang_compiler();
    REQUIRE(compiler.has_value());
    auto spirv = (*compiler)->compile({.source_path = shader_path.string(), .entry_point = "cs_slices"});
    REQUIRE(spirv.has_value());
    constexpr u32 kN = 128;
    auto read_shape = [&](AtmoRig& rig) {
        auto& dev = *rig.device;
        auto cs = dev.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = spirv->bytecode, .entry_point = "main"});
        REQUIRE(cs.has_value());
        using B = rhi::ResourceBindingDesc;
        auto pso = dev.create_compute_pipeline(
            {.compute_shader = *cs,
             .bindings = {B{.set = 0, .binding = 0, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                          B{.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureUav}}});
        REQUIRE(pso.has_value());
        auto dst = dev.create_texture({.width = kN, .height = kN * kN, .format = rhi::Format::RGBA8_UNORM, .uav = true});
        REQUIRE(dst.has_value());
        auto c = dev.create_command_list();
        REQUIRE(c.has_value());
        (*c)->begin();
        (*c)->set_compute_pipeline(*pso);
        (*c)->set_texture(0, 0, rig.pbr.atmosphere_frame().cloud_shape_noise);
        (*c)->set_storage_texture(0, 1, *dst);
        (*c)->dispatch(kN / 4u, kN / 4u, kN / 4u);
        (*c)->end();
        REQUIRE(dev.submit(**c).has_value());
        dev.wait_idle();
        auto bytes = dev.readback_texture(*dst);
        REQUIRE(bytes.has_value());
        dev.destroy_texture(*dst);
        dev.destroy_compute_pipeline(*pso);
        dev.destroy_shader(*cs);
        return std::move(*bytes);
    };
    const auto na = read_shape(a);
    const auto nb = read_shape(b);
    REQUIRE(na.size() == static_cast<usize>(kN) * kN * kN * 4u);
    CHECK(na == nb); // deterministic across pipelines and devices

    const auto at = [&](u32 x, u32 y, u32 z, u32 ch) {
        return static_cast<f32>(na[((static_cast<usize>(z) * kN + y) * kN + x) * 4u + ch]) / 255.0f;
    };
    for (u32 ch : {0u, 1u}) {
        double sum = 0.0, sq = 0.0, interior = 0.0, seam_x = 0.0, seam_z = 0.0;
        u32 n = 0;
        for (u32 z = 0; z < kN; z += 3) {
            for (u32 y = 0; y < kN; y += 3) {
                const f32 v = at(kN / 2, y, z, ch);
                sum += v;
                sq += v * v;
                interior += std::abs(at(kN / 2 + 1, y, z, ch) - v);
                seam_x += std::abs(at(0, y, z, ch) - at(kN - 1, y, z, ch));
                seam_z += std::abs(at(y, z, 0, ch) - at(y, z, kN - 1, ch));
                ++n;
            }
        }
        const double mean = sum / n;
        INFO("channel " << ch);
        CHECK(sq / n - mean * mean > 1e-3);             // not flat
        CHECK(seam_x / n < 2.5 * interior / n + 0.01);  // wraps like any neighbour step
        CHECK(seam_z / n < 2.5 * interior / n + 0.01);
    }

    // Weather extremes are exact.
    for (f32 cov : {0.0f, 1.0f}) {
        a.frame({.sky = sky_with(false, true, cov), .sun_direction = sun_at(50.0f)});
        auto w = a.device->readback_texture(a.pbr.atmosphere_frame().cloud_weather);
        REQUIRE(w.has_value());
        const u8 expect = cov > 0.5f ? 255u : 0u;
        bool all = true;
        for (usize i = 0; i < w->size(); i += 4) all = all && (*w)[i] == expect;
        CHECK(all);
    }
    std::filesystem::remove(shader_path);
    a.finish();
    b.finish();
}

TEST_CASE("ECR-G07 T9: Sky-SH irradiance of a constant sky and sun colour", "[pbr][atmosphere][ibl]") {
    AtmoRig rig;
    if (!rig.init()) return;
    const std::array<f32, 4> L{0.5f, 0.3f, 0.2f, 1.0f};
    rig.frame({.sky = sky_with(true, false), .sun_direction = sun_at(40.0f), .sh_constant_radiance = L});
    const auto ibl = rig.pbr.current_ibl();
    REQUIRE(ibl.irradiance_cubemap.is_valid());
    REQUIRE(ibl.prefilter_cubemap.is_valid());
    REQUIRE(ibl.brdf_lut.is_valid());
    const auto irr = rig.read(ibl.irradiance_cubemap, 32u * 32u);
    for (usize i = 0; i < irr.size(); i += 4) {
        for (usize c = 0; c < 3; ++c) REQUIRE(std::abs(irr[i + c] - L[c]) <= 0.02f * L[c] + 2e-3f);
    }

    // Real sky, +X face (toward the sun): a low sun leaves warmer ambient than a high one.
    const auto face_rb = [&](f32 elev) {
        rig.frame({.sky = sky_with(true, false), .sun_direction = sun_at(elev)});
        const auto e = rig.read(rig.pbr.current_ibl().irradiance_cubemap, 32u * 32u);
        double r = 0.0, b = 0.0;
        for (usize i = 0; i < e.size(); i += 4) {
            r += e[i];
            b += e[i + 2];
        }
        return r / std::max(b, 1e-9);
    };
    const double rb_low = face_rb(3.0f);
    const double rb_high = face_rb(70.0f);
    CHECK(rb_low > rb_high);
    rig.finish();
}

TEST_CASE("ECR-G07 T10: round-robin specular IBL budget and cycle result", "[pbr][atmosphere][ibl]") {
    AtmoRig a, b;
    if (!a.init()) return;
    REQUIRE(b.init(water_test::make_sync_device()));
    const auto sky = sky_with(true, false);
    a.frame({.sky = sky, .sun_direction = sun_at(30.0f)});
    CHECK(a.pbr.last_sky_ibl_jobs() == 42u); // first frame: full refresh

    // A 3 deg sun move stays below the full-refresh threshold: 2 jobs per frame, 21 frames per cycle.
    const auto moved = sun_at(33.0f);
    for (u32 i = 0; i < 21u; ++i) {
        a.frame({.sky = sky, .sun_direction = moved});
        CHECK(a.pbr.last_sky_ibl_jobs() <= render::atmosphere::kSkyIblJobsPerFrame);
    }
    b.frame({.sky = sky, .sun_direction = moved}); // full refresh at the same sun
    CHECK(b.pbr.last_sky_ibl_jobs() == 42u);
    const auto pa = a.read(a.pbr.current_ibl().prefilter_cubemap, 256u * 256u);
    const auto pb = b.read(b.pbr.current_ibl().prefilter_cubemap, 256u * 256u);
    REQUIRE(pa.size() == pb.size());
    f32 max_rel = 0.0f;
    for (usize i = 0; i < pa.size(); ++i) max_rel = std::max(max_rel, std::abs(pa[i] - pb[i]) / std::max(pb[i], 1e-2f));
    CHECK(max_rel < 1e-2f);

    // A continuous sun_intensity drift stays on the round-robin budget.
    a.frame({.sky = [&] { auto k = sky; k.sun_intensity = 22.0f; return k; }(), .sun_direction = moved});
    CHECK(a.pbr.last_sky_ibl_jobs() <= render::atmosphere::kSkyIblJobsPerFrame);
    // A sun jump beyond 10 deg restarts the cycle as a full refresh.
    a.frame({.sky = sky, .sun_direction = sun_at(60.0f)});
    CHECK(a.pbr.last_sky_ibl_jobs() == 42u);
    a.finish();
    b.finish();
}

TEST_CASE("ECR-G07 T8: cloud shadow darkens only the direct sun", "[pbr][atmosphere][clouds]") {
    auto device = water_test::make_sync_device();
    if (!device) {
        WARN("Skipping ECR-G07 cloud shadow test: no Vulkan device");
        return;
    }
    render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 256, .ibl_env_size = 32, .enable_gtao = false,
                                     .enable_csm = false})
                .has_value());
    auto bundle = pbr_test::GbufferTargetBundle::create(*device, kW, kH);
    auto cube = pbr_test::upload_mesh(*device, asset::create_procedural_cube(1.0f));
    const Mat4 floor_m = glm::translate(Mat4(1.0f), Vec3(0.0f, -0.1f, 0.0f)) * glm::scale(Mat4(1.0f), Vec3(200.0f, 0.2f, 200.0f));
    const std::vector<render::PbrDrawItem> draws{{.model_matrix = pbr_test::to_array(floor_m),
                                                  .prev_model_matrix = pbr_test::to_array(floor_m),
                                                  .vertex_buffer = cube.vb,
                                                  .index_buffer = cube.ib,
                                                  .index_count = cube.index_count,
                                                  .material = {.base_color_factor = {0.7f, 0.7f, 0.7f, 1.0f},
                                                               .metallic_factor = 0.0f,
                                                               .roughness_factor = 0.9f}}};
    const auto cam = water_test::camera(Vec3(0.0f, 12.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f), kW, kH, false);
    const auto render = [&](const ecs::SkyAtmosphere& sky, f32 elev, f32 lux) {
        REQUIRE(pbr.set_atmosphere(*device, {.sky = sky, .sun_direction = sun_at(elev, 30.0f),
                                             .camera_position = cam.position})
                    .has_value());
        render::PbrLightData lights = water_test::sun_light(lux);
        const auto s = sun_at(elev, 30.0f);
        lights.sun_direction = {-s[0], -s[1], -s[2]};
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        auto& cmd = **c;
        cmd.begin();
        REQUIRE(pbr.render_atmosphere(*device, cmd, cam).has_value());
        REQUIRE(pbr.render_gbuffer(*device, cmd, cam, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_deferred_lighting(*device, cmd, cam, lights, bundle.targets, render::IblResources{},
                                             render::CsmCascadeData{}, bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());
        device->wait_idle();
        auto hdr = device->readback_texture(bundle.hdr_lit);
        REQUIRE(hdr.has_value());
        return std::move(*hdr);
    };
    const auto off = render(sky_with(false, false), 50.0f, 60000.0f);
    const auto cov0 = render(sky_with(false, true, 0.0f), 50.0f, 60000.0f);
    const auto cov1 = render(sky_with(false, true, 1.0f), 50.0f, 60000.0f);
    CHECK(cov0 == off);
    const f32 l_off = mean_luminance(halves(off));
    const f32 l_cov1 = mean_luminance(halves(cov1));
    CHECK(l_cov1 < 0.7f * l_off);
    // Ambient only (no sun): identical with or without the overcast layer.
    CHECK(render(sky_with(false, true, 1.0f), 50.0f, 0.0f) == render(sky_with(false, false), 50.0f, 0.0f));
    // Sun on the horizon stays finite.
    const auto horizon = halves(render(sky_with(false, true, 0.7f), 0.5f, 60000.0f));
    CHECK(mean_luminance(horizon) >= 0.0f);

    device->wait_idle();
    pbr.destroy(*device);
    cube.destroy(*device);
    bundle.destroy(*device);
    REQUIRE(device->validation_error_count() == 0);
}
