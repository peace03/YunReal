#pragma once

// Phase I-1b: see garment_sewn_solver.cpp.

#include "garment_collider.hpp"

namespace yr::animation::garment_detail {

class SewnXpbdGarment final : public GarmentSolver {
public:
    explicit SewnXpbdGarment(const GarmentDesc& desc);

    const char* name() const noexcept override { return "xpbd_sewn"; }
    void reset(const GarmentFrame& f) override;
    GarmentStepStats step(const GarmentFrame& f) override;
    std::span<const Vec3> nodes(u32 layer) const override { return layers_[layer].local; }
    std::span<const Vec3> velocities(u32 layer) const override { return layers_[layer].local_vel; }
    u32 cut(u32, const Vec2&, const Vec2&) override { return 0; } // grid layers only
    u32 link_count() const noexcept override {
        usize n = 0;
        for (const auto& l : desc_.layers) n += l.mesh_links.size();
        return static_cast<u32>(n);
    }
    void push_out(u32 layer, std::span<const u32> hint, std::span<Vec3> points) const override;
    /// Pulls layer `k` from its panel placement (bind) onto the body posed by `palette`: links and
    /// contacts only, no gravity or velocity; `level` nodes keep their height. The result is nodes(k).
    void sew(std::span<const Mat4> palette, usize k, u32 iterations, std::span<const u8> level);

private:
    static constexpr f32 kCell = 0.03f; ///< nearest-surface search radius; the skin moves < 3 cm per frame
    struct Link {
        u32 i, j;
        f32 rest;
        f32 share; ///< 1 / (1 + relative compliance)
    };
    struct Plane {
        u32 node;
        Vec3 n;
        f32 offset;  ///< dot(x, n) >= offset
        Vec3 motion; ///< of the surface over the frame
    };
    struct Layer {
        std::vector<Vec3> x, v, prev, t0, t1, local, local_prev, local_vel, normal;
        std::vector<f32> w;
        std::vector<Vec4> p;     ///< x and w interleaved during the constraint sweeps
        std::vector<Link> links; ///< groups of four without a common node
        std::vector<u8> parts; ///< mask of GarmentBodyMesh::part values the node collides with
        std::vector<u32> contact, other_contact, inner_contact; ///< covered body part, the rest of the body, inner layer
        std::vector<Plane> slots;  ///< three per node (inner layer, other body part, covered part)
        std::vector<Plane> planes; ///< contacts of the current substep, in slot order
        SurfaceCollider inner;
    };
    void pose_body(std::span<const Mat4> palette, const Mat4& root, std::span<const Vec3> surface = {});
    void color_links(usize k);
    void solve_links(usize k);
    void pose_contacts(usize k, f32 q);
    u32 solve_contacts(usize k, f32 friction, f32 step_fraction);
    void find_contacts(usize k);
    void free_trapped(usize k);
    void walk_contacts(usize k, f32 q);
    static void mesh_normals(const GarmentLayerDesc& l, std::span<const Vec3> x, std::span<Vec3> out);

    GarmentDesc desc_;
    std::vector<Layer> layers_;
    SurfaceCollider body_;
    std::vector<Vec3> skin_;
    Mat4 root_{1.0f};
    bool initialized_ = false;
};

/// Phase J-3b, quasi-static fitting (garment_sewn_fit.cpp): the sewn outfit is held in the rest pose, with hanging arms
/// and in both strides, and every link that stays strained beyond its limit is let out; repeated from the new rest lengths.
[[nodiscard]] Result<void> relax_fit(const CharacterRig& rig, std::span<const SewnPattern> patterns, const SewnGarmentParams& params, SewnGarment& out);

} // namespace yr::animation::garment_detail
