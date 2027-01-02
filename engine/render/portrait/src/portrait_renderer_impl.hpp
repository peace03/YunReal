#pragma once

#include "portrait_hair.hpp"
#include "portrait_pool.hpp"

namespace yr::render::portrait {

/// One person: what the pool does not already hold.
class PortraitRendererImpl final : public PortraitRenderer {
public:
    explicit PortraitRendererImpl(std::shared_ptr<PortraitPoolImpl> pool);
    ~PortraitRendererImpl() override;

    /// Loads everything; the renderer is unusable when this fails.
    [[nodiscard]] Result<void> initialize(const PortraitPackage& package, const PortraitRendererDesc& desc);

    [[nodiscard]] Result<void> record(rhi::IRhiCommandList& cmd, const PortraitView& view) override;
    void reset_history() override;
    [[nodiscard]] Result<void> composite(rhi::IRhiCommandList& cmd, rhi::TextureHandle target, rhi::Format target_format,
                                         rhi::TextureHandle scene_depth, f32 depth_limit) override;
    [[nodiscard]] f32 foot_height() const noexcept override;
    [[nodiscard]] Mat4 rest_pose() const override { return rest_pose_; }
    [[nodiscard]] rhi::TextureHandle output() const noexcept override { return pool_->result; }
    [[nodiscard]] u64 memory_bytes() const noexcept override { return gpu_.memory_bytes(); }
    [[nodiscard]] std::vector<PortraitMemory> memory() const override { return memory_by_size(gpu_); }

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
    void create_mesh(const PortraitMesh& mesh);
    void create_skin(const PortraitPackage& package, const PersonSettings& person);
    void create_eyes(const PortraitPackage& package);
    void create_light_maps();

    // portrait_extra.cpp: open mouth, teeth, tongue, body and clothes, only for persons that carry them
    void create_extra(const PortraitPackage& package, const PortraitMesh& mesh);
    void set_mouth(f32 open);
    void draw_extra(rhi::IRhiCommandList& cmd);

    // portrait_composite.cpp
    void matte(rhi::IRhiCommandList& cmd);

    // portrait_frame.cpp
    void update_geometry(rhi::IRhiCommandList& cmd, bool moved);
    void eyelid_patch(rhi::IRhiCommandList& cmd);
    void refit_tree(rhi::IRhiCommandList& cmd);
    void shadow_atlas(rhi::IRhiCommandList& cmd);
    void light_maps(rhi::IRhiCommandList& cmd);
    void copy_layer(rhi::IRhiCommandList& cmd, Resource from, Resource to, u32 size);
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

    std::shared_ptr<PortraitPoolImpl> pool_;
    PortraitGpu gpu_;
    bool compact_ = true;
    Mat4 rest_pose_{1.0f};

    // Geometry
    u32 skin_vertices_ = 0, vertices_ = 0, skin_triangles_ = 0, eye_triangles_ = 0, patch_triangles_ = 0, proxy_indices_ = 0;
    PatchConstants patch_{};
    std::array<Vec3, 2> eye_centres_{};
    std::vector<u32> tree_levels_;
    std::vector<rhi::BufferHandle> tree_ranges_;
    rhi::BufferHandle head_matrix_, patch_params_, motion_amount_, scene_constants_, eye_vertices_;
    std::array<Eye, 2> eyes_{};

    // UV-space light; the first two trade places with the pool's spares
    rhi::TextureHandle light_layers_, bounce_, scatter_, outgoing_;
    std::array<rhi::BufferHandle, 2> uv_tasks_{};

    // Hair
    HairData hair_{}; ///< counts only once the tables are on the GPU
    bool fuzz_visible_ = false;
    rhi::BufferHandle hair_frame_, lash_range_, scene_still_, head_previous_, eye_places_;

    // Mouth and extra mesh
    std::vector<f32> mouth_shift_, extra_stream_, extra_shift_;
    rhi::BufferHandle shift_vectors_, extra_vertices_, extra_indices_;
    u32 extra_index_count_ = 0;
    rhi::TextureHandle half_scene_{}, half_motion_{}; ///< close-ups shade the skin at half rate
    rhi::TextureHandle matte_{};
    rhi::BufferHandle composite_limit_{};
    f32 mouth_open_ = 0.0f;

    // State
    SceneConstants scene_data_{};
    FrameClock clock_{};
    PortraitView last_view_{};
    bool geometry_ready_ = false;
    bool previous_equal_ = false;
    bool zones_drawn_ = false; ///< the pool's zone maps hold this person
    bool points_listed_ = false; ///< the pool's strand point tables hold this person
    f32 last_patch_ = 0.0f;
};

} // namespace yr::render::portrait
