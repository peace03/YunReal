#pragma once

#include "portrait_bake.hpp"
#include "portrait_hair.hpp"
#include "portrait_mesh.hpp"
#include "portrait_optics.hpp"

#include "yunreal/render/portrait/portrait_renderer.hpp"

namespace yr::render::portrait {

inline constexpr u32 kLightMap = 1024;   ///< UV light maps
inline constexpr u32 kScatterMap = 512;  ///< bounce, wide scattering, outgoing light
inline constexpr u32 kBloomLevels = 5;

class PortraitRendererImpl final : public PortraitRenderer {
public:
    PortraitRendererImpl(rhi::IRhiDevice& device, const PortraitRendererDesc& desc);

    /// Loads everything; the renderer is unusable when this fails.
    [[nodiscard]] Result<void> initialize(const PortraitPackage& package, const PortraitPackage* hair);

    [[nodiscard]] Result<void> record(rhi::IRhiCommandList& cmd, const PortraitView& view) override;
    void reset_history() override;
    [[nodiscard]] Mat4 rest_pose() const override { return rest_pose_; }
    [[nodiscard]] rhi::TextureHandle output() const noexcept override { return result_; }
    [[nodiscard]] u64 memory_bytes() const noexcept override { return gpu_.memory_bytes(); }

private:
    struct Eye {
        rhi::BufferHandle data, frame, previous;
        rhi::TextureHandle lash;
        u32 first_index = 0;
    };
    struct PatchConstants {
        std::array<u32, 4> counts{};
        std::array<f32, 4> blend{};
    };

    // portrait_resources.cpp
    PackageArray read(const PortraitPackage& package, std::string_view name);
    rhi::TextureHandle package_texture(const PortraitPackage& package, std::string_view name, rhi::Format format, bool volume = false);
    rhi::TextureHandle map(std::string_view name, u32 size, rhi::Format format, u32 layers = 1, bool target = false);
    rhi::TextureHandle screen(std::string_view name, u32 width, u32 height, rhi::Format format, bool target);
    void create_samplers();
    void create_mesh(const PortraitMesh& mesh);
    void create_tables(const PortraitPackage& package, const SkinMaps& skin);
    void create_eyes(const PortraitPackage& package);
    void create_targets();

    // portrait_frame.cpp
    void update_geometry(rhi::IRhiCommandList& cmd, bool moved);
    void eyelid_patch(rhi::IRhiCommandList& cmd);
    void refit_tree(rhi::IRhiCommandList& cmd);
    void shadow_atlas(rhi::IRhiCommandList& cmd);
    void light_maps(rhi::IRhiCommandList& cmd);
    void blur(rhi::IRhiCommandList& cmd, u32 sigma, Resource input, Resource scratch, Resource output, u32 size, u32 output_size);
    void visibility(rhi::IRhiCommandList& cmd);
    void visibility_ids(rhi::IRhiCommandList& cmd, rhi::BufferHandle scene, bool eye_depth, std::string_view name);
    void eyes(rhi::IRhiCommandList& cmd);
    void post(rhi::IRhiCommandList& cmd);

    // portrait_hair_passes.cpp, only with a hair package
    void create_hair(const PortraitPackage& package);
    void update_hair_constants(const PortraitView& view, bool cut);
    void lash_shadow(rhi::IRhiCommandList& cmd);
    [[nodiscard]] rhi::TextureHandle hair(rhi::IRhiCommandList& cmd, rhi::TextureHandle bare);
    [[nodiscard]] bool has_hair() const noexcept { return hair_.strand_count != 0; }

    void uv_dispatch(rhi::IRhiCommandList& cmd, const ShaderPath& shader, u32 size, ResourceTable overrides);
    [[nodiscard]] Resource seam(u32 size) const;

    PortraitGpu gpu_;
    PortraitRendererDesc desc_;
    Mat4 rest_pose_{1.0f};

    // Geometry
    u32 skin_vertices_ = 0, vertices_ = 0, skin_triangles_ = 0, eye_triangles_ = 0, patch_triangles_ = 0, proxy_indices_ = 0;
    PatchConstants patch_{};
    std::array<Vec3, 2> eye_centres_{};
    std::vector<u32> tree_levels_;
    std::vector<rhi::BufferHandle> tree_ranges_;
    rhi::BufferHandle triangles_, proxy_, head_matrix_, patch_params_, motion_amount_, scene_constants_, eye_vertices_, eye_indices_;
    std::array<Eye, 2> eyes_{};

    // Maps
    std::array<rhi::TextureHandle, 3> seams_{}; ///< 1024, 512, 256
    std::array<rhi::TextureHandle, 2> bounce_{};
    std::array<rhi::BufferHandle, 2> uv_tasks_{}, uv_layers_{};
    rhi::TextureHandle atlas_, position_map_, normal_map_, light_layers_, scatter_, irradiance_, blur_scratch_, outgoing_;

    // Screen
    rhi::TextureHandle scene_, motion_, depth_, visibility_, focused_, result_;
    std::array<rhi::TextureHandle, 2> history_{}, focus_tiles_{};
    std::array<rhi::TextureHandle, kBloomLevels> bloom_down_{}, bloom_up_{};

    // Hair
    HairData hair_{}; ///< counts only once the tables are on the GPU
    u32 hair_tile_count_ = 0;
    bool fuzz_visible_ = false;
    rhi::BufferHandle hair_counters_, hair_arguments_, hair_frame_, lash_range_, scene_still_, head_previous_, eye_places_;
    std::array<rhi::TextureHandle, 2> hair_history_{};

    // State
    SceneConstants scene_data_{};
    FrameClock clock_{};
    PortraitView last_view_{};
    bool geometry_ready_ = false;
    bool previous_equal_ = false;
    f32 last_patch_ = 0.0f;
    u32 bounce_index_ = 0;
};

} // namespace yr::render::portrait
