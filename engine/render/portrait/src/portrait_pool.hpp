#pragma once

#include "portrait_bake.hpp"
#include "portrait_mesh.hpp"
#include "portrait_optics.hpp"

#include "yunreal/render/portrait/portrait_renderer.hpp"

namespace yr::render::portrait {

inline constexpr u32 kLightMap = 1024;  ///< UV light maps
inline constexpr u32 kScatterMap = 512; ///< bounce, wide scattering, outgoing light
inline constexpr u32 kBloomLevels = 5;
inline constexpr u32 kLightLayers = 3;  ///< visibility, transmission, 0.5 mm scattering

/// Square UV-space map, cleared: the history maps are read before they are first written.
[[nodiscard]] rhi::TextureHandle uv_map(PortraitGpu& gpu, std::string_view name, u32 size, rhi::Format format, u32 layers = 1, bool target = false);
[[nodiscard]] std::vector<PortraitMemory> memory_by_size(const PortraitGpu& gpu);

/// Everything persons share. Public members are the targets the passes of one picture write.
class PortraitPoolImpl final : public PortraitPool {
public:
    PortraitPoolImpl(rhi::IRhiDevice& device, const PortraitPoolDesc& pool_desc, PortraitPackage pool_package);
    [[nodiscard]] Result<void> initialize();

    [[nodiscard]] rhi::TextureHandle output() const noexcept override { return result; }
    [[nodiscard]] u64 memory_bytes() const noexcept override { return gpu.memory_bytes(); }
    [[nodiscard]] std::vector<PortraitMemory> memory() const override { return memory_by_size(gpu); }

    /// Topology buffers, from the first person's mesh: they are the same for all.
    void share_mesh(const PortraitMesh& mesh);
    /// Targets, work buffers and lobe tables of the strand renderer, sized for this person at least.
    void share_hair(u32 vertices, u32 strands, u32 points, u32 segments);
    /// True when `person` also recorded the last frame, so the work buffers and histories still hold its data.
    [[nodiscard]] bool claim(const void* person) noexcept { return std::exchange(owner_, person) == person; }
    void forget(const void* person) noexcept {
        if (owner_ == person) owner_ = nullptr;
    }

    PortraitGpu gpu;
    PortraitPoolDesc desc;
    PortraitPackage package;
    SkinCells cells;

    // Topology
    rhi::BufferHandle triangles, proxy, eye_indices;
    std::array<rhi::TextureHandle, 3> seams{}; ///< 1024, 512, 256

    // UV space
    rhi::TextureHandle atlas, position_map, normal_map, irradiance, blur_scratch, bridge;
    /// Swapped with a person's maps: the pass reads the old one and writes this one, which then becomes the person's.
    rhi::TextureHandle spare_light, spare_bounce;

    // Screen
    rhi::TextureHandle scene, motion, depth, visibility, focused, result;
    std::array<rhi::TextureHandle, 2> history{}, focus_tiles{}, hair_history{};
    std::array<rhi::TextureHandle, kBloomLevels> bloom_down{}, bloom_up{};
    rhi::BufferHandle hair_counters, hair_arguments;
    u32 hair_tiles = 0;

private:
    /// Storage buffer `name` of the table (and `name`_rw) with at least `bytes`.
    void grow(std::string_view name, u64 bytes);
    rhi::TextureHandle screen(std::string_view name, u32 width, u32 height, rhi::Format format, bool target);
    void create_tables();
    void create_targets();

    std::map<std::string, u64, std::less<>> sizes_;
    const void* owner_ = nullptr;
};

} // namespace yr::render::portrait
