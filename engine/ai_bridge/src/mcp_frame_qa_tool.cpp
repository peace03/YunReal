// camera.frame_qa: render-free camera framing / near-plane / horizon diagnostics of the live
// scene. Never edits the scene; fixes come back as RFC 6902 patches.

#include "mcp_asset_internal.hpp"
#include "qa_gate.hpp"

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/scene/camera_frame_qa.hpp"

#include <algorithm>
#include <map>

namespace yr::ai_bridge {

namespace frame_qa_detail {

using namespace asset_tools_detail;
namespace gate = qa_gate;

struct CameraKey {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_euler_deg{0.0f, 0.0f, 0.0f};
    std::optional<f32> fov_deg;
    std::optional<f32> near_plane;
};

struct Params {
    std::optional<std::string> camera_entity;
    std::optional<std::vector<CameraKey>> camera_keys;
    std::optional<std::vector<std::string>> target_entities;
    f32 near_clearance = 0.3f;
    f32 framing_margin = 0.05f;
    std::string output_mode = "full";
    bool compact = false;
    u32 max_issues = gate::kDefaultMaxIssues;
    std::optional<f32> aspect;
    std::optional<f32> min_coverage;
    std::optional<f32> max_coverage;
    std::optional<f32> max_horizon_roll_deg;
};

struct FullResponse {
    bool passed = true;
    std::string status = "pass";
    std::string camera_source; ///< "entity" | "keys"
    std::string camera_entity;
    u32 shot_count = 0;
    f32 worst_horizon_roll_deg = 0.0f;
    std::vector<scene::FrameQaShot> shots;
    std::vector<scene::FrameQaFailure> failures;
    std::vector<scene::FrameQaSpan> out_of_frame_spans;
    std::vector<scene::FrameQaSpan> near_penetration_spans;
    std::vector<gate::GatePatchOp> suggested_patches;
    std::vector<scene::FrameQaFix> fixes;
    f64 eval_ms = 0.0;
};

[[nodiscard]] int priority(const std::string& code) {
    static const std::map<std::string, int> order{
        {"near_penetration_terrain", 0}, {"near_penetration_entity", 1}, {"target_out_of_frame", 2},
        {"framing_margin", 3},           {"coverage_low", 4},            {"coverage_high", 5},
        {"horizon_roll", 6}};
    const auto it = order.find(code);
    return it == order.end() ? 9 : it->second;
}

[[nodiscard]] std::string advice(const scene::FrameQaFailure& f) {
    if (f.code == "near_penetration_terrain") {
        return "raise the camera above the terrain";
    }
    if (f.code == "near_penetration_entity") {
        return "move the camera out of " + f.target;
    }
    if (f.code == "target_out_of_frame") {
        return "re-aim at " + f.target;
    }
    if (f.code == "framing_margin") {
        return "pull back or re-aim";
    }
    if (f.code == "coverage_low") {
        return "move closer to the subject";
    }
    if (f.code == "coverage_high") {
        return "move back from the subject";
    }
    return "set the camera roll to 0";
}

/// One gate failure per (code, target): the worst value and the shot range.
[[nodiscard]] std::vector<gate::GateFailure> group_failures(const std::vector<scene::FrameQaFailure>& failures) {
    struct Group {
        scene::FrameQaFailure worst;
        u32 first = 0;
        u32 last = 0;
        u32 count = 0;
    };
    std::vector<Group> groups;
    for (const auto& f : failures) {
        const bool higher_is_worse = f.code == "coverage_high" || f.code == "horizon_roll";
        const auto it = std::ranges::find_if(groups, [&](const Group& g) {
            return g.worst.code == f.code && g.worst.target == f.target;
        });
        if (it == groups.end()) {
            groups.push_back({f, f.shot, f.shot, 1});
            continue;
        }
        it->first = (std::min)(it->first, f.shot);
        it->last = (std::max)(it->last, f.shot);
        ++it->count;
        if (higher_is_worse ? f.value > it->worst.value : f.value < it->worst.value) {
            it->worst.value = f.value;
        }
    }
    std::ranges::stable_sort(groups, [](const Group& a, const Group& b) {
        return priority(a.worst.code) < priority(b.worst.code);
    });
    std::vector<gate::GateFailure> out;
    for (const Group& g : groups) {
        std::string fix = (g.first == g.last ? "shot " + std::to_string(g.first)
                                             : "shots " + std::to_string(g.first) + "-" + std::to_string(g.last)) +
                          ": " + advice(g.worst);
        out.push_back(gate::GateFailure{.code = g.worst.code,
                                        .metric = g.worst.metric,
                                        .value = g.worst.value,
                                        .limit = g.worst.limit,
                                        .target = g.worst.target.empty() ? std::nullopt
                                                                         : std::optional<std::string>(g.worst.target),
                                        .fix = std::move(fix)});
    }
    return out;
}

[[nodiscard]] std::array<f32, 3> rounded(const std::array<f32, 3>& a) {
    return {static_cast<f32>(gate::round4(a[0])), static_cast<f32>(gate::round4(a[1])),
            static_cast<f32>(gate::round4(a[2]))};
}

[[nodiscard]] std::vector<gate::GatePatchOp> make_patches(const std::vector<scene::FrameQaFix>& fixes,
                                                          const std::function<std::string(u32)>& base_path) {
    std::vector<gate::GatePatchOp> ops;
    for (const auto& fix : fixes) {
        if (!fix.resolved) {
            continue;
        }
        const std::string base = base_path(fix.shot);
        ops.push_back({"replace", base + "/position", gate::raw_value(rounded(fix.pose.position))});
        ops.push_back({"replace", base + "/rotation_euler_deg", gate::raw_value(rounded(fix.pose.rotation_euler_deg))});
    }
    return ops;
}

[[nodiscard]] Result<std::string> run(ecs::World& world, const McpEngineHooks& hooks, std::string_view params_json) {
    auto p = parse_params<Params>(params_json.empty() ? "{}" : params_json, "camera.frame_qa");
    if (!p) {
        return std::unexpected(p.error());
    }
    auto gate_mode = gate::parse_output_mode(p->output_mode);
    if (!gate_mode) {
        return std::unexpected(gate_mode.error());
    }
    if (p->camera_entity && p->camera_keys) {
        return make_error(ErrorCode::InvalidArgument, "Give camera_entity or camera_keys, not both.");
    }
    auto json = ecs::save_scene_json(world);
    if (!json) {
        return std::unexpected(json.error());
    }
    auto doc = ecs::parse_scene_document(*json);
    if (!doc) {
        return std::unexpected(doc.error());
    }

    scene::TerrainHeightFn terrain;
    if (hooks.terrain_height_fn) {
        auto fn = hooks.terrain_height_fn();
        if (!fn) {
            return std::unexpected(fn.error());
        }
        terrain = std::move(*fn);
    }
    auto qa_scene = scene::collect_frame_qa_scene(*doc, p->target_entities.value_or(std::vector<std::string>{}),
                                                  std::move(terrain));
    if (!qa_scene) {
        return std::unexpected(qa_scene.error());
    }
    scene::FrameQaOptions options{.near_clearance = p->near_clearance, .framing_margin = p->framing_margin};
    if (p->aspect) {
        options.aspect = *p->aspect;
    }
    if (p->min_coverage) {
        options.min_coverage = *p->min_coverage;
    }
    if (p->max_coverage) {
        options.max_coverage = *p->max_coverage;
    }
    if (p->max_horizon_roll_deg) {
        options.max_horizon_roll_deg = *p->max_horizon_roll_deg;
    }

    // Poses: the named / primary camera entity, or the keyframe sequence.
    std::vector<scene::FrameQaPose> poses;
    FullResponse resp;
    std::function<std::string(u32)> base_path;
    if (p->camera_keys) {
        auto cam = scene::find_frame_qa_camera(*doc, "");
        const scene::FrameQaPose like = cam ? cam->pose : scene::FrameQaPose{};
        for (const CameraKey& k : *p->camera_keys) {
            poses.push_back({.position = k.position,
                             .rotation_euler_deg = k.rotation_euler_deg,
                             .fov_deg = k.fov_deg.value_or(like.fov_deg),
                             .near_plane = k.near_plane.value_or(like.near_plane)});
        }
        resp.camera_source = "keys";
        base_path = [](u32 i) { return "/camera_keys/" + std::to_string(i); };
    } else {
        auto cam = scene::find_frame_qa_camera(*doc, p->camera_entity.value_or(""));
        if (!cam) {
            return std::unexpected(cam.error());
        }
        poses.push_back(cam->pose);
        resp.camera_source = "entity";
        resp.camera_entity = cam->entity;
        const auto it = std::ranges::find(doc->entities, cam->entity, &ecs::SceneEntityDesc::id);
        const bool in_components = it->components && it->components->transform;
        const std::string path = "/entities/" + std::to_string(it - doc->entities.begin()) +
                                 (in_components ? "/components" : "/overrides") + "/Transform";
        base_path = [path](u32) { return path; };
    }

    auto report = scene::run_frame_qa(*qa_scene, poses, options);
    if (!report) {
        return std::unexpected(report.error());
    }
    auto patches = make_patches(report->fixes, base_path);

    if (*gate_mode) {
        gate::GateReport g;
        g.passed = report->passed;
        g.failures = group_failures(report->failures);
        g.suggested_patches = std::move(patches);
        return gate::serialize_gate(std::move(g), p->max_issues);
    }
    resp.passed = report->passed;
    resp.status = report->passed ? "pass" : "fail";
    resp.shot_count = static_cast<u32>(report->shots.size());
    for (const auto& s : report->shots) {
        resp.worst_horizon_roll_deg = (std::max)(resp.worst_horizon_roll_deg, std::abs(s.horizon_roll_deg));
    }
    resp.shots = std::move(report->shots);
    if (p->compact) {
        std::erase_if(resp.shots, [](const scene::FrameQaShot& s) { return s.passed; });
    }
    resp.failures = std::move(report->failures);
    resp.out_of_frame_spans = std::move(report->out_of_frame_spans);
    resp.near_penetration_spans = std::move(report->near_penetration_spans);
    resp.suggested_patches = std::move(patches);
    if (!p->compact) {
        resp.fixes = std::move(report->fixes);
    }
    resp.eval_ms = report->eval_ms;
    return to_json(resp);
}

} // namespace frame_qa_detail

void register_frame_qa_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks, ecs::World& world) {
    registry.register_tool(
        McpToolInfo{
            .name = "camera.frame_qa",
            .description =
                "Render-free camera check of the live scene: screen_coverage / headroom of the targets, "
                "out_of_frame_spans, near_penetration_spans (terrain, walls, props), horizon_roll_deg. "
                "Never edits the scene; returns passed, failures and suggested_patches (RFC 6902). "
                "output_mode \"gate\" returns a short verdict (<= 1800 bytes).",
            .input_schema_json =
                R"({"type":"object","properties":{"camera_entity":{"type":"string","description":"Camera entity id; default the primary camera."},"camera_keys":{"type":"array","maxItems":256,"items":{"type":"object","properties":{"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"rotation_euler_deg":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fov_deg":{"type":"number"},"near_plane":{"type":"number"}},"required":["position","rotation_euler_deg"]}},"target_entities":{"type":"array","items":{"type":"string"},"description":"Subjects; default the main props of the scene."},"near_clearance":{"type":"number","default":0.3},"framing_margin":{"type":"number","default":0.05,"minimum":0,"maximum":0.5},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"compact":{"type":"boolean","default":false},"max_issues":{"type":"integer","default":8},"aspect":{"type":"number"},"min_coverage":{"type":"number"},"max_coverage":{"type":"number"},"max_horizon_roll_deg":{"type":"number"}}})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            return frame_qa_detail::run(world, hooks, params_json);
        });
}

} // namespace yr::ai_bridge
