#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::postfx_detail {

namespace {

struct alignas(16) AutoExposureConstants {
    u32 width = 1;
    u32 height = 1;
    f32 min_log_lum = -4.0f;
    f32 log_lum_range = 12.0f;
    f32 delta_seconds = 0.0f;
    f32 speed_up = 3.0f;
    f32 speed_down = 1.5f;
    u32 has_history = 0;
};
static_assert(sizeof(AutoExposureConstants) == 32);

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

} // namespace

Result<void> run_auto_exposure_pass(rhi::IRhiDevice& device,
                                    rhi::IRhiCommandList& cmd_list,
                                    PostFxState& impl,
                                    const PostFxSettings& settings,
                                    rhi::TextureHandle src_hdr) {
    const f32 min_ev = std::clamp(finite_or(settings.min_ev, -4.0f), -20.0f, 20.0f);
    const f32 max_ev = std::clamp(finite_or(settings.max_ev, 8.0f), min_ev + 0.5f, 24.0f);
    // First frame (or a time jump backwards) snaps to the target; large hitches adapt at most 0.25s.
    const f32 dt = std::clamp(settings.time_seconds - impl.ae_last_time, 0.0f, 0.25f);

    const AutoExposureConstants constants{
        .width = impl.width,
        .height = impl.height,
        .min_log_lum = min_ev,
        .log_lum_range = max_ev - min_ev,
        .delta_seconds = dt,
        .speed_up = std::max(finite_or(settings.adaptation_speed_up, 3.0f), 0.0f),
        .speed_down = std::max(finite_or(settings.adaptation_speed_down, 1.5f), 0.0f),
        .has_history = impl.ae_has_history ? 1u : 0u,
    };
    auto ubo = upload_ubo_struct(device, impl, constants);
    if (!ubo) {
        return std::unexpected(ubo.error());
    }

    cmd_list.set_compute_pipeline(impl.ae_histogram_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_texture(0, 1, src_hdr);
    cmd_list.set_storage_buffer(0, 2, impl.ae_histogram);
    cmd_list.dispatch(div_ceil(impl.width, 16u), div_ceil(impl.height, 16u), 1u, "PostFx_AeHistogram");

    cmd_list.set_compute_pipeline(impl.ae_average_pipe);
    cmd_list.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset_bytes, PostFxState::kUboSlotStride);
    cmd_list.set_storage_buffer(0, 2, impl.ae_histogram);
    cmd_list.set_storage_texture(0, 3, impl.ae_exposure);
    cmd_list.dispatch(1u, 1u, 1u, "PostFx_AeAdapt");

    impl.ae_has_history = true;
    impl.ae_last_time = settings.time_seconds;
    return {};
}

} // namespace yr::render::postfx_detail
