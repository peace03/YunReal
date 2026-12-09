#pragma once

// Render-free shape comparison of a mesh against a reference image: the mesh silhouette is
// rasterized on the CPU in an orthographic view, aligned isotropically (one scale + offset) to the
// reference's foreground mask, and compared by IoU, contour chamfer distance, aspect ratio and
// per-slice widths with scale / offset hints.

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_lint.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

/// front: seen from +Z (right = +X, up = +Y); side: seen from +X (right = -Z, up = +Y);
/// top: seen from +Y (right = +X, up = -Z).
enum class ShapeView : u8 { front, side, top };
/// alpha: foreground = alpha >= 128; corner_color: foreground = differs from the four corners'
/// mean color by more than the tolerance in some channel.
enum class BackgroundMode : u8 { alpha, corner_color };

[[nodiscard]] Result<ShapeView> parse_shape_view(std::string_view name);
[[nodiscard]] Result<BackgroundMode> parse_background_mode(std::string_view name);

/// Row-major, top row first, 1 = inside.
struct SilhouetteMask {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels;
};

/// Foreground of a reference image.
[[nodiscard]] Result<SilhouetteMask> reference_mask(const ImageRgba8& image, BackgroundMode mode,
                                                    u8 tolerance = 32);

/// Silhouette of `parts` fitted (aspect kept) into width x height with `margin` pixels around it.
[[nodiscard]] Result<SilhouetteMask> render_silhouette(std::span<const PartMesh> parts, ShapeView view,
                                                       u32 width, u32 height, u32 margin);

struct ShapeDiffOptions {
    ShapeView view = ShapeView::front;
    /// Horizontal slices compared top to bottom.
    u32 slices = 8;
    /// Longer side of the working frame (the reference is box-downsampled to it when larger).
    u32 resolution = 256;
    /// A slice whose width differs by more than this is too wide / too narrow (percent).
    f64 slice_tolerance_pct = 10.0;
};

/// One horizontal band; y fractions run from the top (0) to the bottom (1) of both silhouettes.
struct ShapeSlice {
    u32 index = 0;
    f64 y_top = 0.0;
    f64 y_bottom = 0.0;
    f64 ref_width_px = 0.0;  ///< mean foreground pixels per row
    f64 mesh_width_px = 0.0;
    f64 width_err_pct = 0.0; ///< (mesh - ref) / ref; +-100 when one side is empty
    f64 scale_x_hint = 1.0;  ///< multiply the mesh's width in this band by this
    f64 offset_x_m = 0.0;    ///< move the mesh's band right by this (meters, view right axis)
    std::string status;      ///< ok | too_wide | too_narrow | missing | extra | empty
};

struct ShapeAlignment {
    std::string mode;       ///< fit_height | fit_width_bottom | fit_width_top | fit_width_center
    f64 px_per_m = 0.0;     ///< working-frame pixels per mesh meter
    f64 offset_x_px = 0.0;  ///< working-frame position of the mesh's left bound
    f64 offset_y_px = 0.0;  ///< working-frame position of the mesh's top bound
};

struct ShapeDiffReport {
    std::string view;
    f64 silhouette_iou = 0.0;
    f64 contour_chamfer_px = 0.0;
    f64 aspect_ratio_err_pct = 0.0;
    f64 mesh_aspect = 0.0; ///< width / height of the projected mesh
    f64 ref_aspect = 0.0;  ///< width / height of the reference foreground bounds
    /// Mean scale_x_hint of the measured slices when they agree (a whole-mesh stretch), else 1.
    f64 global_scale_x_hint = 1.0;
    std::vector<ShapeSlice> slice_errors;
    ShapeAlignment align;
    u32 work_width = 0;
    u32 work_height = 0;
    f64 diff_ms = 0.0;
};

struct ShapeDiffResult {
    ShapeDiffReport report;
    SilhouetteMask mesh_mask;      ///< aligned, working frame
    SilhouetteMask reference_mask; ///< working frame
};

/// Fails on empty geometry, an empty reference foreground or invalid options.
[[nodiscard]] Result<ShapeDiffResult> diff_shape(std::span<const PartMesh> parts,
                                                 const SilhouetteMask& reference,
                                                 const ShapeDiffOptions& options = {});

/// Four colors: match (green), mesh only (red), reference only (blue), background (dark).
[[nodiscard]] ImageRgba8 shape_diff_overlay(const ShapeDiffResult& result);

} // namespace yr::asset
