#pragma once

// Item 205 (Phase D1-c): forensic GPU passes, composited onto `final_ldr` after `tonemap_agx`
// (after TAA: nothing reaches the TAA history, so no ghosting) with the unjittered camera.
//   forensic_scan_mask       scannable meshes -> R16_FLOAT object-ID mask (+id visible, -id behind
//                            the scene depth) with an own D32 depth (nearest scannable wins)
//   forensic_scan_composite  compute: outline where a neighbour within outline_px has another ID
//                            (dashed X-ray behind geometry), expanding scan wave ring and the fill
//                            tint of targets the wave has passed
//   forensic_holo_depth      hologram meshes depth only (fragments behind the scene discarded)
//   forensic_holo            same meshes, depth GreaterOrEqual against the pre-pass (reversed Z:
//                            = the nearest surface), additive Fresnel + scanlines + flicker:
//                            only the nearest hologram surface adds (no stacked over-brightening)
//   forensic_overlay         screen-space quads: trajectory segments (dashed when occluded),
//                            label panels, leader lines and MSDF glyphs (asset::MsdfAtlas)
// A frame with nothing to draw registers no pass and no resource.

#include "yunreal/asset/msdf_font.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace yr::forensics {

/// One drawable mesh range (asset::Vertex layout, u32 indices).
struct ForensicMesh {
    rhi::BufferHandle vertex_buffer{};
    rhi::BufferHandle index_buffer{};
    u32 first_index = 0;
    u32 index_count = 0;
    std::array<f32, 16> model{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct ScanTarget {
    ForensicMesh mesh;
    u32 id = 1; ///< 1..255, index into ScanFrame::styles
};

struct ScanStyle {
    std::array<f32, 3> color{0.3f, 0.9f, 1.0f};
    f32 revealed = 0.0f; ///< 0..1 fill strength (the wave reached the target)
};

struct ScanFrame {
    std::vector<ScanTarget> targets;
    std::array<ScanStyle, 256> styles{};
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    f32 wave_radius_m = 0.0f; ///< current ring radius (< 0 = no wave)
    f32 wave_width_m = 1.2f;
    f32 range_m = 30.0f;
    f32 outline_px = 2.0f;
    bool xray = true;
    bool jittered_mask = false; ///< comparison: mask rasterised with the TAA-jittered camera
    f32 time_s = 0.0f;
};

struct HologramDraw {
    ForensicMesh mesh;
    std::array<f32, 3> color{0.3f, 0.85f, 1.0f};
    f32 intensity = 1.0f;
    f32 fresnel_power = 2.5f;
    f32 scanline_density = 140.0f; ///< lines per metre (world Y)
    f32 flicker = 0.1f;
};

struct OverlayLine {
    std::vector<std::array<f32, 3>> points; ///< world polyline
    std::array<f32, 4> color{1.0f, 0.4f, 0.25f, 1.0f};
    f32 width_px = 2.5f;
};

struct OverlayLabel {
    std::array<f32, 3> anchor{0.0f, 0.0f, 0.0f}; ///< world point the leader line ends at
    std::string text;
    std::string detail;
    std::array<f32, 4> color{0.35f, 0.9f, 1.0f, 1.0f};
};

struct ForensicFrame {
    render::PbrCameraData camera;
    ScanFrame scan;
    bool scan_active = false;
    std::vector<HologramDraw> holograms;
    bool holo_prepass = true;  ///< comparison: false = plain additive (stacked surfaces add)
    std::vector<OverlayLine> lines;
    std::vector<OverlayLabel> labels;
    f32 label_px = 18.0f;
    f32 time_s = 0.0f;
};

struct ForensicPassStats {
    bool scan = false;
    u32 scan_targets = 0;
    u32 holograms = 0;
    u32 line_segments = 0;
    u32 glyphs = 0;
    u32 overlay_quads = 0;
};

class ForensicRenderer {
public:
    ForensicRenderer();
    ~ForensicRenderer();
    ForensicRenderer(const ForensicRenderer&) = delete;
    ForensicRenderer& operator=(const ForensicRenderer&) = delete;

    /// Compiles shaders/forensics/*.slang, creates the pipelines and uploads `atlas` (labels).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const asset::MsdfAtlas& atlas);
    [[nodiscard]] bool initialized() const noexcept;
    /// Adds this frame's passes after every pass already declared (call after the PostFX
    /// registration). Nothing to draw = nothing registered.
    [[nodiscard]] Result<ForensicPassStats> register_with_rdg(render::RenderGraph& graph, const ForensicFrame& frame);
    void destroy(rhi::IRhiDevice& device);

    /// Camera matrices without the TAA sub-pixel jitter (stable output after TAA).
    [[nodiscard]] static Mat4 unjittered_view_proj(const render::PbrCameraData& camera) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::forensics
