#pragma once

#include "pbr_internal.hpp"
#include "yunreal/asset/shader_compiler.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render::pbr_detail {

[[nodiscard]] Result<std::filesystem::path> resolve_pbr_shader_dir();

[[nodiscard]] Result<rhi::ShaderHandle> compile_pbr_shader(rhi::IRhiDevice& device,
                                                           asset::IShaderCompiler& compiler,
                                                           const std::filesystem::path& shader_dir,
                                                           std::string_view file_name,
                                                           std::string_view entry_point,
                                                           rhi::ShaderStage stage,
                                                           std::string_view debug_name,
                                                           bool reversed_z = false,
                                                           std::vector<std::string> extra_defines = {});

[[nodiscard]] Mat4 mat4_from_array(const std::array<f32, 16>& arr) noexcept;
[[nodiscard]] std::array<f32, 16> array_from_mat4(const Mat4& mat) noexcept;
[[nodiscard]] std::array<f32, 16> compute_normal_matrix(const std::array<f32, 16>& model_arr) noexcept;
[[nodiscard]] u32 compute_mip_levels(u32 size) noexcept;

void compute_csm_cascades(const PbrCameraData& camera,
                          const PbrLightData& lights,
                          u32 shadow_resolution,
                          CsmCascadeData& out_csm) noexcept;

[[nodiscard]] u32 parse_ibl_preset_id(std::string_view preset) noexcept;

} // namespace yr::render::pbr_detail
