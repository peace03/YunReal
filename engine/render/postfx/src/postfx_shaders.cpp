#include "postfx_internal.hpp"
#include "yunreal/core/source_path.hpp"

#include <filesystem>
#include <system_error>

namespace yr::render::postfx_detail {

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // namespace

std::string find_shader_path(std::string_view rel_path) {
    const std::filesystem::path rel_fs = path_from_utf8(rel_path);
    std::error_code ec;
    if (std::filesystem::is_regular_file(rel_fs, ec) && !ec) {
        return path_to_utf8(rel_fs.lexically_normal());
    }

    auto search_up = [&](std::filesystem::path cur, int max_levels) -> std::string {
        for (int i = 0; i < max_levels; ++i) {
            const auto candidate = cur / rel_fs;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                return path_to_utf8(candidate.lexically_normal());
            }
            if (cur.has_parent_path() && cur.parent_path() != cur) {
                cur = cur.parent_path();
            } else {
                break;
            }
        }
        return {};
    };

    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto found = search_up(cwd, 8); !found.empty()) {
            return found;
        }
    }

    const std::filesystem::path source_dir = yr::source_path(__FILE__).parent_path();
    if (auto found = search_up(source_dir, 8); !found.empty()) {
        return found;
    }

    return std::string(rel_path);
}

Result<void> compile_compute_pipeline(
    rhi::IRhiDevice& device,
    asset::IShaderCompiler& compiler,
    std::string_view rel_path,
    std::string_view entry_point,
    std::vector<rhi::ResourceBindingDesc> bindings,
    std::string_view debug_name,
    rhi::ShaderHandle& out_shader,
    rhi::ComputePipelineHandle& out_pipeline,
    bool reversed_z,
    std::vector<std::string> extra_defines) {
    if (reversed_z) extra_defines.emplace_back("YR_REVERSED_Z");
    const std::string full_path = find_shader_path(rel_path);
    asset::ShaderCompileDesc source{
        .source_path = full_path,
        .entry_point = std::string(entry_point),
        .target = asset::ShaderTarget::SpirV,
        .defines = std::move(extra_defines),
    };
    auto compiled = compiler.compile(source);
    if (!compiled) {
        return std::unexpected(compiled.error());
    }

    auto shader = device.create_shader({
        .stage = rhi::ShaderStage::Compute,
        .spirv = compiled->bytecode,
        .entry_point = "main",
        .debug_name = std::string(debug_name) + "_CS",
        .orthographic = asset::shader_variant(std::move(source), std::move(compiled->dependencies), "YR_ORTHOGRAPHIC"),
    });
    if (!shader) {
        return std::unexpected(shader.error());
    }

    auto pipe = device.create_compute_pipeline({
        .compute_shader = *shader,
        .bindings = std::move(bindings),
        .debug_name = std::string(debug_name),
    });
    if (!pipe) {
        device.destroy_shader(*shader);
        return std::unexpected(pipe.error());
    }

    out_shader = *shader;
    out_pipeline = *pipe;
    return {};
}

Result<void> compile_all_pipelines(rhi::IRhiDevice& device, PostFxState& impl) {
    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }
    auto& compiler = *compiler_res.value();

    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/sky_atmosphere.slang", "cs_sky_atmosphere",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureUav},
                B{.set = 0, .binding = 4, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 5, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 6, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 7, .kind = K::Sampler},
                B{.set = 0, .binding = 8, .is_texture = true, .kind = K::TextureSrv},
            },
            "PostFxSkyPipe", impl.sky_cs, impl.sky_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/volumetric_fog_inject.slang", "cs_froxel_inject",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .kind = K::Sampler},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureUav},
                B{.set = 0, .binding = 4, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 5, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 6, .kind = K::StorageBufferSrv},
            },
            "PostFxFogInjectPipe", impl.fog_inject_cs, impl.fog_inject_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/volumetric_fog_integrate.slang", "cs_froxel_integrate",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureUav},
            },
            "PostFxFogIntegratePipe", impl.fog_integrate_cs, impl.fog_integrate_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/volumetric_fog_apply.slang", "cs_froxel_apply",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 4, .kind = K::Sampler},
                B{.set = 0, .binding = 5, .is_texture = true, .kind = K::TextureUav},
            },
            "PostFxFogApplyPipe", impl.fog_apply_cs, impl.fog_apply_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/taa.slang", "cs_taa",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 4, .kind = K::Sampler},
                B{.set = 0, .binding = 5, .is_texture = true, .kind = K::TextureUav},
                B{.set = 0, .binding = 6, .is_texture = true, .kind = K::TextureSrv},
            },
            "PostFxTaaPipe", impl.taa_cs, impl.taa_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    const std::vector<B> bloom_down_bindings = {
        B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
        B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
        B{.set = 0, .binding = 2, .kind = K::Sampler},
        B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureUav},
    };
    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/bloom.slang", "cs_bloom_prefilter",
            bloom_down_bindings, "PostFxBloomPrefilterPipe",
            impl.bloom_prefilter_cs, impl.bloom_prefilter_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/bloom.slang", "cs_bloom_downsample",
            bloom_down_bindings, "PostFxBloomDownsamplePipe",
            impl.bloom_downsample_cs, impl.bloom_downsample_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/bloom.slang", "cs_bloom_upsample",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .kind = K::Sampler},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureUav},
                B{.set = 0, .binding = 4, .is_texture = true, .kind = K::TextureSrv},
            },
            "PostFxBloomUpsamplePipe", impl.bloom_upsample_cs, impl.bloom_upsample_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/auto_exposure.slang", "cs_ae_histogram",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
                B{.set = 0, .binding = 2, .kind = K::StorageBufferUav},
            },
            "PostFxAeHistogramPipe", impl.ae_histogram_cs, impl.ae_histogram_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    if (auto r = compile_compute_pipeline(
            device, compiler, "shaders/postfx/auto_exposure.slang", "cs_ae_average",
            {
                B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
                B{.set = 0, .binding = 2, .kind = K::StorageBufferUav},
                B{.set = 0, .binding = 3, .is_texture = true, .kind = K::TextureUav},
            },
            "PostFxAeAveragePipe", impl.ae_average_cs, impl.ae_average_pipe, impl.reversed_z);
        !r) {
        return r;
    }

    return compile_tonemap_pipeline(device, compiler, impl, false, impl.tonemap_cs, impl.tonemap_pipe);
}

Result<void> compile_tonemap_pipeline(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler, const PostFxState& state,
                                      bool lens_droplets, rhi::ShaderHandle& out_shader,
                                      rhi::ComputePipelineHandle& out_pipeline) {
    using B = rhi::ResourceBindingDesc;
    using K = rhi::BindingKind;
    std::vector<B> bindings = {
        B{.set = 0, .binding = 0, .kind = K::ConstantBuffer},
        B{.set = 0, .binding = 1, .is_texture = true, .kind = K::TextureSrv},
        B{.set = 0, .binding = 2, .is_texture = true, .kind = K::TextureSrv},
        B{.set = 0, .binding = 3, .kind = K::Sampler},
        B{.set = 0, .binding = 4, .is_texture = true, .kind = K::TextureUav},
        B{.set = 0, .binding = 5, .is_texture = true, .kind = K::TextureSrv},
        B{.set = 0, .binding = 6, .is_texture = true, .kind = K::TextureSrv},
        B{.set = 0, .binding = 7, .is_texture = true, .kind = K::TextureSrv},
    };
    if (lens_droplets) bindings.push_back(B{.set = 0, .binding = 8, .is_texture = true, .kind = K::TextureSrv});
    return compile_compute_pipeline(device, compiler, "shaders/postfx/tonemap_agx.slang", "cs_tonemap_agx",
                                    std::move(bindings), lens_droplets ? "PostFxTonemapLensPipe" : "PostFxTonemapAgxPipe",
                                    out_shader, out_pipeline, state.reversed_z,
                                    lens_droplets ? std::vector<std::string>{"YR_LENS_DROPLETS"} : std::vector<std::string>{});
}

} // namespace yr::render::postfx_detail
