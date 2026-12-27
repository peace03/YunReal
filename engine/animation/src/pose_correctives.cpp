// Phase J-2b pose correctives: file format, evaluation and the corrected bind surface.
// Network layout after facebookresearch/MHR v1.2.2 (Apache-2.0, see THIRD_PARTY_LICENSES.md).

#include "yunreal/animation/pose_correctives.hpp"

#include <glm/gtc/quaternion.hpp>

#include <xmmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <array>

namespace yr::animation {

namespace {

constexpr std::array<char, 4> kMagic{'Y', 'R', 'P', 'C'};
constexpr u32 kVersion = 1;
constexpr u32 kMaxSlots = 1024, kMaxUnits = 1u << 16, kMaxLinks = 1u << 22, kMaxEntries = 1u << 25, kMaxVertices = 1u << 21;
static_assert(sizeof(Vec3) == 12);

struct SlotFile {
    u32 kind;
    i32 joint, parent, source;
    f32 factor;
    std::array<f32, 4> a, b; ///< xyzw
};
static_assert(sizeof(SlotFile) == 52);

[[nodiscard]] std::filesystem::path from_utf8(const std::string& s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] Mat3 rotation_of(const Mat4& m) noexcept {
    Mat3 r(m);
    for (int c = 0; c < 3; ++c) {
        const f32 l = glm::length(r[c]);
        if (l > 1e-12f) r[c] /= l;
    }
    return r;
}

[[nodiscard]] Mat3 roll_x(f32 t) noexcept {
    const f32 c = std::cos(t), s = std::sin(t);
    return Mat3(Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, c, s), Vec3(0.0f, -s, c));
}

[[nodiscard]] f32 wrap_pi(f32 a) noexcept {
    constexpr f32 kPi = 3.14159265358979f;
    a = std::remainder(a, 2.0f * kPi);
    return a;
}

/// Roll about x of R = Rz Ry Rx; fades to the swing-twist angle near the singularity at ry = 90 deg.
[[nodiscard]] f32 roll_of(const Mat3& e) noexcept {
    const f32 yz = e[1][2], zz = e[2][2]; // rows 2 of columns 1 and 2
    const f32 c = std::hypot(yz, zz);
    const f32 swing_twist = wrap_pi(2.0f * std::atan2(yz - e[2][1], 1.0f + e[0][0] + e[1][1] + e[2][2]));
    f32 w = std::clamp((c - 0.17f) / 0.33f, 0.0f, 1.0f);
    w = w * w * (3.0f - 2.0f * w);
    return swing_twist + w * wrap_pi(std::atan2(yz, zz) - swing_twist);
}

} // namespace

Result<void> validate_pose_correctives(const PoseCorrectives& c, u32 joint_count) {
    const auto bad = [](const char* what) { return make_error(ErrorCode::InvalidArgument, std::string("Pose correctives: ") + what); };
    const usize units = c.link_begin.empty() ? 0 : c.link_begin.size() - 1;
    if (c.vertex_count == 0 || c.slots.empty() || units == 0 || c.entry_begin.size() != units + 1) return bad("empty or inconsistent sizes.");
    if (c.link_feature.size() != c.link_weight.size() || c.entry_vertex.size() != c.entry_offset.size()) return bad("array sizes differ.");
    const auto ranges = [](const std::vector<u32>& begin, usize total) {
        return begin.front() == 0 && begin.back() == total && std::ranges::is_sorted(begin);
    };
    if (!ranges(c.link_begin, c.link_feature.size()) || !ranges(c.entry_begin, c.entry_vertex.size())) return bad("ranges are not increasing.");
    for (usize i = 0; i < c.slots.size(); ++i) {
        const CorrectiveSlot& s = c.slots[i];
        const bool sourced = s.kind == CorrectiveSlot::Kind::AfterTwist || s.kind == CorrectiveSlot::Kind::Share;
        if (static_cast<u32>(s.kind) > 4u) return bad("unknown slot kind.");
        if (sourced && (s.source < 0 || s.source >= static_cast<i32>(i))) return bad("a slot's source must come before it.");
        if (s.kind != CorrectiveSlot::Kind::Share && (s.joint < 0 || s.parent < 0 || s.joint >= static_cast<i32>(joint_count) ||
                                                      s.parent >= static_cast<i32>(joint_count))) {
            return bad("slot joint out of range.");
        }
        const f32 la = glm::length(s.a), lb = glm::length(s.b);
        if (!std::isfinite(s.factor) || !(std::abs(la - 1.0f) < 1e-3f) || !(std::abs(lb - 1.0f) < 1e-3f)) return bad("slot values are not valid.");
    }
    if (std::ranges::any_of(c.link_feature, [&](u32 f) { return f >= c.slots.size() * 6; })) return bad("feature index out of range.");
    if (std::ranges::any_of(c.link_weight, [](f32 w) { return !std::isfinite(w); })) return bad("weight is not finite.");
    if (std::ranges::any_of(c.entry_vertex, [&](u32 v) { return v >= c.vertex_count; })) return bad("vertex index out of range.");
    if (std::ranges::any_of(c.entry_offset, [](const Vec3& v) { return !(glm::dot(v, v) < 1.0e8f); })) return bad("offset is not finite.");
    return {};
}

Result<PoseCorrectives> read_pose_correctives(const std::string& path) {
    std::ifstream f(from_utf8(path), std::ios::binary | std::ios::ate);
    if (!f) return make_error(ErrorCode::NotFound, "Pose correctives file not found.", path);
    const u64 size = static_cast<u64>(f.tellg());
    f.seekg(0);
    std::array<char, 4> magic{};
    std::array<u32, 6> h{}; // version, vertices, slots, units, links, entries
    f.read(magic.data(), 4);
    f.read(reinterpret_cast<char*>(h.data()), sizeof(h));
    if (!f || magic != kMagic || h[0] != kVersion) return make_error(ErrorCode::ParseError, "Not a version 1 pose correctives file.", path);
    const u64 expected = 28u + u64{h[2]} * sizeof(SlotFile) + (u64{h[3]} + 1u) * 8u + u64{h[4]} * 8u + u64{h[5]} * 16u;
    if (h[1] > kMaxVertices || h[2] > kMaxSlots || h[3] > kMaxUnits || h[4] > kMaxLinks || h[5] > kMaxEntries || size != expected) {
        return make_error(ErrorCode::ParseError, "Pose correctives file size does not match its header.", path);
    }
    PoseCorrectives c{.vertex_count = h[1]};
    std::vector<SlotFile> slots(h[2]);
    const auto read = [&](auto& v, usize n) {
        v.resize(n);
        f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(n * sizeof(v[0])));
    };
    read(slots, h[2]);
    read(c.link_begin, usize{h[3]} + 1);
    read(c.link_feature, h[4]);
    read(c.link_weight, h[4]);
    read(c.entry_begin, usize{h[3]} + 1);
    read(c.entry_vertex, h[5]);
    read(c.entry_offset, h[5]);
    if (!f) return make_error(ErrorCode::IoError, "Cannot read the pose correctives file.", path);
    for (const SlotFile& s : slots) {
        c.slots.push_back({.kind = static_cast<CorrectiveSlot::Kind>(s.kind), .joint = s.joint, .parent = s.parent, .source = s.source,
                           .factor = s.factor, .a = Quat(s.a[3], s.a[0], s.a[1], s.a[2]), .b = Quat(s.b[3], s.b[0], s.b[1], s.b[2])});
    }
    return c;
}

Result<void> write_pose_correctives(const std::string& path, const PoseCorrectives& c) {
    std::ofstream f(from_utf8(path), std::ios::binary | std::ios::trunc);
    if (!f) return make_error(ErrorCode::IoError, "Cannot write the pose correctives file.", path);
    const std::array<u32, 6> h{kVersion, c.vertex_count, static_cast<u32>(c.slots.size()), static_cast<u32>(c.link_begin.size() - 1),
                               static_cast<u32>(c.link_feature.size()), static_cast<u32>(c.entry_vertex.size())};
    f.write(kMagic.data(), 4);
    const auto write = [&](const auto& v) {
        f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(v[0])));
    };
    write(h);
    std::vector<SlotFile> slots;
    for (const CorrectiveSlot& s : c.slots) {
        slots.push_back({static_cast<u32>(s.kind), s.joint, s.parent, s.source, s.factor, {s.a.x, s.a.y, s.a.z, s.a.w}, {s.b.x, s.b.y, s.b.z, s.b.w}});
    }
    write(slots);
    write(c.link_begin);
    write(c.link_feature);
    write(c.link_weight);
    write(c.entry_begin);
    write(c.entry_vertex);
    write(c.entry_offset);
    if (!f) return make_error(ErrorCode::IoError, "Cannot write the pose correctives file.", path);
    return {};
}

void append_vertex_copies(PoseCorrectives& c, std::span<const u32> copy_of) {
    std::vector<std::vector<u32>> copies(c.vertex_count);
    for (usize i = 0; i < copy_of.size(); ++i) copies[copy_of[i]].push_back(c.vertex_count + static_cast<u32>(i));
    PoseCorrectives out = c;
    out.vertex_count += static_cast<u32>(copy_of.size());
    out.entry_vertex.clear();
    out.entry_offset.clear();
    for (usize u = 0; u + 1 < c.entry_begin.size(); ++u) {
        out.entry_begin[u] = static_cast<u32>(out.entry_vertex.size());
        for (u32 e = c.entry_begin[u]; e < c.entry_begin[u + 1]; ++e) {
            out.entry_vertex.push_back(c.entry_vertex[e]);
            out.entry_offset.push_back(c.entry_offset[e]);
            for (const u32 v : copies[c.entry_vertex[e]]) {
                out.entry_vertex.push_back(v);
                out.entry_offset.push_back(c.entry_offset[e]);
            }
        }
    }
    out.entry_begin.back() = static_cast<u32>(out.entry_vertex.size());
    c = std::move(out);
}

void append_vertex_blends(PoseCorrectives& c, std::span<const std::array<u32, 2>> parents) {
    const u32 first = c.vertex_count;
    PoseCorrectives out = c;
    out.vertex_count += static_cast<u32>(parents.size());
    out.entry_vertex.clear();
    out.entry_offset.clear();
    std::vector<Vec3> offset(out.vertex_count, Vec3(0.0f)); // of the unit at hand
    std::vector<u8> moved(out.vertex_count, 0);
    std::vector<u32> touched;
    for (usize u = 0; u + 1 < c.entry_begin.size(); ++u) {
        out.entry_begin[u] = static_cast<u32>(out.entry_vertex.size());
        const auto put = [&](u32 v, const Vec3& d) {
            offset[v] = d;
            moved[v] = 1;
            touched.push_back(v);
            out.entry_vertex.push_back(v);
            out.entry_offset.push_back(d);
        };
        for (u32 e = c.entry_begin[u]; e < c.entry_begin[u + 1]; ++e) put(c.entry_vertex[e], c.entry_offset[e]);
        for (usize i = 0; i < parents.size(); ++i) {
            const auto [a, b] = parents[i];
            if (moved[a] != 0 || moved[b] != 0) put(first + static_cast<u32>(i), 0.5f * (offset[a] + offset[b]));
        }
        for (const u32 v : touched) {
            offset[v] = Vec3(0.0f);
            moved[v] = 0;
        }
        touched.clear();
    }
    out.entry_begin.back() = static_cast<u32>(out.entry_vertex.size());
    c = std::move(out);
}

CorrectiveStats evaluate_pose_correctives(const PoseCorrectives& c, std::span<const Mat4> palette, std::span<Vec3> offsets,
                                          CorrectiveScratch& scratch) {
    scratch.rotations.resize(c.slots.size());
    scratch.features.resize(c.slots.size() * 6);
    for (usize i = 0; i < c.slots.size(); ++i) {
        const CorrectiveSlot& s = c.slots[i];
        Mat3& e = scratch.rotations[i];
        if (s.kind == CorrectiveSlot::Kind::Share) {
            e = roll_x(s.factor * roll_of(scratch.rotations[static_cast<usize>(s.source)]));
        } else {
            const Mat3 rel = glm::transpose(rotation_of(palette[static_cast<usize>(s.parent)])) * rotation_of(palette[static_cast<usize>(s.joint)]);
            e = glm::mat3_cast(glm::conjugate(s.a)) * rel * glm::mat3_cast(s.b);
        }
        if (s.kind == CorrectiveSlot::Kind::Hinge) {
            const f32 sign = s.factor != 0.0f ? s.factor : (e[0][1] >= 0.0f ? 1.0f : -1.0f);
            const f32 t = std::acos(std::clamp(e[0][0], -1.0f, 1.0f)) * sign;
            const f32 ct = std::cos(t), st = std::sin(t);
            e = Mat3(Vec3(ct, st, 0.0f), Vec3(-st, ct, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
        } else if (s.kind == CorrectiveSlot::Kind::Twist) { // R = Rx Rz Ry: the roll reads straight from the second column
            e = roll_x(std::atan2(e[1][2], e[1][1]));
        } else if (s.kind == CorrectiveSlot::Kind::AfterTwist) {
            e = glm::transpose(scratch.rotations[static_cast<usize>(s.source)]) * e;
        }
        f32* f = scratch.features.data() + i * 6;
        for (int k = 0; k < 3; ++k) {
            f[k] = e[0][k];
            f[3 + k] = e[1][k];
        }
        f[0] -= 1.0f;
        f[4] -= 1.0f;
    }
    CorrectiveStats stats;
    scratch.sums.assign(offsets.size() * 4, 0.0f);
    f32* sums = scratch.sums.data();
    for (usize u = 0; u + 1 < c.link_begin.size(); ++u) {
        f32 h = 0.0f;
        for (u32 l = c.link_begin[u]; l < c.link_begin[u + 1]; ++l) h += c.link_weight[l] * scratch.features[c.link_feature[l]];
        if (!(h > 1e-4f)) continue;
        ++stats.active_units;
        u32 e = c.entry_begin[u];
        const u32 end = c.entry_begin[u + 1];
        // Four lanes at once; the fourth reads the next entry's x and is never used, so the very last entry is scalar.
        const u32 wide = (std::min)(end, static_cast<u32>(c.entry_offset.size()) - 1u);
        const __m128 hh = _mm_set1_ps(h);
        for (; e < wide; ++e) {
            f32* s = sums + usize{c.entry_vertex[e]} * 4;
            _mm_storeu_ps(s, _mm_add_ps(_mm_loadu_ps(s), _mm_mul_ps(_mm_loadu_ps(&c.entry_offset[e].x), hh)));
        }
        for (; e < end; ++e) {
            for (int k = 0; k < 3; ++k) sums[usize{c.entry_vertex[e]} * 4 + static_cast<usize>(k)] += c.entry_offset[e][k] * h;
        }
    }
    f32 longest = 0.0f;
    for (usize i = 0; i < offsets.size(); ++i) {
        offsets[i] = Vec3(sums[i * 4], sums[i * 4 + 1], sums[i * 4 + 2]);
        longest = (std::max)(longest, glm::dot(offsets[i], offsets[i]));
    }
    stats.max_offset_m = std::sqrt(longest);
    return stats;
}

CorrectedSurface::CorrectedSurface(const SkinnedMeshData& mesh) : shared_(mesh.positions.size()) {
    std::map<std::array<f32, 6>, u32> first;
    for (usize i = 0; i < shared_.size(); ++i) {
        const Vec3 &p = mesh.positions[i], &n = mesh.normals[i];
        shared_[i] = first.emplace(std::array<f32, 6>{p.x, p.y, p.z, n.x, n.y, n.z}, static_cast<u32>(i)).first->second;
    }
}

void CorrectedSurface::update(const SkinnedMeshData& mesh, std::span<const Vec3> offsets, f32 weight, std::vector<Vec3>& positions,
                              std::vector<Vec3>& normals) const {
    const usize n = mesh.positions.size();
    positions.resize(n);
    for (usize i = 0; i < n; ++i) positions[i] = mesh.positions[i] + offsets[i] * weight;
    normals.assign(n, Vec3(0.0f));
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const u32 a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
        const Vec3 f = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
        normals[shared_[a]] += f;
        normals[shared_[b]] += f;
        normals[shared_[c]] += f;
    }
    for (usize i = 0; i < n; ++i) { // a shared vertex precedes its copies
        if (shared_[i] != i) {
            normals[i] = normals[shared_[i]];
            continue;
        }
        const f32 l = glm::length(normals[i]);
        normals[i] = l > 1e-12f ? normals[i] / l : mesh.normals[i];
    }
}

} // namespace yr::animation
