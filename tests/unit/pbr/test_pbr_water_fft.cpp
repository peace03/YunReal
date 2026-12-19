// ECR-G05 acceptance (FFT backend): the h0 spectrum is Hermitian and normalized to Hs, the GPU
// butterfly kernel matches a CPU DFT, the spectrum -> FFT -> resolve chain reproduces the directly
// summed wave field, and switching Gerstner -> FFT keeps the water PSO with no validation errors.
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <random>

using namespace yr;

namespace {

constexpr u32 kN = render::water::kFftSize;
constexpr u32 kLayers = render::water::kFftCascades;
constexpr f64 kTwoPi = 2.0 * std::numbers::pi;
using cd = std::complex<f64>;

/// Directly compiled FFT kernels and the resources a test dispatches them with.
struct FftGpu {
    rhi::IRhiDevice& dev;
    std::vector<rhi::ShaderHandle> shaders;
    std::vector<rhi::ComputePipelineHandle> psos;
    std::vector<rhi::TextureHandle> textures;
    std::vector<rhi::BufferHandle> buffers;

    ~FftGpu() {
        dev.wait_idle();
        for (auto h : psos) dev.destroy_compute_pipeline(h);
        for (auto h : shaders) dev.destroy_shader(h);
        for (auto h : textures) dev.destroy_texture(h);
        for (auto h : buffers) dev.destroy_buffer(h);
    }

    /// Kernel `file` with a constant buffer at 0 then `kinds` at 1, 2, ...
    rhi::ComputePipelineHandle kernel(const char* file, std::initializer_list<rhi::BindingKind> kinds) {
        auto compiler = asset::create_slang_compiler();
        REQUIRE(compiler.has_value());
        const auto u8 = (pbr_test::locate_pbr_shaders() / file).u8string();
        auto compiled = (*compiler)->compile(
            {.source_path = std::string(reinterpret_cast<const char*>(u8.data()), u8.size()), .entry_point = "cs_main"});
        REQUIRE(compiled.has_value());
        auto cs = dev.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = compiled->bytecode,
                                     .entry_point = "main", .debug_name = file});
        REQUIRE(cs.has_value());
        shaders.push_back(*cs);
        std::vector<rhi::ResourceBindingDesc> b{{.binding = 0, .kind = rhi::BindingKind::ConstantBuffer}};
        u32 slot = 1;
        for (auto k : kinds) b.push_back({.binding = slot++, .is_texture = true, .kind = k});
        auto pso = dev.create_compute_pipeline({.compute_shader = *cs, .bindings = std::move(b), .debug_name = file});
        REQUIRE(pso.has_value());
        psos.push_back(*pso);
        return *pso;
    }

    /// 256^2 x 3 array; `slice0` (RGBA texels) uploaded to slice 0, zeros elsewhere.
    rhi::TextureHandle array(rhi::Format fmt, bool uav, const std::vector<f32>& slice0 = {}) {
        auto t = dev.create_texture({.width = kN, .height = kN, .format = fmt, .uav = uav,
                                     .debug_name = "test_water_fft", .array_size = kLayers});
        REQUIRE(t.has_value());
        textures.push_back(*t);
        if (fmt == rhi::Format::RGBA32_FLOAT) {
            std::vector<f32> zero(static_cast<usize>(kN) * kN * 4u, 0.0f);
            for (u32 s = 0; s < kLayers; ++s) {
                const auto& src = (s == 0u && !slice0.empty()) ? slice0 : zero;
                REQUIRE(dev.upload_texture_slice(*t, std::span(reinterpret_cast<const u8*>(src.data()),
                                                               src.size() * sizeof(f32)), 0, s)
                            .has_value());
            }
        }
        return *t;
    }

    /// WaterFftConstantsGpu (48 B): the 8 test floats, then `weather` = (1, 0, 0, 0) (no weather).
    rhi::BufferHandle constants(std::array<f32, 8> head) {
        std::array<f32, 12> c{};
        std::copy(head.begin(), head.end(), c.begin());
        c[8] = 1.0f;
        auto b = dev.create_buffer({.size_bytes = sizeof(c), .uniform_buffer = true, .debug_name = "test_water_fft_cb"});
        REQUIRE(b.has_value());
        REQUIRE(dev.upload_buffer(*b, std::span(reinterpret_cast<const u8*>(c.data()), sizeof(c))).has_value());
        buffers.push_back(*b);
        return *b;
    }

    std::vector<f32> read_f32(rhi::TextureHandle t) {
        auto bytes = dev.readback_texture(t); // slice 0
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == static_cast<usize>(kN) * kN * 16u);
        std::vector<f32> out(bytes->size() / sizeof(f32));
        std::memcpy(out.data(), bytes->data(), bytes->size());
        return out;
    }
};

/// Records row then column butterflies on spec0/spec1 (all slices).
void record_fft(FftGpu& g, rhi::IRhiCommandList& cmd, rhi::ComputePipelineHandle pso, rhi::TextureHandle s0,
                rhi::TextureHandle s1) {
    constexpr u32 all = std::numeric_limits<u32>::max();
    for (u32 axis = 0; axis < 2u; ++axis) {
        const auto cb = g.constants({0, 0, 0, 0, 0, static_cast<f32>(axis), 0, 0});
        cmd.set_compute_pipeline(pso);
        cmd.set_uniform_buffer(0, 0, cb, 0, 48);
        cmd.set_storage_texture(0, 1, s0, 0, all);
        cmd.set_storage_texture(0, 2, s1, 0, all);
        cmd.dispatch(kN, 1u, kLayers, axis == 0u ? "test_fft_rows" : "test_fft_columns");
    }
}

} // namespace

TEST_CASE("FFT h0 spectrum is Hermitian, seeded and normalized to Hs", "[pbr][water][fft][cpu]") {
    render::PbrWaterData w{.wave_height_m = 2.0f, .wave_length_m = 30.0f, .wind_dir_deg = 25.0f};
    const auto h0 = render::water::build_fft_h0(w);
    REQUIRE(h0.size() == static_cast<usize>(kLayers) * kN * kN * 4u);
    f64 energy = 0.0;
    f32 max_herm = 0.0f;
    for (u32 c = 0; c < kLayers; ++c) {
        for (u32 y = 0; y < kN; ++y) {
            for (u32 x = 0; x < kN; ++x) {
                const f32* t = &h0[((static_cast<usize>(c) * kN + y) * kN + x) * 4u];
                const f32* m = &h0[((static_cast<usize>(c) * kN + ((kN - y) % kN)) * kN + ((kN - x) % kN)) * 4u];
                energy += static_cast<f64>(t[0]) * t[0] + static_cast<f64>(t[1]) * t[1];
                max_herm = std::max({max_herm, std::abs(t[2] - m[0]), std::abs(t[3] + m[1])});
            }
        }
    }
    CHECK(max_herm == 0.0f);
    CHECK(std::abs(4.0 * std::sqrt(2.0 * energy) - 2.0) < 1e-3);
    auto other = w;
    other.wave_seed = 2u;
    CHECK(render::water::build_fft_h0(other) != h0);
    CHECK(render::water::build_fft_h0(w) == h0);
    const auto lengths = render::water::fft_cascade_lengths(w);
    CHECK(lengths[0] == 120.0f);
    CHECK((lengths[0] > lengths[1] && lengths[1] > lengths[2]));
    // Distance fade: cascade 0 carries the dominant wave and fades exactly where Gerstner wave 0 does.
    const auto longest = render::water::fft_cascade_wavelengths(w);
    const f32 gerstner_dominant = 2.0f * std::numbers::pi_v<f32> / render::water::build_gerstner_waves(w)[0].k;
    CHECK(std::abs(longest[0] - gerstner_dominant) < 1e-3f * gerstner_dominant);
    CHECK((longest[0] > longest[1] && longest[1] > longest[2]));
    CHECK(longest[1] <= lengths[1]);
}

TEST_CASE("GPU FFT butterfly kernel matches a CPU 2D inverse DFT", "[pbr][water][fft][vulkan]") {
    auto dev = water_test::make_sync_device();
    if (!dev) {
        WARN("Skipping FFT GPU test: no Vulkan device");
        return;
    }
    {
        FftGpu g{.dev = *dev};
        const auto pso = g.kernel("water_fft_butterfly.slang", {rhi::BindingKind::TextureUav, rhi::BindingKind::TextureUav});
        std::mt19937 rng(7u);
        std::uniform_real_distribution<f32> dist(-1.0f, 1.0f);
        std::vector<f32> input(static_cast<usize>(kN) * kN * 4u);
        for (f32& v : input) v = dist(rng);
        const auto s0 = g.array(rhi::Format::RGBA32_FLOAT, true, input);
        const auto s1 = g.array(rhi::Format::RGBA32_FLOAT, true, input);
        auto cmd = dev->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        record_fft(g, **cmd, pso, s0, s1);
        (*cmd)->end();
        REQUIRE(dev->submit(**cmd).has_value());
        dev->wait_idle();
        const auto gpu = g.read_f32(s0);

        // CPU reference: separable unnormalized inverse DFT (rows, then columns), both channel pairs.
        std::vector<cd> tw(kN);
        for (u32 i = 0; i < kN; ++i) tw[i] = std::polar(1.0, kTwoPi * i / kN);
        f64 max_err = 0.0, sum_sq = 0.0;
        for (u32 pair = 0; pair < 2u; ++pair) {
            std::vector<cd> a(static_cast<usize>(kN) * kN), b(a.size());
            for (usize i = 0; i < a.size(); ++i) a[i] = cd(input[i * 4u + pair * 2u], input[i * 4u + pair * 2u + 1u]);
            for (u32 y = 0; y < kN; ++y) {
                for (u32 x = 0; x < kN; ++x) {
                    cd s{};
                    for (u32 k = 0; k < kN; ++k) s += a[y * kN + k] * tw[(k * x) % kN];
                    b[y * kN + x] = s;
                }
            }
            for (u32 x = 0; x < kN; ++x) {
                for (u32 y = 0; y < kN; ++y) {
                    cd s{};
                    for (u32 k = 0; k < kN; ++k) s += b[k * kN + x] * tw[(k * y) % kN];
                    const usize i = static_cast<usize>(y) * kN + x;
                    const cd got(gpu[i * 4u + pair * 2u], gpu[i * 4u + pair * 2u + 1u]);
                    max_err = std::max(max_err, std::abs(got - s));
                    sum_sq += std::norm(s);
                }
            }
        }
        const f64 rms = std::sqrt(sum_sq / (2.0 * kN * kN));
        INFO("max abs error " << max_err << " rms " << rms);
        CHECK(max_err / rms < 1e-3);
    }
    REQUIRE(dev->validation_error_count() == 0u);
}

TEST_CASE("FFT spectrum -> FFT -> resolve chain matches the directly summed wave field", "[pbr][water][fft][vulkan]") {
    auto dev = water_test::make_sync_device();
    if (!dev) {
        WARN("Skipping FFT GPU test: no Vulkan device");
        return;
    }
    {
        FftGpu g{.dev = *dev};
        using K = rhi::BindingKind;
        const auto spectrum = g.kernel("water_fft_spectrum.slang", {K::TextureSrv, K::TextureUav, K::TextureUav});
        const auto butterfly = g.kernel("water_fft_butterfly.slang", {K::TextureUav, K::TextureUav});
        const auto resolve = g.kernel("water_fft_resolve.slang",
                                      {K::TextureUav, K::TextureUav, K::TextureUav, K::TextureUav, K::TextureUav});
        const render::PbrWaterData w{.wave_height_m = 1.5f, .wave_length_m = 12.0f, .wind_dir_deg = 30.0f};
        const auto h0_all = render::water::build_fft_h0(w);
        const std::vector<f32> h0(h0_all.begin(), h0_all.begin() + static_cast<std::ptrdiff_t>(kN) * kN * 4);
        const auto lengths = render::water::fft_cascade_lengths(w);
        constexpr f32 t = 12.5f;
        const auto h0_tex = g.array(rhi::Format::RGBA32_FLOAT, false, h0);
        const auto s0 = g.array(rhi::Format::RGBA32_FLOAT, true);
        const auto s1 = g.array(rhi::Format::RGBA32_FLOAT, true);
        const auto disp = g.array(rhi::Format::RGBA16_FLOAT, true);
        const auto slope = g.array(rhi::Format::RGBA16_FLOAT, true);
        const auto slope_div = g.array(rhi::Format::RGBA16_FLOAT, true);
        constexpr u32 all = std::numeric_limits<u32>::max();
        auto cmd = dev->create_command_list();
        REQUIRE(cmd.has_value());
        auto& c = **cmd;
        c.begin();
        const auto cb = g.constants({lengths[0], lengths[1], lengths[2], t, 1.0f, 0.0f, 0.0f, 0.0f});
        c.set_compute_pipeline(spectrum);
        c.set_uniform_buffer(0, 0, cb, 0, 48);
        c.set_texture(0, 1, h0_tex);
        c.set_storage_texture(0, 2, s0, 0, all);
        c.set_storage_texture(0, 3, s1, 0, all);
        c.dispatch(kN / 16u, kN / 16u, kLayers, "test_fft_spectrum");
        record_fft(g, c, butterfly, s0, s1);
        c.set_compute_pipeline(resolve);
        c.set_uniform_buffer(0, 0, cb, 0, 48);
        c.set_storage_texture(0, 1, s0, 0, all);
        c.set_storage_texture(0, 2, s1, 0, all);
        c.set_storage_texture(0, 3, disp, 0, all);
        c.set_storage_texture(0, 4, slope, 0, all);
        c.set_storage_texture(0, 5, slope_div, 0, all);
        c.dispatch(kN / 16u, kN / 16u, kLayers, "test_fft_resolve");
        c.end();
        REQUIRE(dev->submit(c).has_value());
        dev->wait_idle();
        auto rb = dev->readback_texture(disp);
        REQUIRE(rb.has_value());
        auto rb_lap = dev->readback_texture(slope_div);
        REQUIRE(rb_lap.has_value());

        // Direct sum of cascade 0: h(x) = sum_k [h0 e^{i w t} + conj(h0(-k)) e^{-i w t}] e^{i k.x}.
        const f64 step = kTwoPi / render::water::kRepeatSeconds;
        f32 max_err_h = 0.0f, max_err_dx = 0.0f, max_h = 0.0f, max_err_lap = 0.0f, max_lap = 0.0f;
        const f64 texel = lengths[0] / static_cast<f64>(kN);
        for (u32 s = 0; s < 12u; ++s) {
            const u32 px = (s * 97u + 13u) % kN;
            const u32 py = (s * 53u + 101u) % kN;
            cd h_sum{}, dx_sum{}, lap_sum{};
            for (u32 b = 0; b < kN; ++b) {
                for (u32 a = 0; a < kN; ++a) {
                    const f32* t0 = &h0[(static_cast<usize>(b) * kN + a) * 4u];
                    if (t0[0] == 0.0f && t0[1] == 0.0f && t0[2] == 0.0f && t0[3] == 0.0f) continue;
                    const f64 n = static_cast<f64>(a) - 128.0, m = static_cast<f64>(b) - 128.0;
                    const f64 kx = n * kTwoPi / lengths[0], kz = m * kTwoPi / lengths[0];
                    const f64 kl = std::hypot(kx, kz);
                    const f64 q = kl > 0.0 ? std::max(std::round(std::sqrt(9.81 * kl) / step), 1.0) : 0.0;
                    const f64 phase = kTwoPi * (q * t / 240.0 - std::floor(q * t / 240.0));
                    const cd e = std::polar(1.0, phase);
                    const cd h = cd(t0[0], t0[1]) * e + cd(t0[2], t0[3]) * std::conj(e);
                    const cd wave = std::polar(1.0, kTwoPi * (n * px + m * py) / kN);
                    h_sum += h * wave;
                    dx_sum += cd(0.0, kl > 0.0 ? kx / kl : 0.0) * h * wave;
                    // slope_div: central differences of the exact slopes, i.e. -k sin(k texel) / texel per axis.
                    lap_sum += -(kx * std::sin(kx * texel) + kz * std::sin(kz * texel)) / texel * h * wave;
                }
            }
            const auto half = [&](u32 ch) {
                return pbr_test::read_rgba16f(*rb, kN, px, py)[ch];
            };
            max_err_h = std::max(max_err_h, std::abs(half(1) - static_cast<f32>(h_sum.real())));
            max_err_dx = std::max(max_err_dx, std::abs(half(0) - static_cast<f32>(dx_sum.real())));
            max_h = std::max(max_h, static_cast<f32>(std::abs(h_sum.real())));
            const f32 lap_gpu = pbr_test::read_rgba16f(*rb_lap, kN, px, py)[0];
            max_err_lap = std::max(max_err_lap, std::abs(lap_gpu - static_cast<f32>(lap_sum.real())));
            max_lap = std::max(max_lap, static_cast<f32>(std::abs(lap_sum.real())));
        }
        INFO("max |h| " << max_h << " err h " << max_err_h << " err Dx " << max_err_dx << " max |lap| " << max_lap
                        << " err lap " << max_err_lap);
        CHECK(max_h > 0.05f);
        CHECK(max_err_h < 3e-3f);
        CHECK(max_err_dx < 3e-3f);
        CHECK(max_lap > 0.05f);
        CHECK(max_err_lap < 3e-3f + 0.01f * max_lap);
    }
    REQUIRE(dev->validation_error_count() == 0u);
}

TEST_CASE("Switching Gerstner -> FFT keeps the water PSO and loops every 240 s", "[pbr][water][fft][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 12.0f, 0.0f), Vec3(0.0f, 0.0f, -40.0f), rig.width, rig.height, rz);
    render::PbrWaterData w{.time_seconds = 3.0f, .wave_height_m = 1.2f, .wave_length_m = 10.0f,
                           .reflection_mode = render::WaterReflectionMode::Ibl};
    rig.pbr.set_water(w);
    const auto gerstner = rig.render(cam, water_test::sun_light());
    const auto pso = rig.pbr.water_pipeline();
    w.wave_mode = render::WaterWaveMode::Fft;
    rig.pbr.set_water(w);
    const auto fft = rig.render(cam, water_test::sun_light());
    CHECK(rig.pbr.water_pipeline() == pso);
    CHECK(rig.pbr.last_water_patch_count() > 0u);
    w.time_seconds += render::water::kRepeatSeconds;
    rig.pbr.set_water(w);
    const auto looped = rig.render(cam, water_test::sun_light());
    w.time_seconds += 1.5f;
    rig.pbr.set_water(w);
    const auto later = rig.render(cam, water_test::sun_light());
    w.wave_seed = 9u; // rebuilds h0 in place
    rig.pbr.set_water(w);
    const auto reseeded = rig.render(cam, water_test::sun_light());
    CHECK(fft.hdr != gerstner.hdr);
    CHECK(looped.hdr == fft.hdr);
    CHECK(later.hdr != fft.hdr);
    CHECK(reseeded.hdr != later.hdr);
    CHECK(rig.pbr.water_pipeline() == pso);
    REQUIRE(rig.device->validation_error_count() == 0u);
}
