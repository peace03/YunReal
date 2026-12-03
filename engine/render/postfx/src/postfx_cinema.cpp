#include "postfx_internal.hpp"

namespace yr::render::postfx_detail {

rhi::TextureHandle hdr_chain_source(const PostFxState& state,
                                    const PostFxSettings& settings,
                                    const PostFxInputs& inputs,
                                    u32 upto) noexcept {
    if (upto >= 2u && settings.volume.motion_blur_enabled && state.cine.mb_has_output) {
        return state.cine.mb_out;
    }
    if (upto >= 1u && settings.volume.dof_enabled && state.cine.dof_has_output) {
        return state.cine.dof_out;
    }
    const bool use_taa = settings.volume.taa_enabled && state.taa_has_history &&
                         state.taa_history[state.taa_last_output_index].is_valid();
    return use_taa ? state.taa_history[state.taa_last_output_index] : inputs.hdr_lit;
}

Result<void> compile_cinema_pipelines(rhi::IRhiDevice&, asset::IShaderCompiler&, PostFxState&) {
    return {};
}

void destroy_cinema_pipelines(rhi::IRhiDevice&, PostFxState&) {}

Result<void> create_cinema_targets(rhi::IRhiDevice&, CinemaTargets&, u32, u32) {
    return {};
}

void destroy_cinema_targets(rhi::IRhiDevice&, CinemaTargets& targets) {
    targets.dof_has_output = false;
    targets.mb_has_output = false;
}

Result<void> run_dof_pass(rhi::IRhiDevice&, rhi::IRhiCommandList&, PostFxState& state,
                          const PostFxSettings&, const PostFxInputs&) {
    state.cine.dof_has_output = false;
    return {};
}

Result<void> run_motion_blur_pass(rhi::IRhiDevice&, rhi::IRhiCommandList&, PostFxState& state,
                                  const PostFxSettings&, const PostFxInputs&) {
    state.cine.mb_has_output = false;
    return {};
}

} // namespace yr::render::postfx_detail
