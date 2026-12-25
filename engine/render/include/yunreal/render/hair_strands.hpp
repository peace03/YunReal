#pragma once

// Phase J-1 strand hair: draws grooms of 10^4 .. 10^5 fibres that are rigid to one moving frame (the head).
// Two compute passes light the control points (fibre scattering, voxel self-shadowing), then one graphics
// pass composites the strands onto hdr_lit before TAA and writes their depth and motion. Nothing is created,
// compiled or recorded until the first groom is added and drawn. Shaders: shaders/hair.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::render {

/// CPU data of one groom (bind space). Strand order must be random: a prefix is an even thinning.
struct HairStrandsMesh {
    u32 points = 0;                 ///< per strand, root first
    std::span<const Vec3> positions; ///< strands * points
    std::vector<std::array<f32, 4>> strands; ///< rgb thick-layer reflectance, width scale (0 .. 2)
    f32 diameter_m = 75e-6f;
    f32 tip_taper = 0.35f;
    f32 roughness = 0.32f;
    f32 specular = 1.0f;
    f32 tip_lighten = 0.0f;
    // Voxels: fibre cross section per volume (1/m; >= solid = body) and mean open direction + visibility.
    Vec3 volume_origin{0.0f};
    f32 volume_cell_m = 0.005f;
    UVec3 volume_size{0};
    std::span<const f32> density;
    std::span<const Vec4> visibility;
    f32 solid = 1.0e5f;
};

/// Sun shadow maps of the frame, as deferred lighting used them.
struct HairSunShadow {
    CsmCascadeData csm{.cascade_count = 0};
    f32 texel = 1.0f / 1024.0f;
    f32 prefilter_max_mip = 0.0f;
    IblResources ibl;
};

struct HairDraw {
    u32 groom = 0;
    Mat4 head{1.0f};      ///< bind space -> world
    Mat4 prev_head{1.0f};
};

struct HairStrandsStats {
    u32 grooms = 0;
    u32 strands = 0;        ///< drawn last frame
    u32 strands_total = 0;  ///< of the drawn grooms
    u32 points = 0;         ///< shaded last frame
    u32 triangles = 0;      ///< accumulation draw
    u64 gpu_bytes = 0;      ///< groom buffers (without the transient targets)
};

class HairStrands {
public:
    HairStrands();
    ~HairStrands();
    HairStrands(const HairStrands&) = delete;
    HairStrands& operator=(const HairStrands&) = delete;
    HairStrands(HairStrands&&) noexcept;
    HairStrands& operator=(HairStrands&&) noexcept;

    /// Compiles the pipelines on the first call. The mesh data is uploaded, not kept.
    [[nodiscard]] Result<u32> add_groom(rhi::IRhiDevice& device, const HairStrandsMesh& mesh);
    void remove_groom(rhi::IRhiDevice& device, u32 groom);

    /// Adds "hair_lighting" + "hair_strands" for `draws` (none = nothing). `shadow` is read while recording.
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, const PbrLightData& lights,
                                                 std::span<const HairDraw> draws, std::function<HairSunShadow()> shadow);
    [[nodiscard]] HairStrandsStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
