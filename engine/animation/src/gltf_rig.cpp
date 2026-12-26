#include "yunreal/animation/gltf_rig.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <variant>

namespace yr::animation {

namespace {

constexpr f32 kMinWeightSum = 1e-6f; // = render::kMinSkinWeightSum

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

struct Trs {
    Vec3 t{0.0f};
    Quat r{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 s{1.0f};
};

[[nodiscard]] Trs node_trs(const fastgltf::Node& node) {
    Trs out;
    if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
        out.t = {trs->translation[0], trs->translation[1], trs->translation[2]};
        out.r = Quat{trs->rotation[3], trs->rotation[0], trs->rotation[1], trs->rotation[2]};
        out.s = {trs->scale[0], trs->scale[1], trs->scale[2]};
        return out;
    }
    // glTF node matrices cannot shear: translation + per-axis scale + rotation.
    const auto& m = std::get<fastgltf::math::nmat4x4>(node.transform);
    Mat4 mat(1.0f);
    std::memcpy(&mat[0][0], m.data(), sizeof(f32) * 16);
    out.t = Vec3(mat[3]);
    Mat3 rot(mat);
    for (int c = 0; c < 3; ++c) {
        out.s[c] = glm::length(rot[c]);
        if (out.s[c] > 1e-12f) rot[c] /= out.s[c];
    }
    if (glm::determinant(rot) < 0.0f) { // mirrored: put the flip in the x scale
        out.s.x = -out.s.x;
        rot[0] = -rot[0];
    }
    out.r = glm::normalize(glm::quat_cast(rot));
    return out;
}

/// Folds a parent transform into a child TRS (uniform-scale parents are exact).
[[nodiscard]] Trs compose(const Trs& parent, const Trs& child) {
    Trs out;
    out.t = parent.t + parent.r * (parent.s * child.t);
    out.r = glm::normalize(parent.r * child.r);
    out.s = parent.s * child.s;
    return out;
}

/// glTF node parents (-1 = scene root).
[[nodiscard]] std::vector<i64> node_parents(const fastgltf::Asset& a) {
    std::vector<i64> parent(a.nodes.size(), -1);
    for (usize i = 0; i < a.nodes.size(); ++i) {
        for (const auto c : a.nodes[i].children) {
            if (c < parent.size()) parent[c] = static_cast<i64>(i);
        }
    }
    return parent;
}

template <class T>
[[nodiscard]] Result<std::vector<T>> read_accessor(const fastgltf::Asset& a, usize index, fastgltf::AccessorType type) {
    if (index >= a.accessors.size()) {
        return make_error(ErrorCode::ParseError, "glTF accessor index out of bounds.");
    }
    const auto& acc = a.accessors[index];
    if (acc.type != type) {
        return make_error(ErrorCode::ParseError, "glTF accessor has an unexpected type.");
    }
    std::vector<T> out(acc.count);
    fastgltf::iterateAccessorWithIndex<T>(a, acc, [&](const T& v, usize i) { out[i] = v; });
    return out;
}

[[nodiscard]] Result<ClipDesc> read_clip(const fastgltf::Asset& a, const fastgltf::Animation& anim,
                                         const std::vector<i32>& node_to_joint, const Trs& root_fold,
                                         i32 root_joint, usize joint_count, u32& ignored) {
    ClipDesc clip{.name = anim.name, .duration_sec = 0.0f, .tracks = std::vector<JointTrack>(joint_count)};
    for (const auto& ch : anim.channels) {
        const i32 joint = ch.nodeIndex && *ch.nodeIndex < node_to_joint.size() ? node_to_joint[*ch.nodeIndex] : -1;
        if (joint < 0 || ch.samplerIndex >= anim.samplers.size() || ch.path == fastgltf::AnimationPath::Weights) {
            ++ignored;
            continue;
        }
        const auto& sampler = anim.samplers[ch.samplerIndex];
        auto times = read_accessor<f32>(a, sampler.inputAccessor, fastgltf::AccessorType::Scalar);
        if (!times) return std::unexpected(times.error());
        const bool cubic = sampler.interpolation == fastgltf::AnimationInterpolation::CubicSpline;
        const bool step = sampler.interpolation == fastgltf::AnimationInterpolation::Step;
        const usize stride = cubic ? 3u : 1u;
        const usize offset = cubic ? 1u : 0u; // CUBICSPLINE: (in-tangent, value, out-tangent)
        for (const f32 t : *times) {
            if (!std::isfinite(t)) return make_error(ErrorCode::ParseError, "Non-finite glTF animation time.");
            clip.duration_sec = (std::max)(clip.duration_sec, t);
        }
        const bool fold = joint == root_joint;
        JointTrack& track = clip.tracks[static_cast<usize>(joint)];
        // STEP holds each value until the next key: a duplicate key just before the next time.
        const auto emit = [&](auto& keys, f32 t, const auto& value, usize i) {
            keys.push_back({t, value});
            if (step && i + 1 < times->size()) {
                const f32 next = (*times)[i + 1];
                keys.push_back({std::nextafter(next, t), value});
            }
        };
        if (ch.path == fastgltf::AnimationPath::Rotation) {
            auto v = read_accessor<Vec4>(a, sampler.outputAccessor, fastgltf::AccessorType::Vec4);
            if (!v) return std::unexpected(v.error());
            if (v->size() < times->size() * stride) return make_error(ErrorCode::ParseError, "glTF sampler output too short.");
            for (usize i = 0; i < times->size(); ++i) {
                const Vec4& q = (*v)[i * stride + offset];
                Quat r{q.w, q.x, q.y, q.z};
                if (fold) r = glm::normalize(root_fold.r * r);
                emit(track.rotations, (*times)[i], r, i);
            }
        } else {
            auto v = read_accessor<Vec3>(a, sampler.outputAccessor, fastgltf::AccessorType::Vec3);
            if (!v) return std::unexpected(v.error());
            if (v->size() < times->size() * stride) return make_error(ErrorCode::ParseError, "glTF sampler output too short.");
            const bool translation = ch.path == fastgltf::AnimationPath::Translation;
            for (usize i = 0; i < times->size(); ++i) {
                Vec3 x = (*v)[i * stride + offset];
                if (fold) x = translation ? root_fold.t + root_fold.r * (root_fold.s * x) : root_fold.s * x;
                emit(translation ? track.translations : track.scales, (*times)[i], x, i);
            }
        }
    }
    if (!(clip.duration_sec > 0.0f)) clip.duration_sec = 1.0f / 30.0f; // single-key (static) clip
    return clip;
}

[[nodiscard]] Result<SkinnedMeshData> read_mesh(const fastgltf::Asset& a, const fastgltf::Mesh& mesh) {
    SkinnedMeshData out{.name = mesh.name};
    for (const auto& prim : mesh.primitives) {
        if (prim.type != fastgltf::PrimitiveType::Triangles) {
            return make_error(ErrorCode::InvalidArgument, "Skinned glTF primitive is not a triangle list.");
        }
        const auto pos_it = prim.findAttribute("POSITION");
        const auto jnt_it = prim.findAttribute("JOINTS_0");
        const auto wgt_it = prim.findAttribute("WEIGHTS_0");
        if (pos_it == prim.attributes.end() || jnt_it == prim.attributes.end() || wgt_it == prim.attributes.end()) {
            return make_error(ErrorCode::InvalidArgument, "Skinned glTF primitive needs POSITION, JOINTS_0 and WEIGHTS_0.");
        }
        auto pos = read_accessor<Vec3>(a, pos_it->accessorIndex, fastgltf::AccessorType::Vec3);
        if (!pos) return std::unexpected(pos.error());
        auto jnt = read_accessor<glm::u16vec4>(a, jnt_it->accessorIndex, fastgltf::AccessorType::Vec4);
        if (!jnt) return std::unexpected(jnt.error());
        auto wgt = read_accessor<Vec4>(a, wgt_it->accessorIndex, fastgltf::AccessorType::Vec4);
        if (!wgt) return std::unexpected(wgt.error());
        const usize n = pos->size();
        if (jnt->size() != n || wgt->size() != n) {
            return make_error(ErrorCode::ParseError, "Skinned glTF attribute counts differ.");
        }
        std::vector<Vec3> nrm;
        if (const auto it = prim.findAttribute("NORMAL"); it != prim.attributes.end()) {
            auto r = read_accessor<Vec3>(a, it->accessorIndex, fastgltf::AccessorType::Vec3);
            if (!r) return std::unexpected(r.error());
            if (r->size() != n) return make_error(ErrorCode::ParseError, "glTF NORMAL count differs.");
            nrm = std::move(*r);
        }
        std::vector<Vec2> uv;
        if (const auto it = prim.findAttribute("TEXCOORD_0"); it != prim.attributes.end()) {
            auto r = read_accessor<Vec2>(a, it->accessorIndex, fastgltf::AccessorType::Vec2);
            if (!r) return std::unexpected(r.error());
            if (r->size() != n) return make_error(ErrorCode::ParseError, "glTF TEXCOORD_0 count differs.");
            uv = std::move(*r);
        }
        std::vector<u32> idx;
        if (prim.indicesAccessor) {
            auto r = read_accessor<u32>(a, *prim.indicesAccessor, fastgltf::AccessorType::Scalar);
            if (!r) return std::unexpected(r.error());
            idx = std::move(*r);
        } else {
            idx.resize(n);
            for (usize i = 0; i < n; ++i) idx[i] = static_cast<u32>(i);
        }
        const u32 base = static_cast<u32>(out.positions.size());
        if (uv.empty() || out.uvs.size() != out.positions.size()) {
            out.uvs.clear(); // only when every primitive has them
        } else {
            out.uvs.insert(out.uvs.end(), uv.begin(), uv.end());
        }
        for (const u32 i : idx) {
            if (i >= n) return make_error(ErrorCode::ParseError, "glTF index out of range.");
            out.indices.push_back(base + i);
        }
        if (nrm.empty()) { // area-weighted face normals
            nrm.assign(n, Vec3(0.0f));
            for (usize t = 0; t + 2 < idx.size(); t += 3) {
                const Vec3 f = glm::cross((*pos)[idx[t + 1]] - (*pos)[idx[t]], (*pos)[idx[t + 2]] - (*pos)[idx[t]]);
                for (usize k = 0; k < 3; ++k) nrm[idx[t + k]] += f;
            }
        }
        for (usize i = 0; i < n; ++i) {
            // Same rule as render::normalize_skin_weights: finite, >= 0, not all zero; then / sum.
            const Vec4 w = (*wgt)[i];
            const f32 sum = w.x + w.y + w.z + w.w;
            const bool valid = std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.z) && std::isfinite(w.w) &&
                               w.x >= 0.0f && w.y >= 0.0f && w.z >= 0.0f && w.w >= 0.0f && std::isfinite(sum);
            if (!valid || !(sum > kMinWeightSum)) {
                return make_error(ErrorCode::ParseError, "Skinned glTF vertex " + std::to_string(i) +
                                                             " has NaN, negative or all-zero WEIGHTS_0.");
            }
            const glm::u16vec4 j = (*jnt)[i];
            out.positions.push_back((*pos)[i]);
            const f32 nl = glm::length(nrm[i]);
            out.normals.push_back(nl > 1e-12f ? nrm[i] / nl : Vec3(0.0f, 1.0f, 0.0f));
            out.joints.push_back({j.x, j.y, j.z, j.w});
            out.weights.push_back(w / sum);
        }
    }
    return out;
}

} // namespace

std::vector<std::string> joint_names(std::span<const JointDesc> joints) {
    std::vector<std::string> out;
    out.reserve(joints.size());
    for (const auto& j : joints) out.push_back(j.name);
    return out;
}

i32 find_joint(std::span<const JointDesc> joints, std::string_view name) noexcept {
    for (usize i = 0; i < joints.size(); ++i) {
        if (joints[i].name == name) return static_cast<i32>(i);
    }
    return -1;
}

Result<GltfRig> load_gltf_rig(const std::string& path, const GltfRigOptions& options) {
    const auto fs_path = path_from_utf8(path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(fs_path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "glTF file not found: " + path);
    }
    auto data = fastgltf::GltfDataBuffer::FromPath(fs_path);
    if (data.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::IoError, "Failed to read glTF: " + path,
                          std::string(fastgltf::getErrorMessage(data.error())));
    }
    fastgltf::Parser parser;
    auto loaded = parser.loadGltf(data.get(), fs_path.has_parent_path() ? fs_path.parent_path() : std::filesystem::path("."),
                                  fastgltf::Options::LoadExternalBuffers);
    if (loaded.error() != fastgltf::Error::None) {
        return make_error(ErrorCode::ParseError, "Failed to parse glTF: " + path,
                          std::string(fastgltf::getErrorMessage(loaded.error())));
    }
    const fastgltf::Asset& a = loaded.get();
    if (const auto v = fastgltf::validate(a); v != fastgltf::Error::None) {
        return make_error(ErrorCode::SchemaValidationError, "Invalid glTF: " + path, std::string(fastgltf::getErrorMessage(v)));
    }
    if (options.skin_index >= a.skins.size()) {
        return make_error(ErrorCode::NotFound, "glTF has no skin #" + std::to_string(options.skin_index) + ": " + path);
    }
    const fastgltf::Skin& skin = a.skins[options.skin_index];
    const usize n = skin.joints.size();
    if (n == 0) return make_error(ErrorCode::InvalidArgument, "glTF skin has no joints.");

    GltfRig rig{.source_path = path};
    std::vector<i32> node_to_joint(a.nodes.size(), -1);
    for (usize j = 0; j < n; ++j) {
        if (skin.joints[j] >= a.nodes.size() || node_to_joint[skin.joints[j]] >= 0) {
            return make_error(ErrorCode::ParseError, "glTF skin joint index is invalid or repeated.");
        }
        node_to_joint[skin.joints[j]] = static_cast<i32>(j);
    }
    const auto parents = node_parents(a);
    i32 root_joint = -1;
    Trs root_fold;
    for (usize j = 0; j < n; ++j) {
        const usize node = skin.joints[j];
        const Trs local = node_trs(a.nodes[node]);
        JointDesc d{.name = a.nodes[node].name.empty() ? "joint_" + std::to_string(j) : std::string(a.nodes[node].name),
                    .translation = local.t, .rotation = local.r, .scale = local.s};
        // Nearest ancestor that is a joint; non-joint ancestors are folded into a root joint.
        Trs fold;
        i64 p = parents[node];
        while (p >= 0 && node_to_joint[static_cast<usize>(p)] < 0) {
            fold = compose(node_trs(a.nodes[static_cast<usize>(p)]), fold);
            p = parents[static_cast<usize>(p)];
        }
        if (p >= 0) {
            d.parent = node_to_joint[static_cast<usize>(p)];
        } else {
            if (root_joint >= 0) return make_error(ErrorCode::UnsupportedFeature, "glTF skin has more than one root joint.");
            root_joint = static_cast<i32>(j);
            root_fold = fold;
            const Trs folded = compose(fold, local);
            d.translation = folded.t;
            d.rotation = folded.r;
            d.scale = folded.s;
        }
        rig.skin.joints.push_back(std::move(d));
    }
    if (skin.inverseBindMatrices) {
        auto m = read_accessor<Mat4>(a, *skin.inverseBindMatrices, fastgltf::AccessorType::Mat4);
        if (!m) return std::unexpected(m.error());
        if (m->size() != n) return make_error(ErrorCode::ParseError, "inverseBindMatrices count differs from joints.");
        rig.skin.inverse_bind_matrices = std::move(*m);
    }
    for (const auto& anim : a.animations) {
        auto clip = read_clip(a, anim, node_to_joint, root_fold, root_joint, n, rig.ignored_channels);
        if (!clip) return std::unexpected(clip.error());
        if (clip->name.empty()) clip->name = "clip_" + std::to_string(rig.clips.size());
        rig.clips.push_back(std::move(*clip));
    }
    if (options.load_meshes) {
        std::vector<bool> done(a.meshes.size(), false);
        for (const auto& node : a.nodes) {
            if (!node.meshIndex || !node.skinIndex || *node.skinIndex != options.skin_index ||
                *node.meshIndex >= a.meshes.size() || done[*node.meshIndex]) {
                continue;
            }
            done[*node.meshIndex] = true;
            auto mesh = read_mesh(a, a.meshes[*node.meshIndex]);
            if (!mesh) return std::unexpected(mesh.error());
            for (const auto& j : mesh->joints) {
                if (std::ranges::any_of(j, [n](u32 v) { return v >= n; })) {
                    return make_error(ErrorCode::ParseError, "JOINTS_0 references a joint past the skin.");
                }
            }
            rig.meshes.push_back(std::move(*mesh));
        }
    }
    return rig;
}

Result<void> skin_vertices_lbs(std::span<const Mat4> palette, const SkinnedMeshData& mesh,
                               std::vector<Vec3>& out_positions, std::vector<Vec3>* out_normals) {
    const usize n = mesh.positions.size();
    if (mesh.joints.size() != n || mesh.weights.size() != n || (out_normals && mesh.normals.size() != n)) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh attribute counts differ.");
    }
    out_positions.resize(n);
    if (out_normals) out_normals->resize(n);
    for (usize i = 0; i < n; ++i) {
        Mat4 m(0.0f);
        for (int k = 0; k < 4; ++k) {
            const u32 j = mesh.joints[i][static_cast<usize>(k)];
            const f32 w = mesh.weights[i][k];
            if (w == 0.0f) continue;
            if (j >= palette.size()) return make_error(ErrorCode::InvalidArgument, "Joint index past the palette.");
            m += palette[j] * w;
        }
        out_positions[i] = Vec3(m * Vec4(mesh.positions[i], 1.0f));
        if (out_normals) {
            const Vec3 nn = Mat3(m) * mesh.normals[i];
            const f32 l = glm::length(nn);
            (*out_normals)[i] = l > 1e-12f ? nn / l : Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    return {};
}

} // namespace yr::animation
