#include "swapchain_blit.hpp"

#include "player_options.hpp"
#include "yunreal/asset/shader_compiler.hpp"

#include <chrono>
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
)";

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

Result<void> SwapchainBlitter::initialize(rhi::IRhiDevice& device) {
    destroy(device);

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
    });
    if (!vs_comp) {
        return std::unexpected(vs_comp.error());
    }
    auto fs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!fs_comp) {
        return std::unexpected(fs_comp.error());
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
        .color_formats = {device.swapchain_format() != rhi::Format::Unknown
                              ? device.swapchain_format()
                              : rhi::Format::BGRA8_UNORM},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "player_swapchain_blit_pso",
    });
    if (!pso) return fail(pso.error());
    pso_ = *pso;

    return {};
}

void SwapchainBlitter::destroy(rhi::IRhiDevice& device) {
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
                                    rhi::TextureHandle backbuffer,
                                    u32 width,
                                    u32 height) const {
    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        return std::unexpected(cmd_res.error());
    }
    auto& cmd = **cmd_res;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {backbuffer},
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
