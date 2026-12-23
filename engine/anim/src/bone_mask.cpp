#include "yunreal/anim/bone_mask.hpp"

#include <algorithm>

namespace yr::anim {

BoneMask build_bone_mask(const AnimLibrary& library, const LayerMaskDesc& desc) {
    BoneMask mask;
    mask.name = desc.name;
    const u32 n = library.joint_count();
    mask.weights.assign(n, 0.0f);

    const i32 top = desc.root_joint.empty() ? -1 : library.find_joint(desc.root_joint);
    if (top >= 0) {
        const auto parents = library.parent_indices();
        for (u32 j = 0; j < n; ++j) {
            i32 cur = static_cast<i32>(j);
            while (cur >= 0 && cur != top) {
                cur = parents[static_cast<usize>(cur)];
            }
            if (cur == top) {
                mask.weights[j] = 1.0f;
            }
        }
    }

    for (const BoneWeightOverride& ov : desc.overrides) {
        const i32 j = library.find_joint(ov.joint);
        if (j >= 0 && static_cast<u32>(j) < n) {
            mask.weights[static_cast<usize>(j)] = std::clamp(ov.weight, 0.0f, 1.0f);
        }
    }

    if (desc.invert) {
        for (f32& w : mask.weights) w = 1.0f - w;
    }
    return mask;
}

BoneMask invert_bone_mask(const BoneMask& mask, std::string name) {
    BoneMask out;
    out.name = std::move(name);
    out.weights.resize(mask.weights.size());
    for (usize i = 0; i < mask.weights.size(); ++i) {
        out.weights[i] = 1.0f - std::clamp(mask.weights[i], 0.0f, 1.0f);
    }
    return out;
}

BoneMask make_default_upper_body_mask(const AnimLibrary& library) {
    LayerMaskDesc desc;
    desc.name = "upper_body";
    desc.root_joint = "spine_01";
    desc.overrides = {
        {"spine_01", 0.25f},
        {"spine_02", 0.60f},
        {"spine_03", 1.00f},
    };
    return build_bone_mask(library, desc);
}

} // namespace yr::anim
