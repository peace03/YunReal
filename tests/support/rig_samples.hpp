#pragma once

// Auto rig sample meshes (samples/rig/humanoid_*.glb, docs/experiments/exp_ff_rig/make_humanoids.py)
// and their hand placed reference skeletons (*.rigref.json).

#include "yunreal/animation/auto_rig.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace yr::test {

struct RigReference {
    std::string format;
    std::string name;
    f32 height = 0.0f;
    std::map<std::string, std::array<f32, 3>> joints;
    std::map<std::string, std::array<f32, 3>> tips;
    std::vector<std::string> parts;      ///< torso, arm_l, arm_r, leg_l, leg_r
    std::vector<u32> vertex_parts;       ///< ground-truth body part per vertex
};

inline std::string rig_sample_path(const std::string& name, const std::string& ext) {
    return std::string(YR_SAMPLES_DIR) + "/rig/" + name + ext;
}

inline std::optional<RigReference> load_rig_reference(const std::string& name) {
    std::ifstream in(rig_sample_path(name, ".rigref.json"), std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    RigReference ref{};
    const std::string text = ss.str();
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(ref, text)) return std::nullopt;
    return ref;
}

inline Vec3 to_vec3(const std::array<f32, 3>& a) { return {a[0], a[1], a[2]}; }

} // namespace yr::test
