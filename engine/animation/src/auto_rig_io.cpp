// Static glTF mesh loading and by-name clip retargeting for auto rigged humanoids.

#include "yunreal/animation/auto_rig.hpp"
#include "yunreal/animation/clip_edit.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <variant>

namespace yr::animation {

namespace {

constexpr usize kMaxRetargetTimes = 65536;
constexpr usize kMaxSceneNodeVisits = 1u << 16;

[[nodiscard]] Mat4 node_matrix(const fastgltf::Node& node) {
    if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
        const Quat r{trs->rotation[3], trs->rotation[0], trs->rotation[1], trs->rotation[2]};
        return glm::translate(Mat4(1.0f), Vec3(trs->translation[0], trs->translation[1], trs->translation[2])) *
               glm::mat4_cast(glm::normalize(r)) * glm::scale(Mat4(1.0f), Vec3(trs->scale[0], trs->scale[1], trs->scale[2]));
    }
    Mat4 m(1.0f);
    std::memcpy(&m[0][0], std::get<fastgltf::math::nmat4x4>(node.transform).data(), sizeof(f32) * 16);
    return m;
}

template <class T>
[[nodiscard]] Result<std::vector<T>> read_values(const fastgltf::Asset& a, usize index, fastgltf::AccessorType type) {
    if (index >= a.accessors.size() || a.accessors[index].type != type) {
        return make_error(ErrorCode::ParseError, "glTF accessor missing or of an unexpected type.");
    }
    const auto& acc = a.accessors[index];
    if (acc.count > kMaxRigTriangles * 3) return make_error(ErrorCode::InvalidArgument, "glTF accessor too large.");
    std::vector<T> out(acc.count);
    fastgltf::iterateAccessorWithIndex<T>(a, acc, [&](const T& v, usize i) { out[i] = v; });
    return out;
}

[[nodiscard]] Result<void> append_mesh(const fastgltf::Asset& a, const fastgltf::Mesh& mesh, const Mat4& world, StaticMeshData& out) {
    const Mat3 nmat = glm::transpose(glm::inverse(Mat3(world)));
    for (const auto& prim : mesh.primitives) {
        if (prim.type != fastgltf::PrimitiveType::Triangles) continue;
        const auto pos_it = prim.findAttribute("POSITION");
        if (pos_it == prim.attributes.end()) return make_error(ErrorCode::ParseError, "glTF primitive without POSITION.");
        auto pos = read_values<Vec3>(a, pos_it->accessorIndex, fastgltf::AccessorType::Vec3);
        if (!pos) return std::unexpected(pos.error());
        const usize n = pos->size();
        if (out.positions.size() + n > kMaxRigVertices) {
            return make_error(ErrorCode::InvalidArgument, "Mesh has too many vertices.", "max " + std::to_string(kMaxRigVertices));
        }
        std::vector<Vec3> nrm;
        if (const auto it = prim.findAttribute("NORMAL"); it != prim.attributes.end()) {
            auto r = read_values<Vec3>(a, it->accessorIndex, fastgltf::AccessorType::Vec3);
            if (!r) return std::unexpected(r.error());
            if (r->size() == n) nrm = std::move(*r);
        }
        std::vector<u32> idx;
        if (prim.indicesAccessor) {
            auto r = read_values<u32>(a, *prim.indicesAccessor, fastgltf::AccessorType::Scalar);
            if (!r) return std::unexpected(r.error());
            idx = std::move(*r);
        } else {
            idx.resize(n);
            for (usize i = 0; i < n; ++i) idx[i] = static_cast<u32>(i);
        }
        if (idx.size() % 3 != 0 || (out.indices.size() + idx.size()) / 3 > kMaxRigTriangles) {
            return make_error(ErrorCode::InvalidArgument, "Mesh index count invalid or above the triangle limit.");
        }
        const u32 base = static_cast<u32>(out.positions.size());
        for (const u32 i : idx) {
            if (i >= n) return make_error(ErrorCode::ParseError, "glTF index out of range.");
            out.indices.push_back(base + i);
        }
        for (usize i = 0; i < n; ++i) {
            out.positions.push_back(Vec3(world * Vec4((*pos)[i], 1.0f)));
            const Vec3 nv = nrm.empty() ? Vec3(0.0f) : nmat * nrm[i];
            const f32 l = glm::length(nv);
            out.normals.push_back(l > 1e-12f ? nv / l : Vec3(0.0f));
        }
    }
    return {};
}

void fill_missing_normals(StaticMeshData& m) {
    std::vector<Vec3> acc(m.positions.size(), Vec3(0.0f));
    for (usize t = 0; t + 2 < m.indices.size(); t += 3) {
        const Vec3& a = m.positions[m.indices[t]];
        const Vec3 f = glm::cross(m.positions[m.indices[t + 1]] - a, m.positions[m.indices[t + 2]] - a);
        for (usize k = 0; k < 3; ++k) acc[m.indices[t + k]] += f;
    }
    for (usize i = 0; i < m.normals.size(); ++i) {
        if (glm::length(m.normals[i]) > 0.5f) continue;
        const f32 l = glm::length(acc[i]);
        m.normals[i] = l > 1e-12f ? acc[i] / l : Vec3(0.0f, 1.0f, 0.0f);
    }
}

/// Shortest rotation turning unit vector a onto unit vector b.
[[nodiscard]] Quat rotation_between(const Vec3& a, const Vec3& b) {
    const f32 c = glm::dot(a, b);
    if (c < -0.99999f) {
        Vec3 axis = glm::cross(Vec3(1.0f, 0.0f, 0.0f), a);
        if (glm::length(axis) < 1e-3f) axis = glm::cross(Vec3(0.0f, 1.0f, 0.0f), a);
        return glm::angleAxis(glm::pi<f32>(), glm::normalize(axis));
    }
    const Vec3 v = glm::cross(a, b);
    return glm::normalize(Quat(1.0f + c, v.x, v.y, v.z));
}

template <class Key, class V, class Mix>
[[nodiscard]] V sample_keys(const std::vector<Key>& keys, f32 t, const V& rest, Mix mix) {
    if (keys.empty()) return rest;
    if (t <= keys.front().time) return keys.front().value;
    if (t >= keys.back().time) return keys.back().value;
    const auto it = std::upper_bound(keys.begin(), keys.end(), t, [](f32 v, const Key& k) { return v < k.time; });
    const Key& b = *it;
    const Key& a = *(it - 1);
    const f32 span = b.time - a.time;
    return mix(a.value, b.value, span > 0.0f ? (t - a.time) / span : 0.0f);
}

[[nodiscard]] Result<std::vector<Mat4>> rest_model(std::span<const JointDesc> joints) {
    std::vector<Mat4> m(joints.size());
    for (usize i = 0; i < joints.size(); ++i) {
        const auto& j = joints[i];
        if (j.parent >= static_cast<i32>(i)) return make_error(ErrorCode::InvalidArgument, "Joint parents must precede children.");
        const Mat4 local = glm::translate(Mat4(1.0f), j.translation) * glm::mat4_cast(j.rotation) * glm::scale(Mat4(1.0f), j.scale);
        m[i] = j.parent < 0 ? local : m[static_cast<usize>(j.parent)] * local;
    }
    return m;
}

/// Main child: the one most aligned with the incoming bone (the root: the first child).
[[nodiscard]] i32 main_child(std::span<const JointDesc> joints, const std::vector<Mat4>& model, usize j) {
    i32 best = -1;
    f32 best_dot = -2.0f;
    const Vec3 p = Vec3(model[j][3]);
    const i32 parent = joints[j].parent;
    const Vec3 in = parent < 0 ? Vec3(0.0f) : p - Vec3(model[static_cast<usize>(parent)][3]);
    for (usize c = j + 1; c < joints.size(); ++c) {
        if (joints[c].parent != static_cast<i32>(j)) continue;
        const Vec3 d = Vec3(model[c][3]) - p;
        const f32 l = glm::length(d) * glm::length(in);
        const f32 dot = (parent < 0 || l <= 0.0f) ? (best < 0 ? 1.0f : -1.0f) : glm::dot(d, in) / l;
        if (dot > best_dot) {
            best_dot = dot;
            best = static_cast<i32>(c);
        }
    }
    return best;
}

} // namespace

Result<StaticMeshData> load_gltf_static_mesh(const std::string& path) {
    const auto fs_path = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::error_code ec;
    if (!std::filesystem::is_regular_file(fs_path, ec) || ec) return make_error(ErrorCode::NotFound, "glTF file not found: " + path);
    auto data = fastgltf::GltfDataBuffer::FromPath(fs_path);
    if (data.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::IoError, "Failed to read glTF: " + path, std::string(fastgltf::getErrorMessage(data.error())));
    }
    fastgltf::Parser parser;
    auto loaded = parser.loadGltf(data.get(), fs_path.has_parent_path() ? fs_path.parent_path() : std::filesystem::path("."),
                                  fastgltf::Options::LoadExternalBuffers);
    if (loaded.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::ParseError, "Failed to parse glTF: " + path, std::string(fastgltf::getErrorMessage(loaded.error())));
    }
    const fastgltf::Asset& a = loaded.get();
    if (const auto v = fastgltf::validate(a); v != fastgltf::Error::None) {
        return make_error(ErrorCode::SchemaValidationError, "Invalid glTF: " + path, std::string(fastgltf::getErrorMessage(v)));
    }
    StaticMeshData out;
    std::vector<std::pair<usize, Mat4>> stack;
    if (!a.scenes.empty()) {
        const usize scene = a.defaultScene.value_or(0) < a.scenes.size() ? a.defaultScene.value_or(0) : 0;
        for (auto it = a.scenes[scene].nodeIndices.rbegin(); it != a.scenes[scene].nodeIndices.rend(); ++it) {
            stack.push_back({*it, Mat4(1.0f)});
        }
    }
    usize visits = 0;
    while (!stack.empty()) {
        const auto [node_i, parent] = stack.back();
        stack.pop_back();
        if (node_i >= a.nodes.size() || ++visits > kMaxSceneNodeVisits) {
            return make_error(ErrorCode::ParseError, "glTF scene graph is invalid or too large.");
        }
        const auto& node = a.nodes[node_i];
        const Mat4 world = parent * node_matrix(node);
        if (node.meshIndex && *node.meshIndex < a.meshes.size()) {
            if (auto r = append_mesh(a, a.meshes[*node.meshIndex], world, out); !r) return std::unexpected(r.error());
        }
        for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) stack.push_back({*it, world});
    }
    if (out.positions.empty() || out.indices.empty()) return make_error(ErrorCode::InvalidArgument, "glTF has no triangle mesh: " + path);
    fill_missing_normals(out);
    return out;
}

Result<ClipDesc> retarget_clip_by_name(std::span<const JointDesc> source, const ClipDesc& clip, std::span<const JointDesc> target,
                                       bool align_rest) {
    if (source.empty() || target.empty() || source.size() > kMaxRigJoints || target.size() > kMaxRigJoints) {
        return make_error(ErrorCode::InvalidArgument, "Joint count out of range.", "1.." + std::to_string(kMaxRigJoints));
    }
    if (clip.tracks.size() != source.size()) return make_error(ErrorCode::InvalidArgument, "Clip track count differs from the source skeleton.");
    if (!std::isfinite(clip.duration_sec) || clip.duration_sec <= 0.0f || clip.duration_sec > kMaxEditClipDurationSec) {
        return make_error(ErrorCode::InvalidArgument, "Clip duration out of range.");
    }
    auto src_model = rest_model(source);
    if (!src_model) return std::unexpected(src_model.error());
    auto dst_model = rest_model(target);
    if (!dst_model) return std::unexpected(dst_model.error());
    std::vector<i32> map(target.size(), -1);
    usize mapped = 0;
    for (usize j = 0; j < target.size(); ++j) {
        for (usize s = 0; s < source.size(); ++s) {
            if (source[s].name == target[j].name) {
                map[j] = static_cast<i32>(s);
                ++mapped;
                break;
            }
        }
    }
    if (mapped == 0) return make_error(ErrorCode::InvalidArgument, "No joint names in common.");
    std::vector<f32> times;
    for (const auto& tr : clip.tracks) {
        for (const auto& k : tr.rotations) times.push_back(k.time);
        for (const auto& k : tr.translations) times.push_back(k.time);
        if (times.size() > kMaxRetargetTimes * 4) return make_error(ErrorCode::InvalidArgument, "Clip has too many keys.");
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    if (times.empty()) times.push_back(0.0f);
    if (times.size() > kMaxRetargetTimes || times.size() * (mapped + 1) > kMaxEditClipKeys) {
        return make_error(ErrorCode::InvalidArgument, "Retargeted clip would have too many keys.");
    }
    for (const f32 t : times) {
        if (!std::isfinite(t)) return make_error(ErrorCode::InvalidArgument, "Non-finite key time.");
    }
    // A[j]: model rotation that turns the target rest bone onto the source rest bone.
    std::vector<Quat> align(target.size(), Quat(1.0f, 0.0f, 0.0f, 0.0f));
    std::vector<Quat> src_rest_rot(source.size()), dst_rest_rot(target.size());
    for (usize s = 0; s < source.size(); ++s) src_rest_rot[s] = glm::normalize(glm::quat_cast(Mat3((*src_model)[s])));
    for (usize j = 0; j < target.size(); ++j) dst_rest_rot[j] = glm::normalize(glm::quat_cast(Mat3((*dst_model)[j])));
    if (align_rest) {
        for (usize j = 0; j < target.size(); ++j) {
            const i32 c = main_child(target, *dst_model, j);
            if (map[j] < 0 || c < 0 || map[static_cast<usize>(c)] < 0) {
                if (target[j].parent >= 0) align[j] = align[static_cast<usize>(target[j].parent)];
                continue;
            }
            const Vec3 d = Vec3((*dst_model)[static_cast<usize>(c)][3]) - Vec3((*dst_model)[j][3]);
            const Vec3 s = Vec3((*src_model)[static_cast<usize>(map[static_cast<usize>(c)])][3]) -
                           Vec3((*src_model)[static_cast<usize>(map[j])][3]);
            if (glm::length(d) < 1e-6f || glm::length(s) < 1e-6f) continue;
            align[j] = rotation_between(glm::normalize(d), glm::normalize(s));
        }
    }
    const i32 src_root = map[0];
    const f32 src_h = src_root >= 0 ? (*src_model)[static_cast<usize>(src_root)][3].y : 0.0f;
    const f32 dst_h = (*dst_model)[0][3].y;
    const f32 ratio = std::abs(src_h) > 1e-6f ? dst_h / src_h : 1.0f;

    ClipDesc out;
    out.name = clip.name;
    out.duration_sec = clip.duration_sec;
    out.tracks.resize(target.size());
    std::vector<Quat> src_global(source.size()), dst_global(target.size());
    const auto slerp = [](const Quat& a, const Quat& b, f32 u) { return glm::slerp(a, b, u); };
    const auto lerp = [](const Vec3& a, const Vec3& b, f32 u) { return glm::mix(a, b, u); };
    for (const f32 t : times) {
        for (usize s = 0; s < source.size(); ++s) {
            const Quat l = glm::normalize(sample_keys(clip.tracks[s].rotations, t, source[s].rotation, slerp));
            src_global[s] = source[s].parent < 0 ? l : src_global[static_cast<usize>(source[s].parent)] * l;
        }
        for (usize j = 0; j < target.size(); ++j) {
            const i32 s = map[j];
            if (s < 0) {
                dst_global[j] = target[j].parent < 0 ? target[j].rotation : dst_global[static_cast<usize>(target[j].parent)] * target[j].rotation;
                continue;
            }
            const Quat delta = src_global[static_cast<usize>(s)] * glm::inverse(src_rest_rot[static_cast<usize>(s)]);
            dst_global[j] = glm::normalize(delta * align[j] * dst_rest_rot[j]);
            const Quat parent = target[j].parent < 0 ? Quat(1.0f, 0.0f, 0.0f, 0.0f) : dst_global[static_cast<usize>(target[j].parent)];
            out.tracks[j].rotations.push_back({t, glm::normalize(glm::inverse(parent) * dst_global[j])});
        }
        if (src_root >= 0 && !clip.tracks[static_cast<usize>(src_root)].translations.empty()) {
            const Vec3 v = sample_keys(clip.tracks[static_cast<usize>(src_root)].translations, t, source[static_cast<usize>(src_root)].translation, lerp);
            out.tracks[0].translations.push_back({t, v * ratio});
        }
    }
    return out;
}

} // namespace yr::animation
