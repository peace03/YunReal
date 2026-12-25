#include "garment_internal.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace yr::animation {

namespace {

constexpr f32 kTwoPi = 6.28318530718f;

[[nodiscard]] f32 segment_t(const Vec3& p, const Vec3& a, const Vec3& b) noexcept {
    const Vec3 d = b - a;
    return std::clamp(glm::dot(p - a, d) / (std::max)(glm::dot(d, d), 1e-9f), 0.0f, 1.0f);
}

/// Signed distance of `p` to the capsule surface (negative inside) and the push-out normal.
[[nodiscard]] f32 capsule_distance(const Vec3& p, const GarmentCapsule& c, Vec3* normal) noexcept {
    const f32 t = segment_t(p, c.a, c.b);
    const Vec3 centre = glm::mix(c.a, c.b, t);
    const Vec3 v = p - centre;
    const f32 d = glm::length(v);
    if (normal) *normal = d > 1e-7f ? v / d : Vec3(0.0f, 0.0f, 1.0f);
    return d - (c.ra + (c.rb - c.ra) * t);
}

[[nodiscard]] Vec3 joint_pos(const CharacterRig& rig, u32 j) { return Vec3(rig.rest_model()[j][3]); }

} // namespace

namespace garment_detail {

/// Weights of the body vertices nearest `p` (inverse distance), merged per joint.
void nearest_weights(const SkinnedMeshData& body, std::span<const u8> use, const Vec3& p, std::map<u32, f32>& out) {
    constexpr usize kK = 8;
    std::array<std::pair<f32, u32>, kK> best;
    best.fill({1e30f, 0u});
    for (usize i = 0; i < body.positions.size(); ++i) {
        if (!use[i]) continue;
        const Vec3 d = body.positions[i] - p;
        const f32 dd = glm::dot(d, d);
        if (dd >= best.back().first) continue;
        best.back() = {dd, static_cast<u32>(i)};
        std::sort(best.begin(), best.end());
    }
    for (const auto& [dd, i] : best) {
        const f32 w = 1.0f / (std::sqrt(dd) + 0.01f);
        for (int k = 0; k < 4; ++k) {
            if (body.weights[i][k] > 0.0f) out[body.joints[i][static_cast<usize>(k)]] += w * body.weights[i][k];
        }
    }
}

void top4(const std::map<u32, f32>& m, std::array<u32, 4>& joints, Vec4& weights) {
    std::vector<std::pair<f32, u32>> v;
    for (const auto& [j, w] : m) v.push_back({w, j});
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    joints = {0, 0, 0, 0};
    weights = Vec4(0.0f);
    f32 sum = 0.0f;
    for (usize k = 0; k < 4 && k < v.size(); ++k) sum += v[k].first;
    for (usize k = 0; k < 4 && k < v.size(); ++k) {
        joints[k] = v[k].second;
        weights[static_cast<int>(k)] = sum > 0.0f ? v[k].first / sum : 0.0f;
    }
}

} // namespace garment_detail

using garment_detail::nearest_weights;
using garment_detail::top4;

Result<GarmentDesc> build_skirt_garment(const CharacterRig& rig, const SkinnedMeshData& body, const SkirtParams& sp) {
    const i32 thigh_l = rig.find("thigh_l"), thigh_r = rig.find("thigh_r");
    const i32 calf_l = rig.find("calf_l"), calf_r = rig.find("calf_r");
    const i32 foot_l = rig.find("foot_l"), foot_r = rig.find("foot_r");
    if (thigh_l < 0 || thigh_r < 0 || calf_l < 0 || calf_r < 0 || foot_l < 0 || foot_r < 0 || body.positions.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Skirt garment needs thigh / calf / foot joints and a body mesh.");
    }
    if (sp.rows < 3 || sp.cols < 6) return make_error(ErrorCode::InvalidArgument, "Skirt grid needs >= 3 rows, >= 6 columns.");
    const u32 pelvis = rig.pelvis();
    const Vec3 knee = (joint_pos(rig, static_cast<u32>(calf_l)) + joint_pos(rig, static_cast<u32>(calf_r))) * 0.5f;
    const Vec3 axis = joint_pos(rig, pelvis);
    const f32 top = axis.y + 0.06f;
    const f32 bottom = sp.length_m > 0.0f ? top - sp.length_m : knee.y + 0.10f;
    const u32 R = sp.rows, C = sp.cols;

    // Torso / leg vertices only: the arms hang at hip height in the bind pose.
    std::vector<u8> torso(body.positions.size(), 1);
    {
        std::vector<u8> arm(rig.joint_count(), 0);
        for (u32 j = 0; j < rig.joint_count(); ++j) {
            for (i32 p = static_cast<i32>(j); p >= 0; p = rig.parents()[static_cast<usize>(p)]) {
                if (rig.joints()[static_cast<usize>(p)].name.starts_with("clavicle")) arm[j] = 1;
            }
        }
        for (usize i = 0; i < body.positions.size(); ++i) {
            f32 arm_w = 0.0f;
            for (int k = 0; k < 4; ++k) arm_w += arm[body.joints[i][static_cast<usize>(k)]] ? body.weights[i][k] : 0.0f;
            torso[i] = arm_w < 0.05f ? 1 : 0;
        }
    }
    // Body radial extent per (row, column) sector: furthest body vertex in a slab around the row.
    std::vector<f32> rho(R * C, 0.0f);
    const f32 slab = (top - bottom) / static_cast<f32>(R - 1) * 0.75f;
    for (usize vi = 0; vi < body.positions.size(); ++vi) {
        if (!torso[vi]) continue;
        const Vec3& p = body.positions[vi];
        const Vec3 d(p.x - axis.x, 0.0f, p.z - axis.z);
        const f32 r = glm::length(d);
        f32 ang = std::atan2(d.x, d.z);
        if (ang < 0.0f) ang += kTwoPi;
        for (u32 row = 0; row < R; ++row) {
            const f32 y = top - (top - bottom) * static_cast<f32>(row) / static_cast<f32>(R - 1);
            if (std::abs(p.y - y) > slab) continue;
            for (u32 c = 0; c < C; ++c) {
                f32 da = std::abs(ang - kTwoPi * static_cast<f32>(c) / static_cast<f32>(C));
                da = (std::min)(da, kTwoPi - da);
                if (da <= kTwoPi / static_cast<f32>(C)) rho[row * C + c] = (std::max)(rho[row * C + c], r);
            }
        }
    }
    GarmentDesc desc;
    GarmentLayerDesc inner;
    inner.name = "lining";
    inner.rows = R;
    inner.cols = C;
    inner.closed = true;
    inner.cover = -1.0f; // cross(around, down) points inward for this winding
    std::vector<f32> radius(R * C);
    for (u32 c = 0; c < C; ++c) {
        f32 running = 0.0f;
        for (u32 row = 0; row < R; ++row) {
            running = (std::max)(running, rho[row * C + c]);
            const f32 a = static_cast<f32>(row) / static_cast<f32>(R - 1);
            radius[row * C + c] = running + sp.ease_m + sp.flare * a;
        }
    }
    for (u32 it = 0; it < 4; ++it) { // smooth around
        std::vector<f32> s = radius;
        for (u32 row = 0; row < R; ++row) {
            for (u32 c = 0; c < C; ++c) {
                const f32 l = radius[row * C + (c + C - 1) % C], r = radius[row * C + (c + 1) % C];
                s[row * C + c] = (std::max)(radius[row * C + c], 0.25f * l + 0.5f * radius[row * C + c] + 0.25f * r);
            }
        }
        radius = std::move(s);
    }
    for (u32 row = 0; row < R; ++row) {
        const f32 a = static_cast<f32>(row) / static_cast<f32>(R - 1);
        const f32 y = top - (top - bottom) * a;
        for (u32 c = 0; c < C; ++c) {
            const f32 th = kTwoPi * static_cast<f32>(c) / static_cast<f32>(C);
            inner.bind.push_back({axis.x + std::sin(th) * radius[row * C + c], y, axis.z + std::cos(th) * radius[row * C + c]});
            inner.pin.push_back(std::clamp(a * 4.0f, 0.0f, 1.0f) * (row == 0 ? 0.0f : 1.0f));
        }
    }
    // Skin: nearest body weights, blended towards the pelvis at the waist, smoothed along the grid.
    std::vector<std::map<u32, f32>> maps(R * C);
    for (u32 i = 0; i < R * C; ++i) {
        const f32 a = static_cast<f32>(i / C) / static_cast<f32>(R - 1);
        std::map<u32, f32> near;
        nearest_weights(body, torso, inner.bind[i], near);
        f32 sum = 0.0f;
        for (const auto& [j, w] : near) sum += w;
        const f32 leg = sp.leg_follow * a;
        for (const auto& [j, w] : near) maps[i][j] += leg * w / (std::max)(sum, 1e-6f);
        maps[i][pelvis] += 1.0f - leg;
    }
    for (u32 it = 0; it < 3; ++it) {
        std::vector<std::map<u32, f32>> s(R * C);
        for (u32 row = 0; row < R; ++row) {
            for (u32 c = 0; c < C; ++c) {
                const u32 i = row * C + c;
                for (const u32 k : {i, row * C + (c + 1) % C, row * C + (c + C - 1) % C}) {
                    for (const auto& [j, w] : maps[k]) s[i][j] += (k == i ? 0.5f : 0.25f) * w;
                }
            }
        }
        maps = std::move(s);
    }
    inner.joints.resize(R * C);
    inner.weights.resize(R * C);
    for (u32 i = 0; i < R * C; ++i) top4(maps[i], inner.joints[i], inner.weights[i]);

    GarmentLayerDesc outer = inner;
    outer.name = "shell";
    outer.inner = 0;
    for (u32 i = 0; i < R * C; ++i) {
        Vec3 d = inner.bind[i] - Vec3(axis.x, inner.bind[i].y, axis.z);
        d = glm::length(d) > 1e-6f ? glm::normalize(d) : Vec3(0.0f, 0.0f, 1.0f);
        outer.bind[i] += d * sp.layer_gap_m;
    }
    desc.layers = {std::move(inner), std::move(outer)};

    // Capsules: hips (between the hip joints), thighs, calves. Radius = median distance of the
    // vertices dominated by that bone (or its twist child) to the bone segment.
    const auto radius_of = [&](u32 ja, u32 jb, i32 owner = -1) {
        std::vector<f32> d;
        const Vec3 a = joint_pos(rig, ja), b = joint_pos(rig, jb);
        const u32 own = owner >= 0 ? static_cast<u32>(owner) : ja;
        for (usize i = 0; i < body.positions.size(); ++i) {
            u32 dom = body.joints[i][0];
            f32 best = body.weights[i][0];
            for (int k = 1; k < 4; ++k) {
                if (body.weights[i][k] > best) {
                    best = body.weights[i][k];
                    dom = body.joints[i][static_cast<usize>(k)];
                }
            }
            if (dom != own && (owner >= 0 || !(rig.parents()[dom] == static_cast<i32>(own) && dom != jb))) continue;
            const Vec3& p = body.positions[i];
            d.push_back(glm::length(p - glm::mix(a, b, segment_t(p, a, b))));
        }
        if (d.empty()) return 0.05f;
        std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(d.size() / 2), d.end());
        return d[d.size() / 2];
    };
    const f32 hip_r_m = radius_of(static_cast<u32>(thigh_l), static_cast<u32>(thigh_r), static_cast<i32>(pelvis));
    desc.capsules.push_back({static_cast<u32>(thigh_l), static_cast<u32>(thigh_r), hip_r_m, hip_r_m});
    for (const auto& [t, c, f] : {std::array{thigh_l, calf_l, foot_l}, std::array{thigh_r, calf_r, foot_r}}) {
        const f32 rt = radius_of(static_cast<u32>(t), static_cast<u32>(c));
        const f32 rc = radius_of(static_cast<u32>(c), static_cast<u32>(f));
        desc.capsules.push_back({static_cast<u32>(t), static_cast<u32>(c), rt, rc});
        desc.capsules.push_back({static_cast<u32>(c), static_cast<u32>(f), rc, rc * 0.8f});
    }
    return desc;
}

void skin_garment_layer(const GarmentLayerDesc& layer, std::span<const Mat4> palette, std::span<Vec3> out) {
    for (usize i = 0; i < layer.bind.size() && i < out.size(); ++i) {
        const Vec4 p(layer.bind[i], 1.0f);
        Vec4 s(0.0f);
        for (int k = 0; k < 4; ++k) {
            const f32 w = layer.weights[i][k];
            const u32 j = layer.joints[i][static_cast<usize>(k)];
            if (w > 0.0f && j < palette.size()) s += w * (palette[j] * p);
        }
        out[i] = Vec3(s);
    }
}

void pose_garment_capsules(const GarmentDesc& desc, std::span<const Mat4> model, std::vector<GarmentCapsule>& out) {
    out.resize(desc.capsules.size());
    for (usize i = 0; i < desc.capsules.size(); ++i) {
        const auto& c = desc.capsules[i];
        out[i] = {Vec3(model[c.joint_a][3]), c.radius_a, Vec3(model[c.joint_b][3]), c.radius_b};
    }
}

void update_display_normals(const GarmentLayerDesc& layer, GarmentDisplay& out) {
    const u32 dc = out.cols;
    out.normals.resize(out.positions.size());
    for (u32 i = 0; i < out.rows; ++i) {
        for (u32 j = 0; j < dc; ++j) {
            const u32 jl = layer.closed ? (j + dc - 1) % dc : (j == 0 ? 0 : j - 1);
            const u32 jr = layer.closed ? (j + 1) % dc : (std::min)(j + 1, dc - 1);
            const u32 iu = i == 0 ? 0 : i - 1, id = (std::min)(i + 1, out.rows - 1);
            const Vec3 n = glm::cross(out.positions[i * dc + jr] - out.positions[i * dc + jl],
                                      out.positions[id * dc + j] - out.positions[iu * dc + j]) * layer.cover;
            const f32 l = glm::length(n);
            out.normals[i * dc + j] = l > 1e-12f ? n / l : Vec3(0.0f, 0.0f, 1.0f);
        }
    }
}

void build_garment_display(const GarmentLayerDesc& layer, std::span<const Vec3> nodes, GarmentDisplay& out) {
    const u32 R = layer.rows, C = layer.cols;
    const u32 dc = layer.closed ? 2 * C : 2 * C - 1;
    out.rows = 2 * R - 1;
    out.cols = dc;
    out.positions.resize(static_cast<usize>(out.rows) * dc);
    out.normals.resize(out.positions.size());
    const auto node = [&](u32 r, u32 c) { return nodes[r * C + (c % C)]; };
    for (u32 i = 0; i < out.rows; ++i) {
        const u32 r0 = i / 2, r1 = (std::min)(r0 + (i & 1u), R - 1);
        for (u32 j = 0; j < dc; ++j) {
            const u32 c0 = j / 2, c1 = c0 + (j & 1u);
            out.positions[i * dc + j] = 0.25f * (node(r0, c0) + node(r0, c1) + node(r1, c0) + node(r1, c1));
        }
    }
    update_display_normals(layer, out);
    if (out.indices.empty()) {
        const u32 cmax = layer.closed ? dc : dc - 1;
        for (u32 i = 0; i + 1 < out.rows; ++i) {
            for (u32 j = 0; j < cmax; ++j) {
                const u32 a = i * dc + j, b = i * dc + (j + 1) % dc, c = (i + 1) * dc + j, d = (i + 1) * dc + (j + 1) % dc;
                out.indices.insert(out.indices.end(), {a, c, b, b, c, d});
            }
        }
    }
}

u32 push_out_of_capsules(std::span<Vec3> positions, std::span<const GarmentCapsule> capsules, f32 clearance) {
    u32 moved = 0;
    std::array<std::pair<Vec3, Vec3>, 16> box{};
    const usize nb = (std::min)(capsules.size(), box.size());
    for (usize k = 0; k < nb; ++k) {
        const auto& c = capsules[k];
        const f32 r = (std::max)(c.ra, c.rb) + clearance;
        box[k] = {glm::min(c.a, c.b) - Vec3(r), glm::max(c.a, c.b) + Vec3(r)};
    }
    for (Vec3& p : positions) {
        bool hit = false;
        for (usize k = 0; k < capsules.size(); ++k) {
            const GarmentCapsule& c = capsules[k];
            if (k < nb && (glm::any(glm::lessThan(p, box[k].first)) || glm::any(glm::greaterThan(p, box[k].second)))) continue;
            Vec3 n;
            const f32 d = capsule_distance(p, c, &n);
            if (d < clearance) {
                p += n * (clearance - d);
                hit = true;
            }
        }
        moved += hit ? 1u : 0u;
    }
    return moved;
}

u32 push_out_of_layer(std::span<Vec3> outer, const GarmentDisplay& inner, f32 thickness) {
    u32 moved = 0;
    for (usize v = 0; v < outer.size() && v < inner.positions.size(); ++v) {
        const f32 sep = glm::dot(outer[v] - inner.positions[v], inner.normals[v]);
        if (sep < thickness) {
            outer[v] += inner.normals[v] * (thickness - sep);
            ++moved;
        }
    }
    return moved;
}

GarmentQuality measure_garment(const GarmentDesc& desc, std::span<const GarmentDisplay> display,
                               std::span<const std::span<const Vec3>> nodes, std::span<const GarmentCapsule> capsules) {
    GarmentQuality q;
    for (usize l = 0; l < display.size() && l < desc.layers.size(); ++l) {
        const GarmentDisplay& d = display[l];
        q.vertices += static_cast<u32>(d.positions.size());
        for (const Vec3& p : d.positions) {
            f32 deepest = 1e30f;
            for (const GarmentCapsule& c : capsules) deepest = (std::min)(deepest, capsule_distance(p, c, nullptr));
            if (deepest < 0.0f) {
                ++q.in_body;
                q.max_depth_m = (std::max)(q.max_depth_m, -deepest);
            }
        }
        const i32 in = desc.layers[l].inner;
        if (in >= 0 && static_cast<usize>(in) < display.size()) {
            const GarmentDisplay& di = display[static_cast<usize>(in)];
            for (usize v = 0; v < d.positions.size() && v < di.positions.size(); ++v) {
                q.in_inner += glm::dot(d.positions[v] - di.positions[v], di.normals[v]) < 0.0f ? 1u : 0u;
            }
        }
    }
    for (usize l = 0; l < nodes.size() && l < desc.layers.size(); ++l) {
        const GarmentLayerDesc& L = desc.layers[l];
        const auto x = nodes[l];
        for (const Vec3& p : x) {
            for (const GarmentCapsule& c : capsules) {
                if (capsule_distance(p, c, nullptr) < 0.0f) {
                    ++q.nodes_in_body;
                    break;
                }
            }
        }
        const auto strain = [&](u32 a, u32 b) {
            const f32 rest = glm::length(L.bind[a] - L.bind[b]);
            const f32 s = glm::length(x[a] - x[b]) / (std::max)(rest, 1e-6f) - 1.0f;
            q.stretch.push_back(s);
            q.max_stretch = (std::max)(q.max_stretch, s);
        };
        for (u32 r = 0; r < L.rows; ++r) {
            for (u32 c = 0; c < L.cols; ++c) {
                if (r + 1 < L.rows) strain(r * L.cols + c, (r + 1) * L.cols + c);
                if (c + 1 < L.cols || L.closed) strain(r * L.cols + c, r * L.cols + (c + 1) % L.cols);
            }
        }
    }
    return q;
}

} // namespace yr::animation
