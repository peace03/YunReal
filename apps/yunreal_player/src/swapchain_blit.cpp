#include "swapchain_blit.hpp"

#include "player_options.hpp"
#include "yunreal/asset/shader_compiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace yr::player {

namespace {

constexpr const char* kBlitShaderSource = R"(
struct VsOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

[shader("vertex")]
VsOut vs_main(uint vid : SV_VertexID) {
    float2 pos = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    VsOut o;
    o.pos = float4(pos, 0.0, 1.0);
    o.uv = float2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);
    return o;
}

[[vk::binding(0, 0)]] Texture2D<float4> g_src;
[[vk::binding(1, 0)]] SamplerState g_sampler;

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target0 {
    return g_src.Sample(g_sampler, i.uv);
}

// Color-vision filter: the source holds sRGB-encoded values (UNORM storage).
[[vk::binding(2, 0)]]
cbuffer FilterConstants {
    float4 row0;
    float4 row1;
    float4 row2;
};

float3 srgb_to_linear(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

float3 linear_to_srgb(float3 c) {
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

[shader("fragment")]
float4 fs_filter(VsOut i) : SV_Target0 {
    float4 src = g_src.Sample(g_sampler, i.uv);
    float3 lin = srgb_to_linear(saturate(src.rgb));
    float3 o = float3(dot(row0.xyz, lin), dot(row1.xyz, lin), dot(row2.xyz, lin));
    return float4(linear_to_srgb(saturate(o)), src.a);
}
)";

constexpr ColorMatrix kIdentity = {1, 0, 0, 0, 1, 0, 0, 0, 1};

// Machado, Oliveira & Fernandes 2009, severity 1.0 (linear RGB, row-major).
constexpr ColorMatrix kProtanopia = {0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f,
                                     -0.003882f, -0.048116f, 1.051998f};
constexpr ColorMatrix kDeuteranopia = {0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f,
                                       -0.011820f, 0.042940f, 0.968881f};
constexpr ColorMatrix kTritanopia = {1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f,
                                     0.004733f, 0.691367f, 0.303900f};
// Daltonize error shift: red/green loss is moved into green and blue; blue loss into red/green.
// ponytail: fixed textbook shift matrices; per-user tuning would need a calibration UI.
constexpr ColorMatrix kShiftRedGreen = {0, 0, 0, 0.7f, 1, 0, 0.7f, 0, 1};
constexpr ColorMatrix kShiftBlue = {1, 0, 0.7f, 0, 1, 0.7f, 0, 0, 0};

[[nodiscard]] ColorMatrix mul(const ColorMatrix& a, const ColorMatrix& b) noexcept {
    ColorMatrix o{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k) o[r * 3 + c] += a[r * 3 + k] * b[k * 3 + c];
    return o;
}

[[nodiscard]] f32 srgb_to_linear(f32 c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] f32 linear_to_srgb(f32 c) noexcept {
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
};

} // namespace

ColorMatrix color_filter_matrix(ColorFilter filter, ColorFilterMode mode, f32 strength) noexcept {
    if (filter == ColorFilter::Off || !std::isfinite(strength)) {
        return kIdentity;
    }
    const ColorMatrix& sim = filter == ColorFilter::Protanopia     ? kProtanopia
                             : filter == ColorFilter::Deuteranopia ? kDeuteranopia
                                                                   : kTritanopia;
    ColorMatrix m = sim;
    if (mode == ColorFilterMode::Correct) {
        ColorMatrix err{}; // I - S
        for (int i = 0; i < 9; ++i) err[i] = kIdentity[i] - sim[i];
        const ColorMatrix shifted = mul(filter == ColorFilter::Tritanopia ? kShiftBlue : kShiftRedGreen, err);
        for (int i = 0; i < 9; ++i) m[i] = kIdentity[i] + shifted[i];
    }
    const f32 t = std::clamp(strength, 0.0f, 1.0f);
    for (int i = 0; i < 9; ++i) m[i] = kIdentity[i] + (m[i] - kIdentity[i]) * t;
    return m;
}

std::array<u8, 3> apply_color_filter(const ColorMatrix& m, std::array<u8, 3> srgb) noexcept {
    const f32 lin[3] = {srgb_to_linear(srgb[0] / 255.0f), srgb_to_linear(srgb[1] / 255.0f),
                        srgb_to_linear(srgb[2] / 255.0f)};
    std::array<u8, 3> out{};
    for (int r = 0; r < 3; ++r) {
        const f32 v = std::clamp(m[r * 3] * lin[0] + m[r * 3 + 1] * lin[1] + m[r * 3 + 2] * lin[2], 0.0f, 1.0f);
        out[r] = static_cast<u8>(std::lround(linear_to_srgb(v) * 255.0f));
    }
    return out;
}

Result<void> SwapchainBlitter::initialize(rhi::IRhiDevice& device, rhi::Format target_format) {
    destroy(device);
    format_ = target_format != rhi::Format::Unknown        ? target_format
              : device.swapchain_format() != rhi::Format::Unknown ? device.swapchain_format()
                                                                  : rhi::Format::BGRA8_UNORM;

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    TempFileGuard temp_shader{
        std::filesystem::temp_directory_path() /
        ("yr_player_blit_" + std::to_string(stamp) + ".slang")};
    {
        std::ofstream ofs(temp_shader.path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!ofs.is_open()) {
            return make_error(ErrorCode::IoError, "Failed to write temporary swapchain blit shader.");
        }
        ofs << kBlitShaderSource;
        if (!ofs.good()) {
            return make_error(ErrorCode::IoError, "Failed while writing swapchain blit shader.");
        }
    }

    const std::string shader_utf8 = path_to_utf8(temp_shader.path);
    auto vs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "vs_main",
        .target = asset::ShaderTarget::SpirV,
        .use_cache = false, // unique temp file name: an entry could never be hit again
    });
    if (!vs_comp) {
        return std::unexpected(vs_comp.error());
    }
    auto fs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
        .use_cache = false, // unique temp file name: an entry could never be hit again
    });
    if (!fs_comp) {
        return std::unexpected(fs_comp.error());
    }
    auto filter_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "fs_filter",
        .target = asset::ShaderTarget::SpirV,
        .use_cache = false, // unique temp file name: an entry could never be hit again
    });
    if (!filter_comp) {
        return std::unexpected(filter_comp.error());
    }

    auto fail = [&](const Error& err) -> Result<void> {
        destroy(device);
        return std::unexpected(err);
    };

    auto vs = device.create_shader({
        .stage = rhi::ShaderStage::Vertex,
        .spirv = std::move(vs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "player_blit_vs",
    });
    if (!vs) return fail(vs.error());
    vs_ = *vs;

    auto fs = device.create_shader({
        .stage = rhi::ShaderStage::Fragment,
        .spirv = std::move(fs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "player_blit_fs",
    });
    if (!fs) return fail(fs.error());
    fs_ = *fs;

    auto fs_filter = device.create_shader({
        .stage = rhi::ShaderStage::Fragment,
        .spirv = std::move(filter_comp->bytecode),
        .entry_point = "main",
        .debug_name = "player_color_filter_fs",
    });
    if (!fs_filter) return fail(fs_filter.error());
    fs_filter_ = *fs_filter;

    auto sampler = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Nearest,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "player_blit_sampler",
    });
    if (!sampler) return fail(sampler.error());
    sampler_ = *sampler;

    auto pso = device.create_graphics_pipeline({
        .vertex_shader = vs_,
        .fragment_shader = fs_,
        .bindings =
            {
                {.set = 0, .binding = 0, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 1, .is_texture = false, .kind = rhi::BindingKind::Sampler},
            },
        .color_formats = {format_},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "player_swapchain_blit_pso",
    });
    if (!pso) return fail(pso.error());
    pso_ = *pso;

    auto filter_pso = device.create_graphics_pipeline({
        .vertex_shader = vs_,
        .fragment_shader = fs_filter_,
        .bindings =
            {
                {.set = 0, .binding = 0, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 1, .is_texture = false, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 2, .is_texture = false, .kind = rhi::BindingKind::ConstantBuffer},
            },
        .color_formats = {format_},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "player_color_filter_pso",
    });
    if (!filter_pso) return fail(filter_pso.error());
    filter_pso_ = *filter_pso;

    auto ubo = device.create_buffer({
        .size_bytes = 48u,
        .uniform_buffer = true,
        .debug_name = "player_color_filter_ubo",
    });
    if (!ubo) return fail(ubo.error());
    filter_ubo_ = *ubo;
    ubo_dirty_ = true;
    return {};
}

void SwapchainBlitter::set_color_filter(const std::optional<ColorMatrix>& matrix) {
    ubo_dirty_ = ubo_dirty_ || matrix != filter_;
    filter_ = matrix;
}

void SwapchainBlitter::release_target(rhi::IRhiDevice& device) {
    if (target_.is_valid()) {
        device.wait_idle(); // in-flight frames may still sample it
        device.destroy_texture(target_);
        target_ = {};
    }
    target_w_ = 0;
    target_h_ = 0;
}

Result<rhi::TextureHandle> SwapchainBlitter::frame_target(rhi::IRhiDevice& device,
                                                          rhi::TextureHandle backbuffer,
                                                          u32 width,
                                                          u32 height,
                                                          bool intermediate) {
    if ((!filter_ || !filter_pso_.is_valid()) && !intermediate) {
        release_target(device); // filter off costs nothing, not even memory
        return backbuffer;
    }
    if (!target_.is_valid() || target_w_ != width || target_h_ != height) {
        release_target(device);
        auto tex = device.create_texture({
            .width = width,
            .height = height,
            .format = format_,
            .render_target = true,
            .debug_name = "player_color_filter_src",
        });
        if (!tex) {
            return std::unexpected(tex.error());
        }
        target_ = *tex;
        target_w_ = width;
        target_h_ = height;
    }
    return target_;
}

Result<void> SwapchainBlitter::resolve(rhi::IRhiDevice& device, rhi::TextureHandle backbuffer, u32 width, u32 height) {
    if (!target_.is_valid()) {
        return {};
    }
    if (!filter_ || !filter_pso_.is_valid()) {
        return blit(device, target_, backbuffer, width, height);
    }
    if (ubo_dirty_) {
        std::array<f32, 12> rows{};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) rows[r * 4 + c] = (*filter_)[r * 3 + c];
        std::array<u8, sizeof(rows)> bytes{};
        std::memcpy(bytes.data(), rows.data(), sizeof(rows));
        if (auto r = device.upload_buffer(filter_ubo_, bytes); !r) {
            return r;
        }
        ubo_dirty_ = false;
    }
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = **cmd_res;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {backbuffer},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "player_color_filter",
    });
    cmd.set_pipeline(filter_pso_);
    cmd.set_texture(0, 0, target_);
    cmd.set_sampler(0, 1, sampler_);
    cmd.set_uniform_buffer(0, 2, filter_ubo_);
    cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
    cmd.end();
    return device.submit(cmd);
}

void SwapchainBlitter::destroy(rhi::IRhiDevice& device) {
    release_target(device);
    if (filter_ubo_.is_valid()) {
        device.destroy_buffer(filter_ubo_);
        filter_ubo_ = {};
    }
    if (filter_pso_.is_valid()) {
        device.destroy_pipeline(filter_pso_);
        filter_pso_ = {};
    }
    if (fs_filter_.is_valid()) {
        device.destroy_shader(fs_filter_);
        fs_filter_ = {};
    }
    if (pso_.is_valid()) {
        device.destroy_pipeline(pso_);
        pso_ = {};
    }
    if (sampler_.is_valid()) {
        device.destroy_sampler(sampler_);
        sampler_ = {};
    }
    if (fs_.is_valid()) {
        device.destroy_shader(fs_);
        fs_ = {};
    }
    if (vs_.is_valid()) {
        device.destroy_shader(vs_);
        vs_ = {};
    }
}

Result<void> SwapchainBlitter::blit(rhi::IRhiDevice& device,
                                    rhi::TextureHandle src_texture,
                                    rhi::TextureHandle target,
                                    u32 width,
                                    u32 height) const {
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = **cmd_res;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {target},
        .clear_colors = {{.rgba = {0.04f, 0.05f, 0.07f, 1.0f}, .should_clear = true}},
        .width = width,
        .height = height,
        .debug_name = "player_swapchain_blit",
    });
    if (src_texture.is_valid() && pso_.is_valid() && sampler_.is_valid()) {
        cmd.set_pipeline(pso_);
        cmd.set_texture(0, 0, src_texture);
        cmd.set_sampler(0, 1, sampler_);
        cmd.draw({.vertex_count = 3});
    }
    cmd.end_render_pass();
    cmd.end();
    return device.submit(cmd);
}

} // namespace yr::player
