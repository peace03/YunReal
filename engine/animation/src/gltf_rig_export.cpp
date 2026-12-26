// glTF 2.0 writer for one skin + skinned mesh + clips (the auto rig / weight edit output).

#include "yunreal/animation/gltf_rig_export.hpp"

#include "yunreal/animation/skin_weight_edit.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <string_view>
#include <cctype>
#include <type_traits>

namespace yr::animation {

namespace {

constexpr u32 kFloat = 5126;
constexpr u32 kU16 = 5123;
constexpr u32 kU32 = 5125;

struct BufferBuilder {
    std::string data;
    std::string views;
    std::string accessors;
    u32 view_count = 0;
    u32 accessor_count = 0;

    template <class T>
    u32 add(std::span<const T> items, usize components, u32 comp_type, std::string_view type, i32 target,
            std::string_view minmax = {}) {
        while (data.size() % 4) data.push_back('\0');
        const usize offset = data.size();
        const usize bytes = items.size_bytes();
        data.resize(offset + bytes);
        if (bytes) std::memcpy(data.data() + offset, items.data(), bytes);
        views += std::format("{}{{\"buffer\":0,\"byteOffset\":{},\"byteLength\":{}{}}}", view_count ? "," : "", offset, bytes,
                             target ? std::format(",\"target\":{}", target) : std::string());
        const usize count = components ? bytes / (components * (comp_type == kU16 ? 2u : 4u)) : 0;
        accessors += std::format("{}{{\"bufferView\":{},\"componentType\":{},\"count\":{},\"type\":\"{}\"{}}}",
                                 accessor_count ? "," : "", view_count, comp_type, count, type, minmax);
        ++view_count;
        return accessor_count++;
    }
};

[[nodiscard]] std::string num(f32 v) { return std::format("{}", v); }

[[nodiscard]] std::string base64(std::string_view in) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (usize i = 0; i < in.size(); i += 3) {
        const u32 b0 = static_cast<u8>(in[i]);
        const u32 b1 = i + 1 < in.size() ? static_cast<u8>(in[i + 1]) : 0u;
        const u32 b2 = i + 2 < in.size() ? static_cast<u8>(in[i + 2]) : 0u;
        const u32 v = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kAlphabet[(v >> 18) & 63]);
        out.push_back(kAlphabet[(v >> 12) & 63]);
        out.push_back(i + 1 < in.size() ? kAlphabet[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < in.size() ? kAlphabet[v & 63] : '=');
    }
    return out;
}

[[nodiscard]] bool finite3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

[[nodiscard]] Result<std::vector<Mat4>> rest_model(const std::vector<JointDesc>& joints) {
    const usize n = joints.size();
    std::vector<Mat4> model(n);
    std::vector<u8> done(n, 0);
    for (usize pass = 0; pass < n; ++pass) {
        for (usize j = 0; j < n; ++j) {
            const i32 p = joints[j].parent;
            if (done[j] || (p >= 0 && !done[static_cast<usize>(p)])) continue;
            const Mat4 local = glm::translate(Mat4(1.0f), joints[j].translation) * glm::mat4_cast(joints[j].rotation) *
                               glm::scale(Mat4(1.0f), joints[j].scale);
            model[j] = p >= 0 ? model[static_cast<usize>(p)] * local : local;
            done[j] = 1;
        }
    }
    if (std::ranges::count(done, u8{0}) != 0) return make_error(ErrorCode::InvalidArgument, "Joint hierarchy has a cycle.");
    return model;
}

[[nodiscard]] Result<void> validate(const GltfRigExport& r) {
    const usize n = r.joints.size();
    if (n == 0 || n > kMaxRigJoints) return make_error(ErrorCode::InvalidArgument, "glTF export needs 1..1024 joints.");
    if (!r.inverse_bind.empty() && r.inverse_bind.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "inverse_bind count differs from the joint count.");
    }
    usize roots = 0;
    for (usize j = 0; j < n; ++j) {
        const auto& d = r.joints[j];
        if (d.parent < -1 || d.parent >= static_cast<i32>(n) || d.parent == static_cast<i32>(j)) {
            return make_error(ErrorCode::InvalidArgument, "Joint " + d.name + " has an invalid parent.");
        }
        roots += d.parent < 0 ? 1u : 0u;
        if (!finite3(d.translation) || !finite3(d.scale) || !std::isfinite(d.rotation.w) || !std::isfinite(d.rotation.x) ||
            !std::isfinite(d.rotation.y) || !std::isfinite(d.rotation.z)) {
            return make_error(ErrorCode::InvalidArgument, "Joint " + d.name + " has a non-finite rest pose.");
        }
    }
    if (roots != 1) return make_error(ErrorCode::InvalidArgument, "glTF export needs exactly one root joint.");
    const auto& m = r.mesh;
    const usize v = m.positions.size();
    if (v == 0 || v > kMaxRigVertices || m.joints.size() != v || m.weights.size() != v ||
        (!m.normals.empty() && m.normals.size() != v) || (!m.uvs.empty() && m.uvs.size() != v)) {
        return make_error(ErrorCode::InvalidArgument, "glTF export mesh: 1..2^20 vertices with matching attributes.");
    }
    if (m.indices.empty() || m.indices.size() % 3 != 0 || m.indices.size() / 3 > kMaxRigTriangles) {
        return make_error(ErrorCode::InvalidArgument, "glTF export mesh: indices must form 1..2^21 triangles.");
    }
    for (const u32 i : m.indices) {
        if (i >= v) return make_error(ErrorCode::InvalidArgument, "glTF export mesh: index out of range.");
    }
    for (usize i = 0; i < v; ++i) {
        if (!finite3(m.positions[i])) return make_error(ErrorCode::InvalidArgument, "glTF export mesh: non-finite position.");
        for (int k = 0; k < 4; ++k) {
            if (!std::isfinite(m.weights[i][k]) || m.weights[i][k] < 0.0f) {
                return make_error(ErrorCode::InvalidArgument, "glTF export mesh: NaN or negative weight at vertex " + std::to_string(i));
            }
            if (m.joints[i][static_cast<usize>(k)] >= n) {
                return make_error(ErrorCode::InvalidArgument, "glTF export mesh: joint index past the skin at vertex " + std::to_string(i));
            }
        }
    }
    for (const auto& c : r.clips) {
        if (c.tracks.size() != n) return make_error(ErrorCode::InvalidArgument, "Clip " + c.name + " needs one track per joint.");
        const auto increasing = [](const auto& keys) {
            for (usize k = 0; k < keys.size(); ++k) {
                if (!std::isfinite(keys[k].time) || (k && !(keys[k].time > keys[k - 1].time))) return false;
            }
            return true;
        };
        for (const auto& t : c.tracks) {
            if (!increasing(t.translations) || !increasing(t.rotations) || !increasing(t.scales)) {
                return make_error(ErrorCode::InvalidArgument, "Clip " + c.name + " key times must be finite and strictly increasing.");
            }
        }
    }
    return {};
}

[[nodiscard]] std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (const char ch : s) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (static_cast<u8>(ch) < 0x20) {
            out += std::format("\\u{:04x}", static_cast<u32>(static_cast<u8>(ch)));
        } else {
            out.push_back(ch);
        }
    }
    return out + "\"";
}

} // namespace

Result<std::string> encode_gltf_rig(const GltfRigExport& r, bool binary) {
    if (auto v = validate(r); !v) return std::unexpected(v.error());
    const usize n = r.joints.size();
    const auto& m = r.mesh;
    std::vector<Mat4> ibm = r.inverse_bind;
    if (ibm.empty()) {
        auto model = rest_model(r.joints);
        if (!model) return std::unexpected(model.error());
        for (const Mat4& x : *model) ibm.push_back(glm::inverse(x));
    }
    std::vector<Vec3> normals = m.normals;
    if (normals.empty()) {
        normals.assign(m.positions.size(), Vec3(0.0f));
        for (usize t = 0; t + 2 < m.indices.size(); t += 3) {
            const Vec3 f = glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]],
                                      m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]);
            for (usize k = 0; k < 3; ++k) normals[m.indices[t + k]] += f;
        }
    }
    for (Vec3& nn : normals) {
        const f32 l = glm::length(nn);
        nn = l > 1e-12f && std::isfinite(l) ? nn / l : Vec3(0.0f, 1.0f, 0.0f);
    }
    std::vector<u16> joints16;
    joints16.reserve(m.joints.size() * 4);
    for (const auto& j : m.joints) {
        for (const u32 x : j) joints16.push_back(static_cast<u16>(x));
    }
    Vec3 lo(std::numeric_limits<f32>::max()), hi(-std::numeric_limits<f32>::max());
    for (const Vec3& p : m.positions) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    BufferBuilder buf;
    const u32 a_pos = buf.add(std::span<const Vec3>(m.positions), 3, kFloat, "VEC3", 34962,
                              std::format(",\"min\":[{},{},{}],\"max\":[{},{},{}]", num(lo.x), num(lo.y), num(lo.z), num(hi.x), num(hi.y), num(hi.z)));
    const u32 a_nrm = buf.add(std::span<const Vec3>(normals), 3, kFloat, "VEC3", 34962);
    const u32 a_jnt = buf.add(std::span<const u16>(joints16), 4, kU16, "VEC4", 34962);
    const u32 a_wgt = buf.add(std::span<const Vec4>(m.weights), 4, kFloat, "VEC4", 34962);
    const u32 a_idx = buf.add(std::span<const u32>(m.indices), 1, kU32, "SCALAR", 34963);
    const u32 a_ibm = buf.add(std::span<const Mat4>(ibm), 16, kFloat, "MAT4", 0);
    std::string uv_attribute;
    if (!m.uvs.empty()) {
        uv_attribute = std::format(",\"TEXCOORD_0\":{}", buf.add(std::span<const Vec2>(m.uvs), 2, kFloat, "VEC2", 34962));
    }

    std::string animations;
    for (usize ci = 0; ci < r.clips.size(); ++ci) {
        const ClipDesc& c = r.clips[ci];
        std::string samplers, channels;
        u32 count = 0;
        const auto channel = [&](const auto& keys, usize node, std::string_view path, usize components, std::string_view type) {
            if (keys.empty()) return;
            std::vector<f32> times;
            std::vector<f32> values;
            for (const auto& k : keys) {
                times.push_back(k.time);
                if constexpr (std::is_same_v<std::decay_t<decltype(k.value)>, Quat>) {
                    values.insert(values.end(), {k.value.x, k.value.y, k.value.z, k.value.w});
                } else {
                    values.insert(values.end(), {k.value.x, k.value.y, k.value.z});
                }
            }
            const u32 a_t = buf.add(std::span<const f32>(times), 1, kFloat, "SCALAR", 0,
                                    std::format(",\"min\":[{}],\"max\":[{}]", num(times.front()), num(times.back())));
            const u32 a_v = buf.add(std::span<const f32>(values), components, kFloat, type, 0);
            samplers += std::format("{}{{\"input\":{},\"output\":{},\"interpolation\":\"LINEAR\"}}", count ? "," : "", a_t, a_v);
            channels += std::format("{}{{\"sampler\":{},\"target\":{{\"node\":{},\"path\":\"{}\"}}}}", count ? "," : "", count,
                                    node, path);
            ++count;
        };
        for (usize j = 0; j < n; ++j) {
            channel(c.tracks[j].translations, j, "translation", 3, "VEC3");
            channel(c.tracks[j].rotations, j, "rotation", 4, "VEC4");
            channel(c.tracks[j].scales, j, "scale", 3, "VEC3");
        }
        if (count == 0) continue;
        animations += std::format("{}{{\"name\":{},\"samplers\":[{}],\"channels\":[{}]}}", animations.empty() ? "" : ",",
                                  json_string(c.name.empty() ? "clip_" + std::to_string(ci) : c.name), samplers, channels);
    }

    std::string nodes;
    std::string roots;
    for (usize j = 0; j < n; ++j) {
        const JointDesc& d = r.joints[j];
        std::string kids;
        for (usize k = 0; k < n; ++k) {
            if (r.joints[k].parent == static_cast<i32>(j)) kids += (kids.empty() ? "" : ",") + std::to_string(k);
        }
        nodes += std::format("{}{{\"name\":{},\"translation\":[{},{},{}],\"rotation\":[{},{},{},{}],\"scale\":[{},{},{}]{}}}",
                             j ? "," : "", json_string(d.name.empty() ? "joint_" + std::to_string(j) : d.name), num(d.translation.x),
                             num(d.translation.y), num(d.translation.z), num(d.rotation.x), num(d.rotation.y), num(d.rotation.z),
                             num(d.rotation.w), num(d.scale.x), num(d.scale.y), num(d.scale.z),
                             kids.empty() ? std::string() : ",\"children\":[" + kids + "]");
        if (d.parent < 0) roots += std::to_string(j) + ",";
    }
    const std::string mesh_name = json_string(m.name.empty() ? r.name : m.name);
    nodes += std::format(",{{\"name\":{},\"mesh\":0,\"skin\":0}}", mesh_name);
    std::string joint_list;
    for (usize j = 0; j < n; ++j) joint_list += (j ? "," : "") + std::to_string(j);
    while (buf.data.size() % 4) buf.data.push_back('\0');
    const std::string buffer = binary ? std::format("{{\"byteLength\":{}}}", buf.data.size())
                                      : std::format("{{\"byteLength\":{},\"uri\":\"data:application/octet-stream;base64,{}\"}}",
                                                    buf.data.size(), base64(buf.data));
    std::string json = std::format(
        "{{\"asset\":{{\"version\":\"2.0\",\"generator\":{}}},\"scene\":0,\"scenes\":[{{\"nodes\":[{}{}]}}],"
        "\"nodes\":[{}],\"meshes\":[{{\"name\":{},\"primitives\":[{{\"attributes\":{{\"POSITION\":{},\"NORMAL\":{},"
        "\"JOINTS_0\":{},\"WEIGHTS_0\":{}{}}},\"indices\":{},\"material\":0}}]}}],"
        "\"materials\":[{{\"name\":{},\"pbrMetallicRoughness\":{{\"baseColorFactor\":[{},{},{},{}],\"metallicFactor\":0,"
        "\"roughnessFactor\":0.7}}}}],\"skins\":[{{\"name\":{},\"joints\":[{}],\"inverseBindMatrices\":{}}}],"
        "{}\"buffers\":[{}],\"bufferViews\":[{}],\"accessors\":[{}]}}",
        json_string(r.generator), roots, n, nodes, mesh_name, a_pos, a_nrm, a_jnt, a_wgt, uv_attribute, a_idx, json_string(r.name + "_skin"),
        num(r.base_color[0]), num(r.base_color[1]), num(r.base_color[2]), num(r.base_color[3]), json_string(r.name), joint_list,
        a_ibm, animations.empty() ? std::string() : "\"animations\":[" + animations + "],", buffer, buf.views, buf.accessors);
    if (!binary) return json + "\n";
    while (json.size() % 4) json.push_back(' ');
    const auto u32le = [](std::string& out, u32 v) {
        for (int k = 0; k < 4; ++k) out.push_back(static_cast<char>((v >> (8 * k)) & 0xFFu));
    };
    const usize total = 12 + 8 + json.size() + 8 + buf.data.size();
    if (total > std::numeric_limits<u32>::max()) return make_error(ErrorCode::InvalidArgument, "glTF export exceeds 4 GiB.");
    std::string glb;
    glb.reserve(total);
    u32le(glb, 0x46546C67u);
    u32le(glb, 2);
    u32le(glb, static_cast<u32>(total));
    u32le(glb, static_cast<u32>(json.size()));
    u32le(glb, 0x4E4F534Au);
    glb += json;
    u32le(glb, static_cast<u32>(buf.data.size()));
    u32le(glb, 0x004E4942u);
    glb += buf.data;
    return glb;
}

Result<void> write_gltf_rig(const std::string& path, const GltfRigExport& rig) {
    const std::filesystem::path p(std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::string ext = p.extension().string();
    std::ranges::transform(ext, ext.begin(), [](char ch) { return static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); });
    auto bytes = encode_gltf_rig(rig, ext == ".glb");
    if (!bytes) return std::unexpected(bytes.error());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return make_error(ErrorCode::IoError, "Failed to open for writing: " + path);
    out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
    if (!out) return make_error(ErrorCode::IoError, "Failed to write: " + path);
    return {};
}

} // namespace yr::animation
