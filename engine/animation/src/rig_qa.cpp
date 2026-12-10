// Rig QA: extreme-pose stress test of a skinned mesh (candy-wrapper twist loss, foreign branch
// drag, weight spikes). Pure functions over the bind-space mesh; nothing is written.
//
// One stress pose rotates the subtree of joint j rigidly by R about the joint's bind position p_j
// (palette M_b = T(p_j) R T(-p_j) for b in the subtree, identity elsewhere), so linear blend
// skinning moves vertex v by d_v = s_v (R - I)(x_v - p_j), s_v = the vertex's subtree weight.
// The analysis evaluates that closed form; rig_stress_palette() returns the same pose as a
// palette for skin_vertices_lbs / the GPU skinning path.

#include "rig_common.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <string>

namespace yr::animation {

namespace {

using namespace rig_detail;

struct StressPose {
    char kind = 't';  ///< 't' twist, 'a' / 'b' bend axis
    f32 angle_deg = 0.0f;
};

[[nodiscard]] std::string pose_name(const StressPose& p) {
    const std::string sign = p.angle_deg < 0.0f ? "-" : "+";
    const std::string mag = std::format("{}", std::abs(p.angle_deg));
    return (p.kind == 't' ? std::string("twist") : std::string("bend_") + p.kind) + sign + mag;
}

[[nodiscard]] std::optional<StressPose> parse_pose(std::string_view s) {
    StressPose p;
    if (s.starts_with("twist")) {
        s.remove_prefix(5);
    } else if (s.starts_with("bend_a") || s.starts_with("bend_b")) {
        p.kind = s[5];
        s.remove_prefix(6);
    } else {
        return std::nullopt;
    }
    if (s.empty() || (s[0] != '+' && s[0] != '-')) return std::nullopt;
    const f32 sign = s[0] == '-' ? -1.0f : 1.0f;
    s.remove_prefix(1);
    f32 v = 0.0f;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(v) || v < 0.0f || v > 360.0f) return std::nullopt;
    p.angle_deg = sign * v;
    return p;
}

[[nodiscard]] Mat3 pose_rotation(const RigTopology& topo, u32 j, const StressPose& p) {
    const Vec3 u = topo.axis[j];
    const auto [a, b] = perpendicular_axes(u);
    const Vec3 axis = p.kind == 't' ? u : (p.kind == 'a' ? a : b);
    return Mat3(glm::rotate(Mat4(1.0f), glm::radians(p.angle_deg), axis));
}

[[nodiscard]] Result<void> validate_options(const RigQaOptions& o) {
    const auto positive = [](f32 v) { return std::isfinite(v) && v > 0.0f; };
    if (o.bend_deg.size() > 8) return make_error(ErrorCode::InvalidArgument, "bend_deg holds at most 8 angles.");
    for (const f32 a : o.bend_deg) {
        if (!std::isfinite(a) || a <= 0.0f || a > 180.0f) return make_error(ErrorCode::InvalidArgument, "bend_deg angles must be in (0, 180].");
    }
    if (!std::isfinite(o.twist_deg) || o.twist_deg < 0.0f || o.twist_deg > 180.0f) {
        return make_error(ErrorCode::InvalidArgument, "twist_deg must be in [0, 180].");
    }
    if (!positive(o.twist_volume_loss_limit) || !positive(o.drag_limit_ratio) || !positive(o.near_scale) ||
        !positive(o.spike_limit) || !positive(o.spike_weight_jump) || !std::isfinite(o.min_weight) || o.min_weight < 0.0f ||
        o.min_weight >= 1.0f) {
        return make_error(ErrorCode::InvalidArgument, "Rig QA limits must be finite and positive (min_weight in [0, 1)).");
    }
    if (o.joints.size() > kMaxRigQaJointList) return make_error(ErrorCode::InvalidArgument, "joints holds at most 256 names.");
    return {};
}

struct JointRun {
    u32 j = 0;
    std::vector<u8> mask;
    std::vector<f32> s;
    f32 near = 0.0f;
};

/// Suggested falloff width in bone radii: a +-1.25 r blend stays below the twist limit and is
/// smooth enough not to read as a weight spike at 120 degree bends.
constexpr f32 kFalloffWidthRadii = 2.5f;

struct TwistWindow {
    f32 lo = 0.0f;
    f32 hi = 0.0f;
    f32 rmax = 0.0f;
};

/// Candy-wrapper region of joint j: the limb cross-section around the joint, i.e. axial
/// [-min(3 r, half the parent bone), min(3 r, bone extent)] and radial <= 1.5 r, r = the bone
/// radius. A leaf bone's extent is the 90th percentile of the axial reach of its vertices. Wide
/// parent surfaces (a chest rim around a neck) stay outside: their loss is not the limb's.
[[nodiscard]] TwistWindow twist_window(const RigTopology& topo, const SkinnedMeshData& mesh, std::span<const u32> dominant,
                                       std::span<const f32> radii, u32 j) {
    const i32 parent = topo.parent[j];
    const f32 r = radii[j] > 0.0f ? radii[j] : 0.02f * topo.model_height;
    f32 extent = topo.length[j];
    if (topo.children[j].empty()) {
        std::vector<f32> reach;
        for (usize v = 0; v < mesh.positions.size(); ++v) {
            if (dominant[v] == j) reach.push_back(glm::dot(mesh.positions[v] - topo.bind_pos[j], topo.axis[j]));
        }
        if (!reach.empty()) {
            auto at = reach.begin() + static_cast<std::ptrdiff_t>((reach.size() * 9) / 10);
            std::nth_element(reach.begin(), at, reach.end());
            extent = (std::max)(extent, *at);
        }
    }
    const f32 parent_len = parent >= 0 ? topo.length[static_cast<usize>(parent)] : extent;
    return {.lo = -(std::min)(3.0f * r, 0.5f * parent_len), .hi = (std::min)(3.0f * r, extent), .rmax = 1.5f * r};
}

/// Static weight jump: max over bones of (w_b(v) - mean of the neighbours' w_b), the weight the
/// vertex has that its neighbours lack.
void weight_jumps(const SkinnedMeshData& mesh, const MeshAdjacency& adj, std::vector<f32>& jump, std::vector<u32>& bone) {
    const usize n = mesh.positions.size();
    jump.assign(n, 0.0f);
    bone.assign(n, 0);
    WeightList acc;
    for (usize v = 0; v < n; ++v) {
        const u32 b0 = adj.offsets[v];
        const u32 b1 = adj.offsets[v + 1];
        if (b0 == b1) continue;
        acc.clear();
        for (u32 k = b0; k < b1; ++k) {
            for (const auto& e : weights_of(mesh, adj.neighbors[k])) acc.push_back(e);
        }
        for (const auto& e : weights_of(mesh, v)) acc.emplace_back(e.first, -e.second * static_cast<f32>(b1 - b0));
        std::ranges::sort(acc, [](const auto& x, const auto& y) { return x.first < y.first; });
        for (usize i = 0; i < acc.size();) {
            f32 sum = 0.0f;
            usize k = i;
            for (; k < acc.size() && acc[k].first == acc[i].first; ++k) sum += acc[k].second;
            const f32 d = -sum / static_cast<f32>(b1 - b0);
            if (d > jump[v]) {
                jump[v] = d;
                bone[v] = acc[i].first;
            }
            i = k;
        }
    }
}

} // namespace

Result<RigQaReport> analyze_rig(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                const SkinnedMeshData& mesh, const RigQaOptions& o) {
    if (auto v = validate_options(o); !v) return std::unexpected(v.error());
    auto topo_r = build_topology(joints, inverse_bind, mesh);
    if (!topo_r) return std::unexpected(topo_r.error());
    const RigTopology& topo = *topo_r;
    const usize n = mesh.positions.size();
    const MeshAdjacency adj = build_adjacency(mesh.positions, mesh.indices);
    const std::vector<f32> radii = bone_radii(topo, mesh);

    RigQaReport rep{.joint_count = static_cast<u32>(topo.joint_count), .vertex_count = static_cast<u32>(n),
                    .model_height = topo.model_height};
    std::vector<StressPose> bends;
    for (const f32 a : o.bend_deg) {
        for (const char k : {'a', 'b'}) {
            bends.push_back({k, a});
            bends.push_back({k, -a});
        }
    }
    // Stressed joints.
    std::vector<u32> stressed;
    if (!o.joints.empty()) {
        for (const auto& name : o.joints) {
            const i32 j = find_joint(joints, name);
            if (j < 0) return make_error(ErrorCode::NotFound, "Rig QA joint not in the skin: " + name);
            if (topo.parent[static_cast<usize>(j)] < 0) {
                rep.notes.push_back("root joint " + name + " is not stressed");
                continue;
            }
            stressed.push_back(static_cast<u32>(j));
        }
    } else {
        for (u32 j = 0; j < topo.joint_count; ++j) {
            if (topo.parent[j] < 0) continue;
            const auto mask = subtree_mask(topo, j);
            bool weighted = false;
            for (usize v = 0; v < n && !weighted; ++v) weighted = masked_weight(mesh, v, mask) >= (std::max)(o.min_weight, 1e-6f);
            if (weighted) stressed.push_back(j);
        }
    }
    const usize poses_per_joint = bends.size() + (o.twist_deg > 0.0f ? 1u : 0u);
    // n <= 2^20, joints <= 2^10, poses <= 33: the product fits in 64 bits.
    if (static_cast<u64>(n) * stressed.size() * (std::max<usize>)(poses_per_joint, 1) > kMaxRigQaWork) {
        return make_error(ErrorCode::InvalidArgument, "Rig QA work (vertices x stressed joints x poses) exceeds the limit.",
                          "Fix: stress fewer joints (options.joints) or fewer bend angles.");
    }
    rep.stressed_joints = static_cast<u32>(stressed.size());
    rep.poses = static_cast<u32>(stressed.size() * poses_per_joint);

    std::vector<u32> dominant(n);
    for (usize v = 0; v < n; ++v) dominant[v] = dominant_bone(mesh, v);
    std::vector<f32> jump;
    std::vector<u32> jump_bone;
    std::vector<u32> spike_candidates;
    if (o.check_spike) {
        weight_jumps(mesh, adj, jump, jump_bone);
        for (usize v = 0; v < n; ++v) {
            if (jump[v] > o.spike_weight_jump && adj.mean_edge[v] > 0.0f) spike_candidates.push_back(static_cast<u32>(v));
        }
    }
    struct SpikePeak {
        f64 value = 0.0;
        std::string pose;
        std::string joint;
    };
    std::vector<SpikePeak> spike_peak(spike_candidates.size());

    const f32 drag_limit = o.drag_limit_ratio * topo.model_height;
    std::vector<RigQaIssue> candy, drag, spikes;
    std::vector<SkinWeightEditOp> falloff_ops, isolate_ops;
    std::vector<Vec3> disp(n);
    for (const u32 j : stressed) {
        JointRun run{.j = j, .mask = subtree_mask(topo, j)};
        run.s.resize(n);
        for (usize v = 0; v < n; ++v) run.s[v] = masked_weight(mesh, v, run.mask);
        run.near = auto_near_radius(topo, radii, j, o.near_scale);
        const Vec3 pj = topo.bind_pos[j];
        RigQaJointStat stat{.joint = joints[j].name, .radius = radii[j], .near_radius = run.near};

        if (o.check_twist && o.twist_deg > 0.0f) {
            const TwistWindow w = twist_window(topo, mesh, dominant, radii, j);
            const Vec3 u = topo.axis[j];
            const f64 c = std::cos(glm::radians(static_cast<f64>(o.twist_deg)));
            f64 num = 0.0, den = 0.0, worst_ratio = 2.0;
            u32 worst = 0, count = 0;
            for (usize v = 0; v < n; ++v) {
                const f64 s = run.s[v];
                if (s < 0.02) continue;
                const Vec3 rel = mesh.positions[v] - pj;
                const f32 t = glm::dot(rel, u);
                const f32 q2 = glm::dot(rel, rel) - t * t;
                if (t < w.lo || t > w.hi || q2 > w.rmax * w.rmax) continue;
                const f64 ratio = (1.0 - s) * (1.0 - s) + s * s + 2.0 * s * (1.0 - s) * c;
                num += adj.area[v] * q2 * ratio;
                den += adj.area[v] * q2;
                if (ratio < 0.9) ++count;
                if (ratio < worst_ratio) {
                    worst_ratio = ratio;
                    worst = static_cast<u32>(v);
                }
            }
            stat.twist_volume_loss = den > 0.0 ? 1.0 - num / den : 0.0;
            rep.max_twist_volume_loss = (std::max)(rep.max_twist_volume_loss, stat.twist_volume_loss);
            if (stat.twist_volume_loss > o.twist_volume_loss_limit) {
                const Vec3& p = mesh.positions[worst];
                candy.push_back({.kind = "candy_wrapper", .joint = joints[j].name, .pose = pose_name({'t', o.twist_deg}),
                                 .value = stat.twist_volume_loss, .limit = o.twist_volume_loss_limit, .vertex = worst,
                                 .vertex_count = count, .position = {p.x, p.y, p.z}});
                const f32 width = (std::max)(kFalloffWidthRadii * (radii[j] > 0.0f ? radii[j] : 0.02f * topo.model_height),
                                             4.0f * adj.mean_edge[worst]);
                falloff_ops.push_back({.op = "falloff", .bone = joints[j].name, .width = width});
            }
        }

        if (o.check_drag || !spike_candidates.empty()) {
            f64 worst_disp = 0.0;
            u32 worst = 0;
            std::string worst_pose;
            std::vector<u8> over(o.check_drag ? n : 0, 0);
            for (const StressPose& pose : bends) {
                const Mat3 rm = pose_rotation(topo, j, pose) - Mat3(1.0f);
                if (o.check_drag) {
                    for (usize v = 0; v < n; ++v) {
                        if (run.s[v] <= 0.0f || !is_foreign(topo, mesh, v, run.mask, j, run.near)) continue;
                        const f64 d = glm::length(run.s[v] * (rm * (mesh.positions[v] - pj)));
                        if (d > drag_limit) over[v] = 1;
                        if (d > worst_disp) {
                            worst_disp = d;
                            worst = static_cast<u32>(v);
                            worst_pose = pose_name(pose);
                        }
                    }
                }
                for (usize c = 0; c < spike_candidates.size(); ++c) {
                    const u32 v = spike_candidates[c];
                    const auto move = [&](u32 x) { return run.s[x] * (rm * (mesh.positions[x] - pj)); };
                    Vec3 mean(0.0f);
                    const u32 b0 = adj.offsets[v];
                    const u32 b1 = adj.offsets[v + 1];
                    for (u32 k = b0; k < b1; ++k) mean += move(adj.neighbors[k]);
                    mean /= static_cast<f32>(b1 - b0);
                    const f64 ratio = glm::length(move(v) - mean) / adj.mean_edge[v];
                    if (ratio > spike_peak[c].value) spike_peak[c] = {ratio, pose_name(pose), joints[j].name};
                }
            }
            stat.max_drag_m = worst_disp;
            rep.max_drag_m = (std::max)(rep.max_drag_m, worst_disp);
            if (o.check_drag && worst_disp > drag_limit) {
                const Vec3& p = mesh.positions[worst];
                const u32 count = static_cast<u32>(std::ranges::count(over, u8{1}));
                const u32 owner = rest_dominant(mesh, worst, run.mask);
                drag.push_back({.kind = "limb_drag", .joint = joints[j].name, .pose = worst_pose, .value = worst_disp,
                                .limit = drag_limit, .vertex = worst, .vertex_count = count,
                                .other_bone = owner < joints.size() ? joints[owner].name : std::string(),
                                .position = {p.x, p.y, p.z}});
                isolate_ops.push_back({.op = "isolate", .bone = joints[j].name, .near_radius = run.near});
            }
        }
        rep.joints.push_back(std::move(stat));
    }

    SkinWeightEditOp smooth{.op = "smooth", .passes = 3};
    for (usize c = 0; c < spike_candidates.size(); ++c) {
        rep.max_spike = (std::max)(rep.max_spike, spike_peak[c].value);
        if (spike_peak[c].value <= o.spike_limit) continue;
        const u32 v = spike_candidates[c];
        const Vec3& p = mesh.positions[v];
        spikes.push_back({.kind = "weight_spike", .joint = joints[jump_bone[v]].name, .pose = spike_peak[c].joint + " " + spike_peak[c].pose,
                          .value = spike_peak[c].value, .limit = o.spike_limit, .vertex = v, .vertex_count = 1,
                          .position = {p.x, p.y, p.z}});
        if (smooth.vertices.size() < kMaxWeightEditVertices) smooth.vertices.push_back(v);
    }
    const auto by_value = [](const RigQaIssue& a, const RigQaIssue& b) { return a.value > b.value; };
    std::ranges::stable_sort(candy, by_value);
    std::ranges::stable_sort(drag, by_value);
    std::ranges::stable_sort(spikes, by_value);
    if (spikes.size() > 1) {
        rep.notes.push_back(std::format("{} weight spike vertices share one smooth edit", spikes.size()));
    }
    // Patch order: spikes first (they change the dominant bone of their vertex), then branch
    // isolation, then the twist falloff (on the cleaned blend).
    if (!smooth.vertices.empty()) rep.suggested_edits.push_back(std::move(smooth));
    for (auto& e : isolate_ops) rep.suggested_edits.push_back(std::move(e));
    for (auto& e : falloff_ops) rep.suggested_edits.push_back(std::move(e));
    for (auto* list : {&candy, &drag, &spikes}) {
        for (auto& i : *list) rep.issues.push_back(std::move(i));
    }
    rep.passed = rep.issues.empty();
    return rep;
}

Result<std::vector<Mat4>> rig_stress_palette(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                             const SkinnedMeshData& mesh, std::string_view joint, std::string_view pose) {
    auto topo = build_topology(joints, inverse_bind, mesh);
    if (!topo) return std::unexpected(topo.error());
    const i32 j = find_joint(joints, joint);
    if (j < 0) return make_error(ErrorCode::NotFound, "Joint not in the skin: " + std::string(joint));
    const auto p = parse_pose(pose);
    if (!p) return make_error(ErrorCode::InvalidArgument, "Unknown stress pose: " + std::string(pose));
    const Vec3 pj = topo->bind_pos[static_cast<usize>(j)];
    const Mat4 m = glm::translate(Mat4(1.0f), pj) * Mat4(pose_rotation(*topo, static_cast<u32>(j), *p)) * glm::translate(Mat4(1.0f), -pj);
    const auto mask = subtree_mask(*topo, static_cast<u32>(j));
    std::vector<Mat4> palette(joints.size(), Mat4(1.0f));
    for (usize b = 0; b < joints.size(); ++b) {
        if (mask[b]) palette[b] = m;
    }
    return palette;
}

Result<SkinnedMeshData> merge_skinned_meshes(std::span<const SkinnedMeshData> meshes) {
    SkinnedMeshData out;
    usize total = 0;
    for (const auto& m : meshes) {
        if (m.positions.size() > kMaxRigVertices || total > kMaxRigVertices - m.positions.size()) {
            return make_error(ErrorCode::InvalidArgument, "Skinned meshes exceed the vertex limit.");
        }
        total += m.positions.size();
    }
    if (meshes.size() == 1) return meshes[0];
    for (const auto& m : meshes) {
        if (m.joints.size() != m.positions.size() || m.weights.size() != m.positions.size()) {
            return make_error(ErrorCode::InvalidArgument, "Skinned mesh attribute counts differ.");
        }
        const u32 base = static_cast<u32>(out.positions.size());
        out.name = out.name.empty() ? m.name : out.name;
        out.positions.insert(out.positions.end(), m.positions.begin(), m.positions.end());
        if (m.normals.size() == m.positions.size()) {
            out.normals.insert(out.normals.end(), m.normals.begin(), m.normals.end());
        } else {
            out.normals.insert(out.normals.end(), m.positions.size(), Vec3(0.0f, 1.0f, 0.0f));
        }
        out.joints.insert(out.joints.end(), m.joints.begin(), m.joints.end());
        out.weights.insert(out.weights.end(), m.weights.begin(), m.weights.end());
        for (const u32 i : m.indices) out.indices.push_back(base + i);
    }
    return out;
}

} // namespace yr::animation
