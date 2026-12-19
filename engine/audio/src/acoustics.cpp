// Item 175: box geometry BVH, listener ray tracer (Eyring RT60 + early taps) and sound paths
// (transmission vs. Maekawa edge diffraction). No device / miniaudio dependency.
#include "yunreal/audio/acoustics.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::audio {

namespace {

constexpr f32 kEps = 1e-3f;
constexpr f32 kDiffractionRefHz = 250.0f;
constexpr u32 kLeafTris = 4;

f32 component(const Vec3& v, int axis) {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

bool slab(const Vec3& lo, const Vec3& hi, const Vec3& o, const Vec3& inv, f32 tmax) {
    f32 t0 = 0.0f, t1 = tmax;
    for (int a = 0; a < 3; ++a) {
        f32 n = (component(lo, a) - component(o, a)) * component(inv, a);
        f32 f = (component(hi, a) - component(o, a)) * component(inv, a);
        if (n > f) std::swap(n, f);
        t0 = (std::max)(t0, n);
        t1 = (std::min)(t1, f);
        if (t0 > t1) return false;
    }
    return true;
}

/// Minimizes |a - P(t)| + |P(t) - b| over the segment e0 -> e1 (convex in t).
Vec3 closest_detour(const Vec3& a, const Vec3& b, const Vec3& e0, const Vec3& e1) {
    f32 lo = 0.0f, hi = 1.0f;
    const auto f = [&](f32 t) {
        const Vec3 p = e0 + (e1 - e0) * t;
        return glm::length(a - p) + glm::length(p - b);
    };
    for (int i = 0; i < 24; ++i) {
        const f32 m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
        if (f(m1) < f(m2)) {
            hi = m2;
        } else {
            lo = m1;
        }
    }
    return e0 + (e1 - e0) * (0.5f * (lo + hi));
}

} // namespace

void AcousticGeometry::build(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes) {
    boxes_ = boxes;
    mesh_materials_.clear();
    tris_.clear();
    nodes_.clear();
    for (u32 b = 0; b < boxes_.size(); ++b) {
        const AcousticBox& box = boxes_[b];
        const Mat3 r = glm::mat3_cast(box.rotation);
        const auto corner = [&](int i) {
            const Vec3 s((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
            return box.center + r * (s * box.half_extents);
        };
        // Faces as corner quads (outward winding not required: hits are double-sided).
        static constexpr int kFaces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1},
                                             {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        for (const auto& f : kFaces) {
            const Vec3 p0 = corner(f[0]), p1 = corner(f[1]), p2 = corner(f[2]), p3 = corner(f[3]);
            const Vec3 n = glm::normalize(glm::cross(p1 - p0, p2 - p0));
            tris_.push_back({p0, p1 - p0, p2 - p0, n, b});
            tris_.push_back({p0, p2 - p0, p3 - p0, n, b});
        }
    }
    for (const AcousticMesh& mesh : meshes) {
        const u32 surface = static_cast<u32>(boxes_.size() + mesh_materials_.size());
        mesh_materials_.push_back({mesh.absorption, mesh.transmission_db});
        const usize np = mesh.positions.size();
        for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const u32 i0 = mesh.indices[i], i1 = mesh.indices[i + 1], i2 = mesh.indices[i + 2];
            if (i0 >= np || i1 >= np || i2 >= np) continue;
            const Vec3 p0 = mesh.positions[i0], e1 = mesh.positions[i1] - p0, e2 = mesh.positions[i2] - p0;
            const Vec3 c = glm::cross(e1, e2);
            const f32 len = glm::length(c);
            if (!(len > 1e-8f) || !std::isfinite(len)) continue; // degenerate / non-finite
            const Vec3 n = c / len;
            tris_.push_back({p0, e1, e2, n, surface, std::abs(n.y) > 0.7f});
        }
    }
    if (tris_.empty()) return;
    nodes_.reserve(tris_.size() * 2 / kLeafTris + 2);
    nodes_.push_back({Vec3(0.0f), Vec3(0.0f), 0, static_cast<u32>(tris_.size())});
    split(0, 0);
}

void AcousticGeometry::split(u32 node, u32 depth) {
    Node& nd = nodes_[node];
    nd.lo = Vec3(1e30f);
    nd.hi = Vec3(-1e30f);
    Vec3 clo(1e30f), chi(-1e30f);
    for (u32 i = nd.first; i < nd.first + nd.count; ++i) {
        const Tri& t = tris_[i];
        for (const Vec3& p : {t.a, t.a + t.e1, t.a + t.e2}) {
            nd.lo = glm::min(nd.lo, p);
            nd.hi = glm::max(nd.hi, p);
        }
        const Vec3 c = t.a + (t.e1 + t.e2) / 3.0f;
        clo = glm::min(clo, c);
        chi = glm::max(chi, c);
    }
    if (nd.count <= kLeafTris || depth > 32) return;
    const Vec3 ext = chi - clo;
    const int axis = ext.x > ext.y ? (ext.x > ext.z ? 0 : 2) : (ext.y > ext.z ? 1 : 2);
    const u32 first = nd.first, count = nd.count, mid = first + count / 2;
    std::nth_element(tris_.begin() + first, tris_.begin() + mid, tris_.begin() + first + count,
                     [axis](const Tri& a, const Tri& b) {
                         return component(a.a + (a.e1 + a.e2) / 3.0f, axis) <
                                component(b.a + (b.e1 + b.e2) / 3.0f, axis);
                     });
    const u32 left = static_cast<u32>(nodes_.size());
    nodes_.push_back({Vec3(0.0f), Vec3(0.0f), first, mid - first});
    nodes_.push_back({Vec3(0.0f), Vec3(0.0f), mid, first + count - mid});
    nodes_[node].first = left;
    nodes_[node].count = 0;
    split(left, depth + 1);
    split(left + 1, depth + 1);
}

std::optional<AcousticHit> AcousticGeometry::raycast(const Vec3& o, const Vec3& d, f32 max_distance) const {
    if (nodes_.empty() || !(max_distance > 0.0f)) return std::nullopt;
    const Vec3 inv(1.0f / (std::abs(d.x) > 1e-12f ? d.x : 1e-12f), 1.0f / (std::abs(d.y) > 1e-12f ? d.y : 1e-12f),
                   1.0f / (std::abs(d.z) > 1e-12f ? d.z : 1e-12f));
    f32 best = max_distance;
    const Tri* hit = nullptr;
    u32 stack[64];
    u32 sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = nodes_[stack[--sp]];
        if (!slab(nd.lo, nd.hi, o, inv, best)) continue;
        if (nd.count == 0) {
            if (sp + 2 <= 64) {
                stack[sp++] = nd.first;
                stack[sp++] = nd.first + 1;
            }
            continue;
        }
        for (u32 i = nd.first; i < nd.first + nd.count; ++i) {
            const Tri& t = tris_[i]; // Moller-Trumbore, double-sided
            const Vec3 p = glm::cross(d, t.e2);
            const f32 det = glm::dot(t.e1, p);
            if (std::abs(det) < 1e-9f) continue;
            const f32 inv_det = 1.0f / det;
            const Vec3 s = o - t.a;
            const f32 u = glm::dot(s, p) * inv_det;
            if (u < 0.0f || u > 1.0f) continue;
            const Vec3 q = glm::cross(s, t.e1);
            const f32 v = glm::dot(d, q) * inv_det;
            if (v < 0.0f || u + v > 1.0f) continue;
            const f32 tt = glm::dot(t.e2, q) * inv_det;
            if (tt > kEps && tt < best) {
                best = tt;
                hit = &t;
            }
        }
    }
    if (hit == nullptr) return std::nullopt;
    const Vec3 n = glm::dot(hit->n, d) > 0.0f ? -hit->n : hit->n;
    return AcousticHit{best, n, hit->box, hit->floor && n.y > 0.0f};
}

f32 AcousticGeometry::surface_absorption(u32 surface) const noexcept {
    if (surface < boxes_.size()) return boxes_[surface].absorption;
    const usize m = surface - boxes_.size();
    return m < mesh_materials_.size() ? mesh_materials_[m].absorption : 1.0f;
}

f32 AcousticGeometry::surface_transmission_db(u32 surface) const noexcept {
    if (surface < boxes_.size()) return boxes_[surface].transmission_db;
    const usize m = surface - boxes_.size();
    return m < mesh_materials_.size() ? mesh_materials_[m].transmission_db : 0.0f;
}

std::optional<f32> AcousticGeometry::top_height(f32 x, f32 z) const {
    if (nodes_.empty()) return std::nullopt;
    const f32 top = nodes_[0].hi.y + 1.0f;
    const f32 span = top - nodes_[0].lo.y + 1.0f;
    const auto hit = raycast(Vec3(x, top, z), Vec3(0.0f, -1.0f, 0.0f), span);
    if (!hit) return std::nullopt;
    return top - hit->distance;
}

bool AcousticGeometry::occluded(const Vec3& a, const Vec3& b) const {
    const Vec3 d = b - a;
    const f32 len = glm::length(d);
    if (len < 2.0f * kEps) return false;
    return raycast(a, d / len, len - kEps).has_value();
}

u32 AcousticGeometry::blockers(const Vec3& a, const Vec3& b, std::array<u32, 4>& out) const {
    const Vec3 d = b - a;
    f32 remaining = glm::length(d);
    if (remaining < 2.0f * kEps) return 0;
    const Vec3 dir = d / remaining;
    Vec3 from = a;
    u32 n = 0;
    for (int guard = 0; guard < 16 && n < out.size(); ++guard) {
        const auto hit = raycast(from, dir, remaining - kEps);
        if (!hit) break;
        if (std::find(out.begin(), out.begin() + n, hit->box) == out.begin() + n) out[n++] = hit->box;
        from += dir * (hit->distance + 2.0f * kEps);
        remaining -= hit->distance + 2.0f * kEps;
        if (remaining <= kEps) break;
    }
    return n;
}

std::array<std::array<Vec3, 2>, 12> AcousticGeometry::box_edges(u32 box) const {
    std::array<std::array<Vec3, 2>, 12> edges{};
    const AcousticBox& b = boxes_[box];
    const Mat3 r = glm::mat3_cast(b.rotation);
    for (int axis = 0; axis < 3; ++axis) {
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        for (int k = 0; k < 4; ++k) {
            Vec3 s0(0.0f);
            s0[u] = (k & 1) ? 1.0f : -1.0f;
            s0[v] = (k & 2) ? 1.0f : -1.0f;
            Vec3 s1 = s0;
            s0[axis] = -1.0f;
            s1[axis] = 1.0f;
            edges[static_cast<usize>(axis * 4 + k)] = {b.center + r * (s0 * b.half_extents),
                                                       b.center + r * (s1 * b.half_extents)};
        }
    }
    return edges;
}

// ---- listener tracer ---------------------------------------------------------------------------

void AcousticTracer::reset() {
    count_ = 0;
    head_ = 0;
    sequence_ = 0;
}

void AcousticTracer::trace(const AcousticGeometry& geo, const Vec3& listener, u32 rays) {
    origin_ = listener;
    constexpr f32 kGolden = 2.39996323f; // golden angle (rad)
    for (u32 r = 0; r < rays; ++r, ++sequence_) {
        // Spherical Fibonacci set of kHistory points, re-rotated every full cycle (time jitter).
        const u32 i = static_cast<u32>(sequence_ % kHistory);
        const f32 cycle = static_cast<f32>(sequence_ / kHistory);
        const f32 z = 1.0f - (2.0f * static_cast<f32>(i) + 1.0f) / static_cast<f32>(kHistory);
        const f32 rr = std::sqrt((std::max)(0.0f, 1.0f - z * z));
        const f32 phi = static_cast<f32>(i) * kGolden + cycle * 0.618034f * 2.0f * std::numbers::pi_v<f32>;
        const Vec3 dir(rr * std::cos(phi), z, rr * std::sin(phi));
        Sample s;
        s.dir = dir;
        if (const auto hit = geo.empty() ? std::nullopt : geo.raycast(listener, dir, kMaxRange)) {
            s.hit = true;
            s.distance = hit->distance;
            s.normal = hit->normal;
            s.cos_incidence = std::abs(glm::dot(hit->normal, dir));
            s.absorption = std::clamp(geo.surface_absorption(hit->box), 0.0f, 1.0f);
            s.ground = hit->ground;
        } else {
            s.distance = kMaxRange;
        }
        ring_[head_] = s;
        head_ = (head_ + 1) % kHistory;
        count_ = (std::min)(count_ + 1, kHistory);
    }
}

RoomEstimate AcousticTracer::room() const {
    RoomEstimate out;
    if (count_ == 0) return out;
    std::vector<f32> hits;
    hits.reserve(count_);
    u32 ground = 0, enclosing = 0;
    for (u32 i = 0; i < count_; ++i) {
        if (!ring_[i].hit) continue;
        hits.push_back(ring_[i].distance);
        ++(ring_[i].ground ? ground : enclosing);
    }
    // ECR-A01: ground (mesh floors hit from above) reflects but does not enclose: open terrain
    // stays a free field (box-only geometry has no ground, so this equals hits / rays there).
    out.enclosure = ground < count_ ? static_cast<f32>(enclosing) / static_cast<f32>(count_ - ground) : 0.0f;
    if (enclosing == 0) return out; // free field: no reverb
    std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(hits.size() / 2), hits.end());
    const f32 open_d = hits[hits.size() / 2]; // an opening sits about as far as the walls
    f64 vol = 0.0, area = 0.0, absorbed = 0.0;
    for (u32 i = 0; i < count_; ++i) {
        const Sample& s = ring_[i];
        const f64 d = s.hit ? s.distance : open_d;
        const f64 a = d * d / (s.hit ? (std::max)(s.cos_incidence, 0.25f) : 1.0f);
        vol += d * d * d;
        area += a;
        absorbed += a * (s.hit ? s.absorption : 1.0f);
    }
    const f64 w = 4.0 * std::numbers::pi / static_cast<f64>(count_);
    out.volume_m3 = static_cast<f32>(vol * w / 3.0);
    const f64 surface = area * w;
    out.absorption = static_cast<f32>(absorbed / area);
    out.mean_free_path_m = static_cast<f32>(4.0 * out.volume_m3 / surface);
    const f64 alpha = std::clamp(static_cast<f64>(out.absorption), 0.01, 0.95);
    out.rt60_s = static_cast<f32>(std::clamp(0.161 * out.volume_m3 / (-surface * std::log(1.0 - alpha)), 0.05, 10.0));
    return out;
}

std::vector<EarlyTap> AcousticTracer::early_taps() const {
    struct Bin {
        f32 dist = 1e30f;
        f32 absorption = 0.0f;
        u32 support = 0;
        Vec3 normal{0.0f};
    };
    std::array<Bin, 6> bins{};
    for (u32 i = 0; i < count_; ++i) {
        const Sample& s = ring_[i];
        if (!s.hit || s.ground || s.cos_incidence < 0.7f) continue; // near-specular walls / ceilings only
        const Vec3 n = s.normal;
        const Vec3 an = glm::abs(n);
        const int axis = an.x > an.y ? (an.x > an.z ? 0 : 2) : (an.y > an.z ? 1 : 2);
        Bin& b = bins[static_cast<usize>(axis * 2 + (n[axis] > 0.0f ? 1 : 0))];
        const f32 perp = s.distance * s.cos_incidence; // distance to the reflecting plane
        b.absorption += s.absorption;
        ++b.support;
        if (perp < b.dist) {
            b.dist = perp;
            b.normal = n;
        }
    }
    std::vector<EarlyTap> taps;
    const f32 expected = static_cast<f32>(count_) * 0.1f; // a wall's 45 deg cap holds ~15% of rays
    for (const Bin& b : bins) {
        if (b.support == 0 || static_cast<f32>(b.support) < 0.25f * expected) continue;
        const f32 alpha = b.absorption / static_cast<f32>(b.support);
        const f32 coverage = std::clamp(static_cast<f32>(b.support) / expected, 0.0f, 1.0f);
        const f32 gain = std::sqrt(1.0f - alpha) * 2.0f / (2.0f + 2.0f * b.dist) * coverage;
        if (gain < 0.02f) continue;
        taps.push_back({2.0f * b.dist / kSpeedOfSound, gain, -b.normal});
    }
    std::ranges::sort(taps, [](const EarlyTap& a, const EarlyTap& b) { return a.gain > b.gain; });
    return taps;
}

// ---- sound paths ------------------------------------------------------------------------------

f32 maekawa_attenuation_db(f32 delta_m, f32 hz) {
    const f32 n = 2.0f * (std::max)(delta_m, 0.0f) * hz / kSpeedOfSound; // Fresnel number
    return 10.0f * std::log10(3.0f + 20.0f * n);
}

SoundPath find_sound_path(const AcousticGeometry& geo, const Vec3& listener, const Vec3& source) {
    SoundPath out;
    out.apparent_position = source;
    const f32 direct = glm::length(source - listener);
    out.path_length_m = direct;
    std::array<u32, 4> boxes{};
    const u32 n = (geo.empty() || direct < 0.05f) ? 0u : geo.blockers(listener, source, boxes);
    if (n == 0) return out;
    out.occluded = true;

    // Transmission through every blocker: walls pass the lows.
    f32 trans_db = 0.0f;
    for (u32 i = 0; i < n; ++i) trans_db += (std::min)(geo.surface_transmission_db(boxes[i]), 0.0f);
    out.gain = std::pow(10.0f, trans_db / 20.0f);
    out.lowpass_hz = 1200.0f / static_cast<f32>(n);

    // Edge diffraction around the first two blockers: 1-edge and same-face 2-edge paths.
    struct Cand {
        f32 len;
        Vec3 p1, p2;
        bool two;
    };
    std::vector<Cand> cands;
    bool mesh_blocker = false;
    for (u32 bi = 0; bi < (std::min)(n, 2u); ++bi) {
        if (!geo.is_box(boxes[bi])) {
            mesh_blocker = true;
            continue;
        }
        const Vec3 c = geo.boxes()[boxes[bi]].center;
        auto edges = geo.box_edges(boxes[bi]);
        for (auto& e : edges) { // lift edges 3 cm off the box so the path clears its faces
            const Vec3 mid = 0.5f * (e[0] + e[1]);
            const Vec3 axis = glm::normalize(e[1] - e[0]);
            Vec3 out_dir = mid - c;
            out_dir -= axis * glm::dot(out_dir, axis);
            const f32 l = glm::length(out_dir);
            if (l > 1e-6f) {
                e[0] += out_dir / l * 0.03f;
                e[1] += out_dir / l * 0.03f;
            }
        }
        for (int i = 0; i < 12; ++i) {
            const auto& e = edges[static_cast<usize>(i)];
            const Vec3 p = closest_detour(listener, source, e[0], e[1]);
            cands.push_back({glm::length(p - listener) + glm::length(source - p), p, p, false});
            const int axis = i / 4, k = i % 4;
            for (const int partner : {axis * 4 + (k ^ 1), axis * 4 + (k ^ 2)}) {
                const auto& e2 = edges[static_cast<usize>(partner)];
                Vec3 p1 = 0.5f * (e[0] + e[1]), p2 = 0.5f * (e2[0] + e2[1]);
                for (int it = 0; it < 4; ++it) {
                    p1 = closest_detour(listener, p2, e[0], e[1]);
                    p2 = closest_detour(p1, source, e2[0], e2[1]);
                }
                cands.push_back({glm::length(p1 - listener) + glm::length(p2 - p1) + glm::length(source - p2), p1, p2,
                                 true});
            }
        }
    }
    if (mesh_blocker) {
        // ECR-A01: meshes / terrain have no box edges: diffract over the ridge. The top surface is
        // sampled along the path; the highest one (and the highest well apart from it) becomes a
        // horizontal edge across the path 0.3 m above the surface (1- and 2-edge candidates).
        constexpr int kSamples = 24;
        const Vec3 along = source - listener;
        Vec3 side(-along.z, 0.0f, along.x);
        const f32 side_len = glm::length(side);
        side = side_len > 1e-4f ? side / side_len : Vec3(1.0f, 0.0f, 0.0f);
        std::array<f32, kSamples> excess{};
        std::array<Vec3, kSamples> ridge{};
        int top = -1;
        for (int i = 0; i < kSamples; ++i) {
            const f32 t = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kSamples);
            const Vec3 p = listener + along * t;
            excess[static_cast<usize>(i)] = -1e30f;
            if (const auto h = geo.top_height(p.x, p.z); h && *h > p.y) {
                excess[static_cast<usize>(i)] = *h - p.y;
                ridge[static_cast<usize>(i)] = Vec3(p.x, *h + 0.3f, p.z);
                if (top < 0 || excess[static_cast<usize>(i)] > excess[static_cast<usize>(top)]) top = i;
            }
        }
        if (top >= 0) {
            // Refine a coarse sample to the crest between its neighbours (thin ridges fall between samples).
            const auto refine = [&](int i) {
                Vec3 best = ridge[static_cast<usize>(i)];
                for (int k = 0; k <= 16; ++k) {
                    const f32 t = (static_cast<f32>(i) + static_cast<f32>(k) / 8.0f - 0.5f) / static_cast<f32>(kSamples);
                    if (t <= 0.0f || t >= 1.0f) continue;
                    const Vec3 q = listener + along * t;
                    if (const auto h = geo.top_height(q.x, q.z); h && *h + 0.3f > best.y) best = Vec3(q.x, *h + 0.3f, q.z);
                }
                return best;
            };
            ridge[static_cast<usize>(top)] = refine(top);
            constexpr f32 kHalfEdge = 8.0f;
            const auto edge_point = [&](const Vec3& from, const Vec3& to, const Vec3& r) {
                return closest_detour(from, to, r - side * kHalfEdge, r + side * kHalfEdge);
            };
            const Vec3 p = edge_point(listener, source, ridge[static_cast<usize>(top)]);
            cands.push_back({glm::length(p - listener) + glm::length(source - p), p, p, false});
            int second = -1;
            for (int i = 0; i < kSamples; ++i) {
                if (std::abs(i - top) < 3 || excess[static_cast<usize>(i)] <= 0.0f) continue;
                if (second < 0 || excess[static_cast<usize>(i)] > excess[static_cast<usize>(second)]) second = i;
            }
            if (second >= 0) {
                ridge[static_cast<usize>(second)] = refine(second);
                const Vec3 ra = ridge[static_cast<usize>((std::min)(top, second))];
                const Vec3 rb = ridge[static_cast<usize>((std::max)(top, second))];
                Vec3 p1 = ra, p2 = rb;
                for (int it = 0; it < 4; ++it) {
                    p1 = edge_point(listener, p2, ra);
                    p2 = edge_point(p1, source, rb);
                }
                cands.push_back({glm::length(p1 - listener) + glm::length(p2 - p1) + glm::length(source - p2), p1, p2,
                                 true});
            }
        }
    }
    std::ranges::sort(cands, [](const Cand& a, const Cand& b) { return a.len < b.len; });
    int checks = 0;
    for (const Cand& cd : cands) {
        if (++checks > 24) break; // bounded visibility tests (shortest first)
        if (geo.occluded(listener, cd.p1) || geo.occluded(cd.p2, source) || (cd.two && geo.occluded(cd.p1, cd.p2))) {
            continue;
        }
        const f32 delta = cd.len - direct;
        // Broadband gain at 250 Hz; the low-pass sits where the barrier is 6 dB deeper (Maekawa
        // rises ~3 dB/octave for large Fresnel numbers, so big detours end near 1 kHz).
        const f32 a_ref = maekawa_attenuation_db(delta, kDiffractionRefHz);
        const f32 gain_d = std::pow(10.0f, -a_ref / 20.0f);
        if (gain_d <= out.gain) break; // transmission is louder than the best detour
        const f32 n_ref = 2.0f * delta * kDiffractionRefHz / kSpeedOfSound;
        const f32 n_cut = ((3.0f + 20.0f * n_ref) * 3.981f - 3.0f) / 20.0f;
        out.lowpass_hz = std::clamp(n_cut * kSpeedOfSound / (2.0f * (std::max)(delta, 1e-3f)), 400.0f, 20000.0f);
        out.gain = gain_d;
        out.diffracted = true;
        out.path_length_m = cd.len;
        out.apparent_position = listener + glm::normalize(cd.p1 - listener) * cd.len;
        break;
    }
    return out;
}

} // namespace yr::audio
