// Item 207 (D1-a review): input validation of a character source before conditioning — license
// gate (self-generated needs an author and a basis), sizes, finite options / unit scale, parents.

#include "yunreal/animation/character_conditioner.hpp"

#include <cmath>
#include <sstream>

namespace yr::animation {

namespace {

[[nodiscard]] bool spdx_allowed(const std::string& list, const std::string& spdx) {
    std::stringstream ss(list);
    for (std::string item; std::getline(ss, item, ',');) {
        if (!item.empty() && item == spdx) return true;
    }
    return false;
}

} // namespace

Result<void> validate_character_source(const CharacterSource& src, const CharacterConditionOptions& o) {
    const usize nv = src.positions.size();
    const usize nj = src.joints.size();
    if (nv == 0 || nv > (1u << 20) || src.triangles.empty() || nj == 0 || nj > 512 || src.influences.size() != nv) {
        return make_error(ErrorCode::InvalidArgument, "Character source needs vertices (<= 1M), triangles, joints (<= 512) "
                                                      "and one influence list per vertex.");
    }
    if (!spdx_allowed(o.spdx_allow_list, src.license.spdx)) {
        return make_error(ErrorCode::InvalidArgument, "Character source license is not in the allow list.", src.license.spdx);
    }
    if (src.license.spdx == "CC-BY-4.0" && src.license.author.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CC-BY-4.0 sources need license.author.");
    }
    if (src.license.spdx == "self-generated" && (src.license.author.empty() || src.license.basis.empty())) {
        return make_error(ErrorCode::InvalidArgument, "self-generated sources need license.author and license.basis.");
    }
    if (o.twists_per_bone < 1 || o.twists_per_bone > 3) return make_error(ErrorCode::InvalidArgument, "twists_per_bone must be 1..3.");
    if (src.uvs.empty() != src.uv_triangles.empty() || (!src.uvs.empty() && src.uv_triangles.size() != src.triangles.size())) {
        return make_error(ErrorCode::InvalidArgument, "uvs need one uv_triangles entry per triangle.");
    }
    for (const auto& uv : src.uvs) {
        if (!std::isfinite(uv[0]) || !std::isfinite(uv[1])) return make_error(ErrorCode::InvalidArgument, "uvs must be finite.");
    }
    for (const auto& t : src.uv_triangles) {
        if (t[0] >= src.uvs.size() || t[1] >= src.uvs.size() || t[2] >= src.uvs.size()) {
            return make_error(ErrorCode::InvalidArgument, "uv_triangles index out of range.");
        }
    }
    if (o.max_influences == 0 || o.max_influences > 4) return make_error(ErrorCode::InvalidArgument, "max_influences must be 1..4.");
    // Item 207: every number that feeds a cast, a division or the bind must be finite and in range.
    if (!(std::isfinite(src.unit_scale) && src.unit_scale > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Character source unit_scale must be finite and > 0.");
    }
    if (src.body_measurements) {
        const BodyMeasurements& m = *src.body_measurements;
        bool ok = m.version == 1 && m.units == "m";
        for (const f32 v : {m.height, m.shoulder_width, m.chest, m.waist, m.hip, m.arm_length, m.inseam, m.neck}) {
            ok = ok && std::isfinite(v) && v > 0.0f;
        }
        if (!ok) return make_error(ErrorCode::InvalidArgument, "body_measurements needs version 1, units \"m\" and positive numbers.");
    }
    for (const f32 v : {o.target_height_m.value_or(0.0f), o.arm_angle_deg, o.min_weight, o.forearm_twist_ratio, o.upperarm_twist_ratio,
                        o.thigh_twist_ratio}) {
        if (!std::isfinite(v)) return make_error(ErrorCode::InvalidArgument, "Character condition options must be finite.");
    }
    for (usize j = 0; j < nj; ++j) {
        if (src.joints[j].parent < -1 || src.joints[j].parent >= static_cast<i32>(j)) {
            return make_error(ErrorCode::InvalidArgument, "Character source joints: parent must be -1 or precede the child.");
        }
    }
    for (const auto& t : src.triangles) {
        if (t[0] >= nv || t[1] >= nv || t[2] >= nv) return make_error(ErrorCode::InvalidArgument, "Triangle index out of range.");
    }
    return {};
}

} // namespace yr::animation
