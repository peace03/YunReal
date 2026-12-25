// ECR-U06 photo mode: render-size switching shared with AOV capture, the 4K screenshot path and
// the colour-grading LUT lookup.
#include "runtime_internal.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace yr::runtime {

namespace {

constexpr u32 kMinScreenshotExtent = 16u;
constexpr u32 kMaxScreenshotExtent = 8192u;
/// TAA history, AE and texture streaming settle within a few frames of a resize.
constexpr u32 kScreenshotWarmupFrames = 16u;
constexpr u32 kLutStripWidth = 1024u;
constexpr u32 kLutStripHeight = 32u;

} // namespace

Result<void> EngineRuntime::Impl::set_render_size(u32 width, u32 height) {
    if (config.width == width && config.height == height) {
        return {};
    }
    config.width = width;
    config.height = height;
    if (device && postfx_initialized) {
        device->wait_idle();
        return postfx_pipeline.resize(*device, width, height);
    }
    return {};
}

EngineRuntime::Impl::LiveSizeRestore::~LiveSizeRestore() {
    (void)self.set_render_size(width, height);
}

bool EngineRuntime::Impl::particles_frozen() const noexcept {
    if (capture_in_progress) {
        return true;
    }
#ifdef YR_RUNTIME_HAS_SCRIPT
    return script_engine && script_engine->time_scale() <= 0.0f;
#else
    return false;
#endif
}

rhi::TextureHandle EngineRuntime::Impl::resolve_color_lut(const ecs::PostProcessVolume& volume) {
    if (volume.lut_texture.empty() || volume.lut_intensity <= 0.0f || !device) {
        return {};
    }
    ColorLutCache& cache = color_lut_cache;
    if (cache.resolved && cache.lut_path == volume.lut_texture && cache.scene_dir == active_scene_dir) {
        return cache.handle; // no disk access while the path stays the same
    }
    cache = ColorLutCache{.lut_path = volume.lut_texture, .scene_dir = active_scene_dir, .resolved = true};
    const std::filesystem::path path = detail::resolve_scene_asset_path(active_scene_dir, volume.lut_texture);
    const rhi::TextureHandle lut = path.empty() ? rhi::TextureHandle{} : get_or_upload_texture(path, false);
    if (lut.is_valid()) {
        const auto extent = device->texture_extent(lut);
        if (extent.x == kLutStripWidth && extent.y == kLutStripHeight) {
            cache.handle = lut;
            return lut;
        }
    }
    log_warn("PostProcessVolume.lut_texture ignored (needs a 1024x32 strip of a 32^3 LUT): " +
             volume.lut_texture);
    return {};
}

Result<void> EngineRuntime::capture_screenshot(u32 width,
                                               u32 height,
                                               const std::filesystem::path& png_path,
                                               const CaptureOverlayFn& overlay) {
    if (!impl_ || !impl_->initialized || !impl_->device) {
        return make_error(ErrorCode::InvalidArgument,
                          "capture_screenshot() requires an initialized GPU runtime.");
    }
    if (width < kMinScreenshotExtent || height < kMinScreenshotExtent ||
        width > kMaxScreenshotExtent || height > kMaxScreenshotExtent) {
        return make_error(ErrorCode::InvalidArgument, "Screenshot extent must be 16..8192 per axis.");
    }
    if (png_path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Screenshot path cannot be empty.");
    }
    Impl& self = *impl_;
    const Impl::LiveSizeRestore restore{self, self.config.width, self.config.height};
    struct CaptureFlag {
        Impl& self;
        ~CaptureFlag() {
            self.capture_in_progress = false;
            self.has_prev_view_proj = false; // next live frame must not reproject from the capture
        }
    } capture_flag{self};
    self.capture_in_progress = true;
    self.has_prev_view_proj = false;
    if (auto r = self.set_render_size(width, height); !r) {
        return r;
    }
    for (u32 i = 0; i < kScreenshotWarmupFrames; ++i) {
        if (auto r = self.render_frame_internal({}, true); !r) {
            return std::unexpected(r.error());
        }
    }

    const rhi::TextureHandle target = self.resolve_aov_texture("lit");
    if (!target.is_valid()) {
        return make_error(ErrorCode::NotFound, "Screenshot target final_ldr is not available.");
    }
    if (overlay) {
        if (auto r = overlay(*self.device, target, width, height); !r) {
            return r;
        }
    } else if (auto r = draw_ui_layer(target, false, [] { return Result<void>{}; }); !r) { // Phase I-4 distortion.layer = all
        return r;
    }
    auto pixels = self.device->readback_texture(target);
    if (!pixels) {
        return std::unexpected(pixels.error());
    }
    if (pixels->size() != static_cast<usize>(width) * height * 4u) {
        return make_error(ErrorCode::RhiError, "Unexpected screenshot readback size.");
    }

    std::error_code ec;
    if (png_path.has_parent_path()) {
        std::filesystem::create_directories(png_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError, "Failed to create screenshot directory.", ec.message());
        }
    }
    return asset::write_png_rgba8(detail::path_to_utf8(png_path),
                                  {.width = width, .height = height, .pixels = std::move(*pixels)});
}

} // namespace yr::runtime
