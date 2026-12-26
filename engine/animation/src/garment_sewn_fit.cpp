// Phase J-3b: quasi-static fitting of a sewn outfit: links that the body strains beyond the limit of the cloth
// are let out before the drape.

#include "garment_internal.hpp"
#include "garment_sewn_solver.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace yr::animation::garment_detail {

namespace {

/// Longest each link of the layer has been.
void observe(const GarmentLayerDesc& L, std::span<const Vec3> x, std::vector<f32>& length) {
    length.resize(L.mesh_links.size(), 0.0f);
    for (usize n = 0; n < length.size(); ++n) length[n] = (std::max)(length[n], glm::length(x[L.mesh_links[n].i] - x[L.mesh_links[n].j]));
}

/// Phase J-3b: lets out the links whose `length` strains them beyond their limit. `drafted` caps the total. Bend
/// links follow the cloth around them. Returns how many changed.
u32 let_out(GarmentLayerDesc& L, std::span<const f32> length, std::span<const f32> drafted, f32 max_share) {
    std::vector<f32> grow(L.bind.size(), 0.0f), count(L.bind.size(), 0.0f);
    u32 changed = 0;
    for (usize n = 0; n < L.mesh_links.size(); ++n) {
        GarmentMeshLink& k = L.mesh_links[n];
        if (k.family == 3) continue;
        const f32 wanted = length[n] / (1.0f + k.strain_limit);
        if (k.strain_limit > 0.0f && wanted > k.rest * 1.0005f) {
            k.rest = (std::min)(wanted, drafted[n] * (1.0f + max_share));
            ++changed;
        }
        for (const u32 v : {k.i, k.j}) {
            grow[v] += k.rest / drafted[n] - 1.0f;
            count[v] += 1.0f;
        }
    }
    for (usize n = 0; n < L.mesh_links.size(); ++n) {
        GarmentMeshLink& k = L.mesh_links[n];
        if (k.family == 3) k.rest = drafted[n] * (1.0f + 0.5f * (grow[k.i] / (std::max)(count[k.i], 1.0f) + grow[k.j] / (std::max)(count[k.j], 1.0f)));
    }
    return changed;
}

/// Skinning palette of a stride: both arms turned from the rest pose to hang (`share` of the way) and swung by
/// `swing` radians, left forwards; the thighs swing against them.
[[nodiscard]] std::vector<Mat4> stride_pose(const CharacterRig& rig, f32 share, f32 swing) {
    std::vector<Mat4> palette(rig.joint_count(), Mat4(1.0f));
    const auto turn = [&](const std::string& joint, const Vec3& to, f32 part) {
        const auto place = [&](const std::string& name) { return rig.find(name) < 0 ? Vec3(0.0f) : Vec3(rig.rest_model()[static_cast<usize>(rig.find(name))][3]); };
        const std::string side = joint.substr(joint.size() - 2);
        const i32 root = rig.find(joint);
        const Vec3 at = place(joint), d = place((joint.starts_with("thigh") ? "calf" : "lowerarm") + side) - at;
        const Vec3 axis = glm::cross(d, to);
        const f32 s = glm::length(axis);
        if (root < 0 || s < 1e-5f) return;
        const Mat4 m = glm::translate(Mat4(1.0f), at) * glm::mat4_cast(glm::angleAxis(part * std::atan2(s, glm::dot(d, to)), axis / s)) * glm::translate(Mat4(1.0f), -at);
        for (u32 j = 0; j < rig.joint_count(); ++j) {
            for (i32 p = static_cast<i32>(j); p >= 0; p = rig.parents()[static_cast<usize>(p)]) {
                if (p == root) palette[j] = m;
            }
        }
    };
    for (const f32 side : {1.0f, -1.0f}) {
        const char* end = side > 0.0f ? "_l" : "_r";
        const f32 arm = side * swing, leg = -side * swing;
        turn(std::string("upperarm") + end, {0.25f * side, -std::cos(arm), std::sin(arm)}, share);
        if (swing != 0.0f) turn(std::string("thigh") + end, {0.0f, -std::cos(leg), std::sin(leg)}, 1.0f);
    }
    return palette;
}

} // namespace

Result<void> relax_fit(const CharacterRig& rig, std::span<const SewnPattern> patterns, const SewnGarmentParams& params, SewnGarment& out) {
    const usize layers = out.desc.layers.size();
    out.let_out.assign(layers, 0.0f);
    if (std::ranges::all_of(patterns, [](const SewnPattern& p) { return p.strain_limit == std::array<f32, 3>{}; })) return {};
    std::vector<std::vector<f32>> drafted(layers);
    for (usize k = 0; k < layers; ++k) {
        for (const GarmentMeshLink& l : out.desc.layers[k].mesh_links) drafted[k].push_back(l.rest);
    }
    struct Hold {
        f32 share, swing;
    };
    constexpr std::array<Hold, 4> kHolds{{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.35f}, {1.0f, -0.35f}}};
    for (u32 r = 0; r < params.relax_rounds; ++r) {
        SewnXpbdGarment solver(out.desc);
        std::vector<std::vector<f32>> length(layers);
        Hold from = kHolds[0];
        for (const Hold& to : kHolds) {
            for (u32 s = 1; s <= params.relax_steps; ++s) {
                const f32 q = (std::min)(1.0f, static_cast<f32>(s) / (0.7f * static_cast<f32>(params.relax_steps))); // the rest settles
                const std::vector<Mat4> palette = stride_pose(rig, glm::mix(from.share, to.share, q), glm::mix(from.swing, to.swing, q));
                if (solver.step({.palette = palette, .model = rig.rest_model(), .root_world = Mat4(1.0f), .wind_world = Vec3(0.0f)}).non_finite) {
                    return make_error(ErrorCode::InvalidArgument, "Garment fitting diverged.");
                }
            }
            for (usize k = 0; k < layers; ++k) observe(out.desc.layers[k], solver.nodes(static_cast<u32>(k)), length[k]);
            from = to;
        }
        u32 changed = 0;
        for (usize k = 0; k < layers; ++k) changed += let_out(out.desc.layers[k], length[k], drafted[k], params.relax_max);
        if (changed == 0) break;
    }
    for (usize k = 0; k < layers; ++k) {
        for (usize n = 0; n < drafted[k].size(); ++n) {
            out.let_out[k] += (out.desc.layers[k].mesh_links[n].rest / drafted[k][n] - 1.0f) / static_cast<f32>(drafted[k].size());
        }
    }
    return {};
}

} // namespace yr::animation::garment_detail
