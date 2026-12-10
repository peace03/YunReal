#include "auto_rig_internal.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace yr::animation {

namespace rig_detail {

namespace {

constexpr f32 kInf = std::numeric_limits<f32>::infinity();
constexpr usize kSymmetrySamples = 20000;
constexpr u32 kMaxExtremities = 8;
constexpr f32 kMinBranchRatio = 0.08f; ///< of the height: shorter side branches are bumps
constexpr u32 kMaxBranchAttempts = 256;

[[nodiscard]] f32 symmetry_score(const VoxelGrid& g, const Vec3& lat, f32 offset) {
    const usize stride = std::max<usize>(1, g.cells.size() / kSymmetrySamples);
    usize hit = 0, total = 0;
    for (usize i = 0; i < g.cells.size(); i += stride) {
        const Vec3 p = g.center(g.cells[i]);
        const Vec3 m = p - 2.0f * (glm::dot(p, lat) - offset) * lat;
        hit += g.solid_at(m) >= 0 ? 1u : 0u;
        ++total;
    }
    return total ? static_cast<f32>(hit) / static_cast<f32>(total) : 0.0f;
}

[[nodiscard]] Vec3 rotate_y(const Vec3& v, f32 rad) {
    const f32 c = std::cos(rad), s = std::sin(rad);
    return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

/// Symmetry plane (lateral axis + offset) and facing.
void find_frame(BodyScan& scan, const AutoRigOptions& options) {
    const VoxelGrid& g = scan.grid;
    const Vec3 up(0.0f, 1.0f, 0.0f);
    Vec3 mean(0.0f);
    for (const u32 c : g.cells) mean += g.center(c);
    mean /= static_cast<f32>(g.cells.size());
    Vec3 lat0;
    if (options.forward) {
        const Vec3 fwd = glm::normalize(Vec3((*options.forward)[0], 0.0f, (*options.forward)[2]));
        lat0 = glm::cross(up, fwd);
    } else {
        f64 cxx = 0, cxz = 0, czz = 0;
        for (const u32 c : g.cells) {
            const Vec3 d = g.center(c) - mean;
            cxx += static_cast<f64>(d.x) * d.x;
            cxz += static_cast<f64>(d.x) * d.z;
            czz += static_cast<f64>(d.z) * d.z;
        }
        const f32 theta = 0.5f * static_cast<f32>(std::atan2(2.0 * cxz, cxx - czz));
        lat0 = Vec3(std::cos(theta), 0.0f, std::sin(theta));
    }
    BodyFrame best;
    best.score = -1.0f;
    for (i32 a = -4; a <= 4; ++a) {
        const Vec3 lat = options.forward ? lat0 : glm::normalize(rotate_y(lat0, glm::radians(1.5f * static_cast<f32>(a))));
        if (options.forward && a != 0) continue;
        const f32 off0 = glm::dot(mean, lat);
        for (i32 k = -8; k <= 8; ++k) {
            const f32 off = off0 + 0.5f * g.h * static_cast<f32>(k);
            const f32 sc = symmetry_score(g, lat, off);
            if (sc > best.score) {
                best.score = sc;
                best.lateral = lat;
                best.offset = off;
            }
        }
    }
    best.forward = glm::normalize(glm::cross(best.lateral, up));
    if (options.forward) {
        // lateral = cross(up, forward) by construction.
        best.forward = glm::normalize(Vec3((*options.forward)[0], 0.0f, (*options.forward)[2]));
    } else {
        // Toes point forward: the sole layer reaches further forward than the shins.
        f64 sole = 0, shin = 0;
        usize ns = 0, nh = 0;
        for (const u32 c : g.cells) {
            const Vec3 p = g.center(c);
            const f32 y = p.y - scan.floor;
            if (y < 0.04f * scan.height) {
                sole += best.f(p);
                ++ns;
            } else if (y > 0.12f * scan.height && y < 0.2f * scan.height) {
                shin += best.f(p);
                ++nh;
            }
        }
        if (ns == 0 || nh == 0) {
            scan.notes.push_back("facing: no sole / shin layer, assumed +lateral x up");
        } else if (sole / static_cast<f64>(ns) < shin / static_cast<f64>(nh)) {
            best.forward = -best.forward;
            best.lateral = -best.lateral;
            best.offset = -best.offset;
        }
    }
    scan.frame = best;
}

/// Voxel path from `id` to the seed along the predecessor tree (id first).
[[nodiscard]] std::vector<i32> trace(std::span<const i32> pred, i32 id) {
    std::vector<i32> out;
    while (id >= 0 && out.size() <= pred.size()) {
        out.push_back(id);
        id = pred[static_cast<usize>(id)];
    }
    return out;
}

void cover(const BodyScan& scan, std::span<const i32> path, std::vector<u8>& covered) {
    const VoxelGrid& g = scan.grid;
    for (const i32 id : path) {
        const f32 rho = 1.5f * scan.dbf[static_cast<usize>(id)] + 2.0f * g.h;
        const i32 r = static_cast<i32>(std::ceil(rho / g.h));
        const auto c = g.coords(g.cells[static_cast<usize>(id)]);
        for (i32 dz = -r; dz <= r; ++dz)
            for (i32 dy = -r; dy <= r; ++dy)
                for (i32 dx = -r; dx <= r; ++dx) {
                    if (static_cast<f32>(dx * dx + dy * dy + dz * dz) * g.h * g.h > rho * rho) continue;
                    const i32 x = c[0] + dx, y = c[1] + dy, z = c[2] + dz;
                    if (!g.inside(x, y, z)) continue;
                    const i32 nb = g.solid_id[g.index(x, y, z)];
                    if (nb >= 0) covered[static_cast<usize>(nb)] = 1;
                }
    }
}

[[nodiscard]] CenterPath smooth_path(const BodyScan& scan, std::span<const i32> ids) {
    CenterPath p;
    for (const i32 id : ids) {
        p.points.push_back(scan.grid.center(scan.grid.cells[static_cast<usize>(id)]));
        p.radius.push_back(scan.dbf[static_cast<usize>(id)]);
    }
    for (int pass = 0; pass < 2; ++pass) {
        const auto pts = p.points;
        const auto rad = p.radius;
        for (usize i = 1; i + 1 < pts.size(); ++i) {
            const usize a = i >= 2 ? i - 2 : 0;
            const usize b = std::min(pts.size() - 1, i + 2);
            Vec3 sum(0.0f);
            f32 rs = 0.0f;
            for (usize k = a; k <= b; ++k) {
                sum += pts[k];
                rs += rad[k];
            }
            p.points[i] = sum / static_cast<f32>(b - a + 1);
            p.radius[i] = rs / static_cast<f32>(b - a + 1);
        }
    }
    return p;
}

} // namespace

Result<BodyScan> scan_body(std::span<const Vec3> positions, std::span<const u32> indices, const AutoRigOptions& options) {
    auto grid = voxelize(positions, indices, options.voxel_resolution);
    if (!grid) return std::unexpected(grid.error());
    BodyScan scan;
    scan.grid = std::move(*grid);
    const VoxelGrid& g = scan.grid;
    const auto field = interior_distance(g);
    scan.dbf.resize(g.cells.size());
    for (usize i = 0; i < g.cells.size(); ++i) scan.dbf[i] = field[g.cells[i]];
    scan.floor = g.bounds_min.y;
    scan.height = g.bounds_max.y - g.bounds_min.y;
    // A standing humanoid (arms included) is not much wider than tall; a lying one is.
    if (scan.height < 0.25f * std::max(g.bounds_max.x - g.bounds_min.x, g.bounds_max.z - g.bounds_min.z)) {
        return make_error(ErrorCode::InvalidArgument, "Mesh is not an upright humanoid (Y up expected).");
    }
    find_frame(scan, options);
    const BodyFrame& fr = scan.frame;
    // Seed: the thickest torso cell near the plane, between 45% and 80% of the height.
    i32 seed = -1;
    for (usize i = 0; i < g.cells.size(); ++i) {
        const Vec3 p = g.center(g.cells[i]);
        const f32 y = (p.y - scan.floor) / scan.height;
        if (y < 0.45f || y > 0.8f || std::abs(fr.s(p)) > 2.0f * g.h) continue;
        if (seed < 0 || scan.dbf[i] > scan.dbf[static_cast<usize>(seed)]) seed = static_cast<i32>(i);
    }
    if (seed < 0) return make_error(ErrorCode::InvalidArgument, "No torso found on the symmetry plane.");
    scan.seed = g.center(g.cells[static_cast<usize>(seed)]);

    const DijkstraSeed start{seed, 0.0f};
    std::vector<f32> geo;
    shortest_paths(g, std::span(&start, 1), {}, geo);
    std::vector<f32> cost(g.cells.size());
    for (usize i = 0; i < cost.size(); ++i) {
        const f32 r = g.h / std::max(scan.dbf[i], g.h);
        cost[i] = r * r;
    }
    std::vector<f32> pd;
    std::vector<i32> pred;
    shortest_paths(g, std::span(&start, 1), cost, pd, &pred);

    // Extremities: farthest uncovered cell, its branch must be long enough to be a limb.
    std::vector<u8> covered(g.cells.size(), 0);
    std::vector<std::vector<i32>> branches;
    for (u32 attempt = 0; attempt < kMaxBranchAttempts && branches.size() < kMaxExtremities; ++attempt) {
        i32 far = -1;
        for (usize i = 0; i < g.cells.size(); ++i) {
            if (covered[i] || !std::isfinite(geo[i])) continue;
            if (far < 0 || geo[i] > geo[static_cast<usize>(far)]) far = static_cast<i32>(i);
        }
        if (far < 0) break;
        auto path = trace(pred, far);
        f32 attach = 0.0f;
        for (const i32 id : path) {
            if (covered[static_cast<usize>(id)]) {
                attach = geo[static_cast<usize>(id)];
                break;
            }
        }
        cover(scan, path, covered);
        // Short side branches (heels, bumps) are covered and skipped.
        if (geo[static_cast<usize>(far)] - attach >= kMinBranchRatio * scan.height) branches.push_back(std::move(path));
    }
    if (branches.size() < kExtremityCount) {
        return make_error(ErrorCode::InvalidArgument, "Humanoid needs five limbs (head, two arms, two legs).",
                          "found " + std::to_string(branches.size()) + " extremities");
    }
    // Classify: feet = two lowest; hands = outermost left / right of the rest; head = highest left.
    std::vector<usize> order(branches.size());
    for (usize i = 0; i < order.size(); ++i) order[i] = i;
    const auto tip = [&](usize b) { return g.center(g.cells[static_cast<usize>(branches[b].front())]); };
    std::sort(order.begin(), order.end(), [&](usize l, usize r) { return tip(l).y < tip(r).y; });
    std::array<i32, kExtremityCount> pick{-1, -1, -1, -1, -1};
    for (usize k = 0; k < 2; ++k) {
        const usize b = order[k];
        pick[fr.s(tip(b)) >= 0.0f ? kFootL : kFootR] = static_cast<i32>(b);
    }
    if (pick[kFootL] < 0 || pick[kFootR] < 0) {
        return make_error(ErrorCode::InvalidArgument, "Both feet must lie on opposite sides of the symmetry plane.");
    }
    for (usize k = 2; k < order.size(); ++k) {
        const usize b = order[k];
        const f32 s = fr.s(tip(b));
        auto& slot = pick[s >= 0.0f ? kHandL : kHandR];
        if (slot < 0 || std::abs(s) > std::abs(fr.s(tip(static_cast<usize>(slot))))) slot = static_cast<i32>(b);
    }
    for (usize k = 2; k < order.size(); ++k) {
        const usize b = order[k];
        if (static_cast<i32>(b) == pick[kHandL] || static_cast<i32>(b) == pick[kHandR]) continue;
        if (pick[kHeadTip] < 0 || tip(b).y > tip(static_cast<usize>(pick[kHeadTip])).y) pick[kHeadTip] = static_cast<i32>(b);
    }
    if (pick[kHandL] < 0 || pick[kHandR] < 0 || pick[kHeadTip] < 0) {
        return make_error(ErrorCode::InvalidArgument, "Could not tell the head and both hands apart.");
    }
    for (u32 e = 0; e < kExtremityCount; ++e) scan.paths[e] = smooth_path(scan, branches[static_cast<usize>(pick[e])]);
    if (branches.size() > kExtremityCount) {
        scan.notes.push_back(std::to_string(branches.size() - kExtremityCount) + " extra branch(es) ignored");
    }
    return scan;
}

} // namespace rig_detail

namespace {

using namespace rig_detail;

constexpr std::array<std::pair<u32, u32>, 7> kPairs{{{kThighL, kThighR}, {kShinL, kShinR}, {kFootJL, kFootJR}, {kToeL, kToeR},
                                                    {kUpperArmL, kUpperArmR}, {kForeArmL, kForeArmR}, {kHandJL, kHandJR}}};
constexpr std::array<u32, 5> kCenter{kPelvis, kSpine, kChest, kNeck, kHead};

void symmetrize(const BodyFrame& fr, HumanoidJoints& j) {
    for (const auto [l, r] : kPairs) {
        const Vec3 p = 0.5f * (j.pos[l] + fr.mirror(j.pos[r]));
        j.pos[l] = p;
        j.pos[r] = fr.mirror(p);
        const Vec3 t = 0.5f * (j.tail[l] + fr.mirror(j.tail[r]));
        j.tail[l] = t;
        j.tail[r] = fr.mirror(t);
    }
    for (const u32 c : kCenter) {
        j.pos[c] = fr.on_plane(j.pos[c]);
        j.tail[c] = fr.on_plane(j.tail[c]);
    }
}

[[nodiscard]] i32 role_index(std::string_view role) noexcept {
    for (usize i = 0; i < kHumanoidRoles.size(); ++i) {
        if (kHumanoidRoles[i] == role) return static_cast<i32>(i);
    }
    return -1;
}

[[nodiscard]] Result<std::array<bool, kRoleCount>> apply_landmarks(const BodyFrame& fr, const AutoRigOptions& options,
                                                                   HumanoidJoints& j, AutoRigResult& out) {
    std::array<bool, kRoleCount> fixed{};
    if (options.landmarks.size() > kRoleCount) {
        return make_error(ErrorCode::InvalidArgument, "Too many landmarks.", "max " + std::to_string(kRoleCount));
    }
    for (const auto& lm : options.landmarks) {
        const i32 r = role_index(lm.role);
        if (r < 0) return make_error(ErrorCode::InvalidArgument, "Unknown landmark role: " + lm.role);
        if (fixed[static_cast<usize>(r)]) return make_error(ErrorCode::InvalidArgument, "Duplicate landmark role: " + lm.role);
        for (const f32 c : lm.position) {
            if (!std::isfinite(c) || std::abs(c) > 1e6f) {
                return make_error(ErrorCode::InvalidArgument, "Landmark position must be finite: " + lm.role);
            }
        }
        fixed[static_cast<usize>(r)] = true;
        j.pos[static_cast<usize>(r)] = Vec3(lm.position[0], lm.position[1], lm.position[2]);
        out.landmarks_applied.push_back(lm.role);
    }
    for (const auto [l, r] : kPairs) { // one side given: mirror it onto the other
        if (fixed[l] == fixed[r]) continue;
        const u32 from = fixed[l] ? l : r;
        const u32 to = fixed[l] ? r : l;
        j.pos[to] = fr.mirror(j.pos[from]);
        fixed[to] = true;
        out.notes.push_back(std::string(kHumanoidRoles[to]) + " mirrored from landmark " + std::string(kHumanoidRoles[from]));
    }
    return fixed;
}

} // namespace

Result<AutoRigResult> auto_rig_humanoid(std::span<const Vec3> positions, std::span<const u32> indices,
                                        const AutoRigOptions& options) {
    if (options.forward) {
        const auto& f = *options.forward;
        if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2]) || std::hypot(f[0], f[2]) < 1e-6f) {
            return make_error(ErrorCode::InvalidArgument, "forward must be finite with a horizontal component.");
        }
    }
    auto scan = scan_body(positions, indices, options);
    if (!scan) return std::unexpected(scan.error());
    AutoRigResult out;
    HumanoidJoints j = estimate_joints(*scan);
    derive_joints(*scan, j, {});
    symmetrize(scan->frame, j);
    if (!options.landmarks.empty()) {
        auto fixed = apply_landmarks(scan->frame, options, j, out);
        if (!fixed) return std::unexpected(fixed.error());
        derive_joints(*scan, j, *fixed);
    }
    // Non-leaf bones end at their main child; leaves keep the extremity tips.
    for (u32 r = 0; r < kRoleCount; ++r) {
        for (u32 c = r + 1; c < kRoleCount; ++c) {
            if (kHumanoidParents[c] != static_cast<i32>(r)) continue;
            j.tail[r] = j.pos[c];
            break; // first child = main child (spine, chest->neck, limb chains)
        }
    }
    out.joints.resize(kRoleCount);
    out.inverse_bind.resize(kRoleCount);
    out.positions.assign(j.pos.begin(), j.pos.end());
    out.bone_tails.assign(j.tail.begin(), j.tail.end());
    for (u32 r = 0; r < kRoleCount; ++r) {
        const Vec3& p = j.pos[r];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return make_error(ErrorCode::InvalidArgument, "Joint estimate is not finite: " + std::string(kHumanoidRoles[r]));
        }
        auto& jd = out.joints[r];
        jd.name = std::string(kHumanoidRoles[r]);
        jd.parent = kHumanoidParents[r];
        jd.translation = jd.parent < 0 ? p : p - j.pos[static_cast<usize>(jd.parent)];
        out.inverse_bind[r] = glm::translate(Mat4(1.0f), -p);
    }
    const BodyFrame& fr = scan->frame;
    out.lateral = {fr.lateral.x, fr.lateral.y, fr.lateral.z};
    out.forward = {fr.forward.x, fr.forward.y, fr.forward.z};
    out.symmetry_offset = fr.offset;
    out.symmetry_score = fr.score;
    out.height = scan->height;
    out.voxel_size = scan->grid.h;
    out.solid_voxels = static_cast<u32>(scan->grid.cells.size());
    for (auto& n : scan->notes) out.notes.push_back(std::move(n));
    return out;
}

} // namespace yr::animation
