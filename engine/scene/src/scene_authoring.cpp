#include "yunreal/scene/scene_authoring.hpp"

#include "yunreal/core/rng.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace yr::scene {

// ---------------------------------------------------------------------------
// SceneCheckpointStack
// ---------------------------------------------------------------------------

SceneCheckpointStack::SceneCheckpointStack(usize max_depth) noexcept
    : max_depth_(std::max<usize>(max_depth, 1)) {}

std::string SceneCheckpointStack::push(std::string label, std::string scene_json) {
    std::string id = "cp_" + std::to_string(next_id_++);
    entries_.push_back(Entry{.id = id, .label = std::move(label), .json = std::move(scene_json)});
    if (entries_.size() > max_depth_) {
        entries_.erase(entries_.begin());
    }
    return id;
}

Result<std::string> SceneCheckpointStack::rollback(std::string_view id_or_empty) {
    auto it = entries_.end();
    if (id_or_empty.empty()) {
        if (!entries_.empty()) {
            it = std::prev(entries_.end());
        }
    } else {
        it = std::ranges::find(entries_, id_or_empty, &Entry::id);
    }
    if (it == entries_.end()) {
        return make_error(ErrorCode::NotFound, "checkpoint not found", std::string(id_or_empty));
    }
    std::string json = it->json;
    entries_.erase(std::next(it), entries_.end());
    return json;
}

std::vector<CheckpointInfo> SceneCheckpointStack::list() const {
    std::vector<CheckpointInfo> out;
    out.reserve(entries_.size());
    for (const auto& e : entries_) {
        out.push_back(CheckpointInfo{.id = e.id, .label = e.label, .byte_size = e.json.size()});
    }
    return out;
}

// ---------------------------------------------------------------------------
// Grounded placement
// ---------------------------------------------------------------------------

namespace {

// ponytail: axis-aligned, ignores rotation_euler_deg and parent transforms; add OBB/world-space
// resolution when AI edits rotated or parented props.
using Half = std::array<f32, 3>;

constexpr f32 kEpsilon = 1e-4f;
constexpr u32 kMaxSpiralSteps = 32;
constexpr f32 kGoldenAngle = 2.39996323f;

Half estimate_half_extents(const ecs::SceneComponents& c) {
    const ecs::Transform t = c.transform.value_or(ecs::Transform{});
    const Half s{std::abs(t.scale[0]), std::abs(t.scale[1]), std::abs(t.scale[2])};
    if (!c.collider) {
        return {s[0] * 0.5f, s[1] * 0.5f, s[2] * 0.5f};
    }
    const ecs::Collider& col = *c.collider;
    if (col.shape == "sphere") {
        return {col.radius * s[0], col.radius * s[1], col.radius * s[2]};
    }
    if (col.shape == "capsule") {
        const f32 half_y = std::max(col.height * 0.5f, col.radius);
        return {col.radius * s[0], half_y * s[1], col.radius * s[2]};
    }
    return {std::abs(col.half_extents[0]) * s[0], std::abs(col.half_extents[1]) * s[1],
            std::abs(col.half_extents[2]) * s[2]};
}

struct Box {
    const std::string* id = nullptr;
    std::array<f32, 3> center{};
    Half half{};
};

// The terrain (sampled through TerrainHeightFn) and entities that only configure the environment
// have no body to stand on, although they carry a Transform.
bool is_box_support(const ecs::SceneComponents& c) {
    if (c.terrain) {
        return false;
    }
    if (c.mesh_renderer || c.collider) {
        return true;
    }
    // Volumes, effects and sound zones scale their Transform to their extent: not a body either.
    return !(c.camera || c.directional_light || c.point_light || c.sky_atmosphere ||
             c.post_process_volume || c.water_surface || c.wind_settings || c.world_partition ||
             c.local_fog_volume || c.surface_wetness || c.waterfall || c.vfx_effect || c.decal || c.light_shaft ||
             c.reverb_zone || c.ambient_layer || c.audio_source || c.particle_emitter);
}

std::vector<Box> collect_boxes(const ecs::SceneDocument& doc, std::string_view exclude_id) {
    std::vector<Box> boxes;
    for (const auto& e : doc.entities) {
        if (e.id == exclude_id || !e.components || !e.components->transform ||
            !is_box_support(*e.components)) {
            continue;
        }
        boxes.push_back(Box{.id = &e.id,
                            .center = e.components->transform->position,
                            .half = estimate_half_extents(*e.components)});
    }
    return boxes;
}

bool contains_xz(const Box& b, f32 x, f32 z) {
    return std::abs(x - b.center[0]) <= b.half[0] && std::abs(z - b.center[2]) <= b.half[2];
}

bool all_finite(std::initializer_list<f32> values) {
    return std::ranges::all_of(values, [](f32 v) { return std::isfinite(v); });
}

bool overlaps_3d(const Box& a, const Box& b) {
    for (int i = 0; i < 3; ++i) {
        if (std::abs(a.center[i] - b.center[i]) >= a.half[i] + b.half[i] - kEpsilon) {
            return false;
        }
    }
    return true;
}

struct Support {
    f32 top_y = 0.0f;
    const std::string* id = nullptr;
    bool on_terrain = false;
};

// Highest of the terrain surface and the box tops under (x, z); `ground_y` when there is neither.
Support find_support(const std::vector<Box>& boxes, const TerrainHeightFn& terrain_height, f32 x,
                     f32 z, f32 ground_y) {
    std::optional<Support> best;
    if (terrain_height) {
        if (const auto h = terrain_height(x, z)) {
            best = Support{.top_y = *h, .on_terrain = true};
        }
    }
    for (const auto& b : boxes) {
        const f32 top = b.center[1] + b.half[1];
        if (contains_xz(b, x, z) && (!best || top > best->top_y)) {
            best = Support{.top_y = top, .id = b.id};
        }
    }
    return best.value_or(Support{.top_y = ground_y});
}

} // namespace

Result<GroundedPlaceResult> place_grounded(ecs::SceneDocument& doc,
                                           const GroundedPlaceRequest& req,
                                           const TerrainHeightFn& terrain_height) {
    if (req.entity_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "place_grounded: entity_id is empty");
    }
    if (!all_finite({req.x, req.z, req.default_ground_y, req.overlap_search_step, req.ground_radius_m,
                     req.sink_m}) ||
        req.overlap_search_step <= 0.0f || req.ground_radius_m < 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "place_grounded: non-finite coordinate or non-positive search step",
                          req.entity_id);
    }
    auto it = std::ranges::find(doc.entities, req.entity_id, &ecs::SceneEntityDesc::id);
    if (it == doc.entities.end() && !req.create_if_missing) {
        return make_error(ErrorCode::NotFound, "place_grounded: entity not found", req.entity_id);
    }

    const std::vector<Box> others = collect_boxes(doc, req.entity_id);
    const Box* fixed_support = nullptr;
    bool terrain_only = false;
    if (req.support_entity_id) {
        const auto target = std::ranges::find(doc.entities, *req.support_entity_id,
                                              &ecs::SceneEntityDesc::id);
        terrain_only = target != doc.entities.end() && target->components &&
                       target->components->terrain.has_value();
    }
    if (req.support_entity_id && !terrain_only) {
        const auto sit = std::ranges::find_if(
            others, [&](const Box& b) { return *b.id == *req.support_entity_id; });
        if (sit == others.end()) {
            return make_error(ErrorCode::NotFound, "place_grounded: support entity not found",
                              *req.support_entity_id);
        }
        fixed_support = &*sit;
    }

    ecs::SceneComponents probe_components;
    if (it != doc.entities.end() && it->components) {
        probe_components = *it->components;
    }
    const Half half = estimate_half_extents(probe_components);
    if (req.pivot != "center" && req.pivot != "base") {
        return make_error(ErrorCode::InvalidArgument, "place_grounded: pivot must be \"center\" or \"base\"",
                          req.pivot);
    }
    // The overlap box stays centred on the body; only the written pivot drops for "base".
    const f32 lift = half[1] - req.sink_m;
    const f32 pivot_drop = req.pivot == "base" ? half[1] : 0.0f;
    // Slope footprint: the lowest terrain height of the centre and 8 points on the circle.
    TerrainHeightFn footprint_height = terrain_height;
    if (terrain_height && req.ground_radius_m > 0.0f) {
        footprint_height = [&terrain_height, r = req.ground_radius_m](f32 x, f32 z) -> std::optional<f32> {
            std::optional<f32> low = terrain_height(x, z);
            for (u32 k = 0; k < 8; ++k) {
                const f32 a = static_cast<f32>(k) * 0.785398163f;
                if (const auto h = terrain_height(x + r * std::cos(a), z + r * std::sin(a)); h && (!low || *h < *low)) {
                    low = h;
                }
            }
            return low;
        };
    }

    const std::vector<Box> no_boxes;
    const auto evaluate = [&](f32 x, f32 z) {
        const Support s = fixed_support
                              ? Support{.top_y = fixed_support->center[1] + fixed_support->half[1],
                                        .id = fixed_support->id}
                              : find_support(terrain_only ? no_boxes : others, footprint_height, x, z,
                                             req.default_ground_y);
        return std::pair{Box{.center = {x, s.top_y + lift, z}, .half = half}, s};
    };
    const auto is_free = [&](const Box& candidate) {
        return std::ranges::none_of(others,
                                    [&](const Box& b) { return overlaps_3d(candidate, b); });
    };

    auto [box, support] = evaluate(req.x, req.z);
    bool shifted = false;
    if (req.avoid_overlap && !is_free(box)) {
        bool found = false;
        for (u32 k = 1; k <= kMaxSpiralSteps && !found; ++k) {
            // Vogel spiral: monotonically growing radius, evenly covering the disc.
            const f32 r = req.overlap_search_step * std::sqrt(static_cast<f32>(k));
            const f32 theta = kGoldenAngle * static_cast<f32>(k);
            auto [cand, cand_support] =
                evaluate(req.x + r * std::cos(theta), req.z + r * std::sin(theta));
            if (is_free(cand)) {
                box = cand;
                support = cand_support;
                found = true;
            }
        }
        if (!found) {
            return make_error(ErrorCode::InvalidArgument,
                              "place_grounded: no overlap-free spot within spiral search",
                              req.entity_id);
        }
        shifted = true;
    }

    // Guards against NaN/Inf already stored in the document (e.g. a broken support transform).
    if (!all_finite({box.center[0], box.center[1], box.center[2]})) {
        return make_error(ErrorCode::InvalidArgument,
                          "place_grounded: computed position is not finite", req.entity_id);
    }

    // Copy the support id before mutating doc.entities (Box ids point into it).
    GroundedPlaceResult result{
        .final_position = {box.center[0], box.center[1] - pivot_drop, box.center[2]},
        .support_entity_id = support.id ? std::optional<std::string>(*support.id) : std::nullopt,
        .shifted_for_overlap = shifted,
        .on_terrain = support.on_terrain,
    };

    if (it == doc.entities.end()) {
        doc.entities.push_back(ecs::SceneEntityDesc{.id = req.entity_id});
        it = std::prev(doc.entities.end());
    }
    if (!it->components) {
        it->components = ecs::SceneComponents{};
    }
    if (!it->components->transform) {
        it->components->transform = ecs::Transform{};
    }
    it->components->transform->position = result.final_position;
    return result;
}

Result<std::vector<std::string>> scatter_grounded(ecs::SceneDocument& doc,
                                                  const ScatterRequest& req,
                                                  const TerrainHeightFn& terrain_height) {
    if (!all_finite({req.min_x, req.max_x, req.min_z, req.max_z, req.min_spacing,
                     req.default_ground_y, req.scale[0], req.scale[1], req.scale[2]}) ||
        req.min_x > req.max_x || req.min_z > req.max_z || req.min_spacing < 0.0f ||
        req.scale[0] <= 0.0f || req.scale[1] <= 0.0f || req.scale[2] <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "scatter_grounded: invalid region");
    }

    ecs::SceneDocument work = doc;
    Rng rng(req.seed);
    std::vector<std::string> ids;
    std::vector<std::array<f32, 2>> placed;
    const f32 spacing_sq = req.min_spacing * req.min_spacing;

    for (u32 i = 0; i < req.count; ++i) {
        std::string id = req.id_prefix + "_" + std::to_string(i);
        if (std::ranges::find(work.entities, id, &ecs::SceneEntityDesc::id) !=
            work.entities.end()) {
            return make_error(ErrorCode::AlreadyExists, "scatter_grounded: id already exists", id);
        }

        bool done = false;
        for (u32 attempt = 0; attempt < req.max_attempts_per_entity && !done; ++attempt) {
            const f32 x = rng.range_f32(req.min_x, req.max_x);
            const f32 z = rng.range_f32(req.min_z, req.max_z);
            const bool spaced = std::ranges::none_of(placed, [&](const auto& p) {
                const f32 dx = p[0] - x;
                const f32 dz = p[1] - z;
                return dx * dx + dz * dz < spacing_sq;
            });
            if (!spaced) {
                continue;
            }
            ecs::SceneComponents comps;
            comps.transform = ecs::Transform{.scale = req.scale};
            work.entities.push_back(
                ecs::SceneEntityDesc{.id = id, .prefab = req.prefab, .components = comps});
            auto placed_result = place_grounded(work,
                                                GroundedPlaceRequest{
                                                    .entity_id = id,
                                                    .x = x,
                                                    .z = z,
                                                    .default_ground_y = req.default_ground_y,
                                                },
                                                terrain_height);
            if (!placed_result) {
                return std::unexpected(placed_result.error());
            }
            placed.push_back({x, z});
            ids.push_back(std::move(id));
            done = true;
        }
        if (!done) {
            return make_error(ErrorCode::InvalidArgument,
                              "scatter_grounded: could not satisfy min_spacing",
                              "placed " + std::to_string(i) + " of " + std::to_string(req.count));
        }
    }

    doc = std::move(work);
    return ids;
}

} // namespace yr::scene
