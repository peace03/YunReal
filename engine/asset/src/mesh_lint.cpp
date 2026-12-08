// Mechanical lint of multi-part assemblies (see mesh_lint.hpp).
//
// 1. watertight: manifold status, positive volume, edge pairing
// 2. penetration: depth of (A ^ B) = smallest extent of the intersection's bounding box
// 3. thin wall: bounding box minimum, then inward ray probes from triangle centroids
// 4. floating / disconnected: contact graph (overlap or MinGap <= tolerance) searched from the
//    ground; each unreachable island is reported once, classified by what is nearest to it.

#include "yunreal/asset/mesh_lint.hpp"

#include "mesh_lint_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <format>
#include <map>
#include <utility>

namespace yr::asset {

namespace {

using namespace lint_detail;

constexpr f64 kVolumeEpsilon = 1e-12;
/// An island is "floating" when the support right below it is about as near as anything else.
constexpr f64 kFloatingSlack = 2.0;

struct Part {
    const PartMesh* mesh = nullptr;
    Manifold solid;
    Aabb box;
    f64 volume = 0.0;
    bool valid = false;
};

[[nodiscard]] bool pair_listed(const std::vector<std::array<std::string, 2>>& pairs,
                               const std::string& a, const std::string& b) {
    return std::ranges::any_of(pairs, [&](const auto& p) {
        return (p[0] == a && p[1] == b) || (p[0] == b && p[1] == a);
    });
}

[[nodiscard]] std::string mm(f64 meters) { return std::format("{:.1f} mm", meters * 1000.0); }

void check_watertight(Part& part, MeshLintReport& report) {
    const PartMesh& mesh = *part.mesh;
    const auto status = part.solid.Status();
    const u32 bad_edges = bad_edge_count(mesh);
    if (status != Manifold::Error::NoError || bad_edges > 0) {
        report.defects.push_back({
            .type = "non_manifold", .part = mesh.name, .value = static_cast<f64>(bad_edges),
            .unit = "edges",
            .hint = std::format("{}: close the open / non-manifold edges (build the part from closed "
                                "primitives and booleans)", csg_detail::status_name(status))});
        return;
    }
    part.volume = part.solid.Volume();
    if (!(part.volume > kVolumeEpsilon)) {
        report.defects.push_back({.type = "empty_volume", .part = mesh.name, .value = part.volume,
                                  .unit = "m3",
                                  .hint = "the part encloses no volume (a difference removed "
                                          "everything, or faces point inward)"});
        return;
    }
    part.valid = true;
    // Separate solids inside one part (a stone not touching the rest of its wall) are islands the
    // contact graph cannot see; enclosed voids have negative volume and do not count.
    const auto pieces = part.solid.Decompose();
    const auto solids = std::ranges::count_if(pieces, [](const Manifold& m) { return m.Volume() > kVolumeEpsilon; });
    if (solids > 1) {
        report.defects.push_back({
            .type = "disconnected", .part = mesh.name, .other_part = mesh.name,
            .value = static_cast<f64>(solids), .unit = "pieces",
            .hint = std::format("the part consists of {} separate solids; overlap them in a union or "
                                "split them into their own parts", solids)});
    }
}

void check_thickness(const Part& part, const MeshLintOptions& o, MeshLintReport& report) {
    f64 minimum = std::min({part.box.extent(0), part.box.extent(1), part.box.extent(2)});
    f64 fraction = 1.0;
    if (minimum >= o.min_thickness) {
        std::tie(minimum, fraction) = thinnest(thickness_probes(part.solid, *part.mesh), o.min_thickness);
        // A few thin probes are tips and edges of cones / bevels; a thin wall covers an area.
        if (fraction < 0.05) {
            return;
        }
    }
    if (minimum < o.min_thickness) {
        report.defects.push_back({
            .type = "thin_wall", .part = part.mesh->name, .value = minimum,
            .hint = std::format("wall {} thick over {:.0f}% of the surface; thicken to at least {}",
                                mm(minimum), fraction * 100.0, mm(o.min_thickness))});
    }
}

} // namespace

Result<MeshLintReport> lint_parts(std::span<const PartMesh> parts, const MeshLintOptions& o,
                                  u32 max_parts) {
    const auto start = std::chrono::steady_clock::now();
    if (parts.size() > max_parts) {
        return make_error(ErrorCode::InvalidArgument, std::format("More than {} parts.", max_parts));
    }
    for (const PartMesh& p : parts) {
        if (p.indices.size() % 3 != 0 ||
            std::ranges::any_of(p.indices, [&](u32 i) { return i >= p.positions.size(); })) {
            return make_error(ErrorCode::InvalidArgument, "Part has invalid triangle indices: " + p.name);
        }
    }
    MeshLintReport report{.part_count = static_cast<u32>(parts.size())};
    try {
        std::vector<Part> items(parts.size());
        for (std::size_t i = 0; i < parts.size(); ++i) {
            items[i].mesh = &parts[i];
            items[i].box = csg_detail::bounds_of(parts[i].positions);
            items[i].solid = csg_detail::to_manifold(parts[i]);
            check_watertight(items[i], report);
            if (items[i].valid) {
                check_thickness(items[i], o, report);
            }
        }

        // Contact graph; penetrations are reported per pair.
        const std::size_t n = items.size();
        std::vector<std::vector<std::size_t>> adjacent(n);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                const Part& a = items[i];
                const Part& b = items[j];
                if (!a.valid || !b.valid || !a.box.overlaps(b.box, o.contact_tolerance)) {
                    continue;
                }
                bool touching = false;
                const Manifold overlap = a.solid ^ b.solid;
                const f64 volume = overlap.Volume();
                if (volume > kVolumeEpsilon) {
                    touching = true;
                    const f64 depth = overlap_depth(overlap);
                    if (depth > o.max_penetration &&
                        !pair_listed(o.allowed_overlaps, a.mesh->name, b.mesh->name)) {
                        report.defects.push_back({
                            .type = "penetration", .part = a.mesh->name, .other_part = b.mesh->name,
                            .value = depth,
                            .hint = std::format("parts overlap {} deep ({:.3g} cm3); separate them "
                                                "to touch, or list the pair in allowed_overlaps",
                                                mm(depth), volume * 1e6)});
                    }
                } else {
                    touching = a.solid.MinGap(b.solid, o.contact_tolerance * 2.0) <= o.contact_tolerance;
                }
                if (touching) {
                    ++report.contact_count;
                    adjacent[i].push_back(j);
                    adjacent[j].push_back(i);
                }
            }
        }

        // Roots: ground contacts and anchored parts (or the largest part without a ground).
        std::vector<bool> reached(n, false);
        std::deque<std::size_t> queue;
        const auto seed = [&](std::size_t i) {
            if (!reached[i]) {
                reached[i] = true;
                queue.push_back(i);
            }
        };
        for (std::size_t i = 0; i < n; ++i) {
            if (!items[i].valid) {
                continue;
            }
            const bool anchored = std::ranges::find(o.anchored_parts, items[i].mesh->name) !=
                                  o.anchored_parts.end();
            const bool grounded = o.require_ground && items[i].box.min[1] <= o.ground_y + o.contact_tolerance;
            if (grounded) {
                report.grounded_parts.push_back(items[i].mesh->name);
            }
            if (anchored || grounded) {
                seed(i);
            }
        }
        if (!o.require_ground && queue.empty()) {
            std::size_t largest = n;
            for (std::size_t i = 0; i < n; ++i) {
                if (items[i].valid && (largest == n || items[i].volume > items[largest].volume)) {
                    largest = i;
                }
            }
            if (largest < n) {
                seed(largest);
            }
        }
        const auto flood = [&](std::vector<bool>& seen, std::deque<std::size_t>& q) {
            while (!q.empty()) {
                const std::size_t i = q.front();
                q.pop_front();
                for (const std::size_t j : adjacent[i]) {
                    if (!seen[j]) {
                        seen[j] = true;
                        q.push_back(j);
                    }
                }
            }
        };
        flood(reached, queue);

        if (o.single_assembly) {
            // Keep only the reached component with the largest volume.
            std::vector<bool> main(n, false);
            std::size_t best = n;
            f64 best_volume = -1.0;
            std::vector<bool> visited(n, false);
            for (std::size_t i = 0; i < n; ++i) {
                if (!reached[i] || visited[i]) {
                    continue;
                }
                std::vector<bool> comp(n, false);
                comp[i] = true;
                std::deque<std::size_t> q{i};
                flood(comp, q);
                f64 volume = 0.0;
                for (std::size_t k = 0; k < n; ++k) {
                    if (comp[k]) {
                        visited[k] = true;
                        volume += items[k].volume;
                    }
                }
                if (volume > best_volume) {
                    best_volume = volume;
                    best = i;
                    main = comp;
                }
            }
            if (best < n) {
                reached = main;
            }
        }

        // Each unreached island once: classify by its nearest support.
        std::vector<bool> reported(n, false);
        for (std::size_t i = 0; i < n; ++i) {
            if (!items[i].valid || reached[i] || reported[i]) {
                continue;
            }
            std::vector<bool> island(n, false);
            island[i] = true;
            std::deque<std::size_t> q{i};
            flood(island, q);
            MeshLintDefect defect{.type = "disconnected"};
            f64 best_below = HUGE_VAL, best_near = HUGE_VAL;
            std::string below_name, near_name, below_part, near_part;
            for (std::size_t k = 0; k < n; ++k) {
                if (!island[k]) {
                    continue;
                }
                reported[k] = true;
                defect.parts.push_back(items[k].mesh->name);
                const Part& p = items[k];
                // The ground supports an island only when it hovers over it (a grounded island of a
                // single assembly is disconnected, not floating).
                const f64 ground_gap = p.box.min[1] - o.ground_y;
                if (o.require_ground && ground_gap > o.contact_tolerance) {
                    if (ground_gap < best_below) { best_below = ground_gap; below_name = "ground"; below_part = p.mesh->name; }
                    if (ground_gap < best_near) { best_near = ground_gap; near_name = "ground"; near_part = p.mesh->name; }
                }
                for (std::size_t r = 0; r < n; ++r) {
                    if (!reached[r]) {
                        continue;
                    }
                    const Part& s = items[r];
                    if (s.box.overlaps_xz(p.box) && s.box.max[1] <= p.box.min[1] + o.max_penetration) {
                        const f64 g = p.box.min[1] - s.box.max[1];
                        if (g < best_below) { best_below = g; below_name = s.mesh->name; below_part = p.mesh->name; }
                    }
                    if (box_distance(p.box, s.box) >= best_near) {
                        continue; // cannot be nearer
                    }
                    // MinGap tests face pairs within the search length: bound it by a real
                    // surface-to-surface distance so far islands stay cheap.
                    const f64 search = std::min(best_near, vertex_distance_bound(*p.mesh, *s.mesh, s.box));
                    const f64 g = p.solid.MinGap(s.solid, search);
                    if (g < best_near) { best_near = g; near_name = s.mesh->name; near_part = p.mesh->name; }
                }
            }
            if (std::isfinite(best_below) && best_below <= kFloatingSlack * best_near + 1e-4) {
                defect.type = "floating";
                defect.part = below_part;
                defect.other_part = below_name;
                defect.value = std::max(best_below, 0.0);
                defect.hint = std::format("hovers {} above {}; lower it by that much so it rests on it",
                                          mm(defect.value), below_name);
            } else {
                defect.part = near_part;
                defect.other_part = near_name;
                defect.value = std::isfinite(best_near) ? best_near : 0.0;
                defect.hint = near_name.empty()
                                  ? std::string("no supported part to attach to")
                                  : std::format("{} away from the nearest supported part {}; move it "
                                                "to touch or add a connecting part",
                                                mm(defect.value), near_name);
            }
            report.defects.push_back(std::move(defect));
        }
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Mesh lint failed.", e.what());
    }
    report.ok = report.defects.empty();
    report.lint_ms = csg_detail::elapsed_ms(start);
    return report;
}

} // namespace yr::asset
