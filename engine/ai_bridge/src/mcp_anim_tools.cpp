// anim.import (glTF animations -> .yrclip.json), anim.edit (clip edit operations) and anim.qa
// (render-free motion QA: popping, jerk, foot slide, COM drift; gate patches are anim.qa `edits`).

#include "mcp_anim_internal.hpp"

#include "yunreal/animation/gltf_rig.hpp"

#include <format>

namespace yr::ai_bridge::anim_tools_detail {

using animation::ClipEditOp;

// Request / response types stay out of the anonymous namespace: glaze reflection needs linkage.

struct AnimImportParams {
    std::string source_path;
    std::optional<std::string> clip;
    std::optional<std::string> dest_dir;
    bool overwrite = false;
};

struct AnimImportedClip {
    std::string name;
    std::string path;
    f32 duration_sec = 0.0f;
    u64 keys = 0;
};

struct AnimImportResponse {
    bool ok = true;
    std::string source;
    u32 joint_count = 0;
    u32 mesh_vertex_count = 0;
    u32 ignored_channels = 0;
    std::vector<AnimImportedClip> clips;
};

struct AnimEditParams {
    std::optional<std::string> clip_path;
    std::optional<std::string> source_path;
    std::optional<std::string> clip;
    std::vector<ClipEditOp> ops;
    std::string out_path;
    bool overwrite = false;
};

struct AnimEditResponse {
    bool ok = true;
    std::string out_path;
    u32 ops_applied = 0;
    f32 duration_before = 0.0f;
    f32 duration_after = 0.0f;
    u64 keys_before = 0;
    u64 keys_after = 0;
};

struct AnimQaParams {
    std::optional<std::string> clip_path;
    std::optional<std::string> source_path;
    std::optional<std::string> clip;
    std::vector<ClipEditOp> edits;
    f32 fps = 30.0f;
    std::optional<animation::MotionQaOptions> options;
    std::string output_mode = "full";
    u32 max_issues = qa_gate::kDefaultMaxIssues;
};

struct AnimQaResponse {
    bool passed = true;
    std::string clip;
    u32 frame_count = 0;
    f32 fps = 0.0f;
    f32 ground_height = 0.0f;
    f64 max_angular_accel = 0.0;
    f64 max_jerk = 0.0;
    f64 max_slide_m = 0.0;
    f64 max_drift_m = 0.0;
    u32 failure_count = 0;
    u32 exempt_count = 0;
    std::vector<animation::MotionSpan> spans;
    u32 omitted_spans = 0;
    std::vector<animation::MotionFootStats> feet;
    std::vector<std::string> notes;
    std::vector<ClipEditOp> suggested_edits;
    u32 edits_applied = 0;
    f64 analyze_ms = 0.0;
};

namespace {

constexpr usize kMaxFullSpans = 64;

[[nodiscard]] std::string safe_stem(std::string s) {
    for (char& ch : s) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (!ok) ch = '_';
    }
    return s.empty() ? std::string("clip") : s;
}

[[nodiscard]] Result<std::string> import_clips(const McpEngineHooks& hooks, const fs::path& scene_dir, const AnimImportParams& p) {
    auto path = checked_path(hooks, scene_dir, p.source_path, {".gltf", ".glb"}, "source_path");
    if (!path) return std::unexpected(path.error());
    auto rig = animation::load_gltf_rig(to_utf8(*path));
    if (!rig) return std::unexpected(rig.error());
    AnimImportResponse resp{.source = p.source_path, .joint_count = static_cast<u32>(rig->skin.joints.size()),
                        .ignored_channels = rig->ignored_channels};
    for (const auto& m : rig->meshes) resp.mesh_vertex_count += static_cast<u32>(m.positions.size());
    const fs::path given = from_utf8(p.source_path);
    const std::string dir = p.dest_dir ? *p.dest_dir : to_utf8(given.parent_path());
    const std::string stem = safe_stem(to_utf8(given.stem()));
    // Validate everything before writing anything.
    std::vector<std::pair<std::string, LoadedClip>> out;
    for (auto& clip : rig->clips) {
        if (p.clip && clip.name != *p.clip) continue;
        LoadedClip lc{.skeleton = rig->skin.joints, .clip = clip, .source = p.source_path};
        if (auto v = validate_clip(lc); !v) return std::unexpected(v.error());
        const std::string file = (dir.empty() ? std::string() : dir + "/") + stem + "." + safe_stem(clip.name) + std::string(kClipSuffix);
        out.emplace_back(file, std::move(lc));
    }
    if (out.empty()) {
        return make_error(ErrorCode::NotFound, p.clip ? "No animation named " + *p.clip : std::string("The glTF has no animations."));
    }
    for (const auto& item : out) {
        if (!p.overwrite) {
            const std::string& file = item.first;
            auto target = checked_path(hooks, scene_dir, file, {kClipSuffix}, "dest_dir");
            std::error_code ec;
            if (!target) return std::unexpected(target.error());
            if (fs::exists(*target, ec)) {
                return make_error(ErrorCode::AlreadyExists, "Clip file exists (set overwrite to replace it): " + file);
            }
        }
    }
    for (const auto& [file, lc] : out) {
        auto stored = write_clip_file(hooks, scene_dir, file, lc, p.overwrite);
        if (!stored) return std::unexpected(stored.error());
        resp.clips.push_back({.name = lc.clip.name, .path = *stored, .duration_sec = lc.clip.duration_sec,
                              .keys = animation::clip_key_count(lc.clip)});
    }
    return to_json(resp);
}

[[nodiscard]] Result<std::string> edit_clip(const McpEngineHooks& hooks, const fs::path& scene_dir, const AnimEditParams& p) {
    if (p.ops.empty() || p.ops.size() > kMaxEditOps) {
        return make_error(ErrorCode::InvalidArgument, "ops must hold 1..64 clip edits.");
    }
    auto loaded = load_clip(hooks, scene_dir, {p.clip_path, p.source_path, p.clip});
    if (!loaded) return std::unexpected(loaded.error());
    AnimEditResponse resp{.duration_before = loaded->clip.duration_sec, .keys_before = animation::clip_key_count(loaded->clip)};
    auto edited = animation::apply_clip_edits(loaded->skeleton, loaded->clip, p.ops);
    if (!edited) return std::unexpected(edited.error());
    loaded->clip = std::move(*edited);
    if (auto v = validate_clip(*loaded); !v) return std::unexpected(v.error());
    auto stored = write_clip_file(hooks, scene_dir, p.out_path, *loaded, p.overwrite);
    if (!stored) return std::unexpected(stored.error());
    resp.out_path = *stored;
    resp.ops_applied = static_cast<u32>(p.ops.size());
    resp.duration_after = loaded->clip.duration_sec;
    resp.keys_after = animation::clip_key_count(loaded->clip);
    return to_json(resp);
}

[[nodiscard]] std::string metric_of(const std::string& kind) {
    if (kind == "popping") return "angular_accel_rad_s2";
    if (kind == "jerk") return "jerk_m_s3";
    if (kind == "foot_slide") return "slide_m";
    return "drift_m";
}

[[nodiscard]] std::string fix_of(const animation::MotionSpan& s) {
    if (s.kind == "popping") return "bridge or smooth " + s.target + " over the span (patch)";
    if (s.kind == "jerk") return "smooth all joints around the span (patch)";
    if (s.kind == "foot_slide") return "cancel the planted foot drift with a root translate_delta (patch)";
    return "lean the upper body back over the feet with rotate_delta (patch)";
}

[[nodiscard]] Result<std::string> run_qa(const McpEngineHooks& hooks, const fs::path& scene_dir, const AnimQaParams& p) {
    const auto start = std::chrono::steady_clock::now();
    auto gate_mode = qa_gate::parse_output_mode(p.output_mode);
    if (!gate_mode) return std::unexpected(gate_mode.error());
    if (p.edits.size() > kMaxEditOps) return make_error(ErrorCode::InvalidArgument, "edits holds at most 64 clip edits.");
    auto loaded = load_clip(hooks, scene_dir, {p.clip_path, p.source_path, p.clip});
    if (!loaded) return std::unexpected(loaded.error());
    if (!p.edits.empty()) {
        auto edited = animation::apply_clip_edits(loaded->skeleton, loaded->clip, p.edits);
        if (!edited) return std::unexpected(edited.error());
        loaded->clip = std::move(*edited);
    }
    auto samples = animation::sample_motion(loaded->skeleton, loaded->clip, p.fps);
    if (!samples) return std::unexpected(samples.error());
    auto report = animation::analyze_motion(*samples, p.options.value_or(animation::MotionQaOptions{}));
    if (!report) return std::unexpected(report.error());
    const animation::MotionQaReport& r = *report;
    if (*gate_mode) {
        qa_gate::GateReport g{.passed = r.passed};
        for (const auto& s : r.spans) {
            if (s.exempt) continue;
            g.failures.push_back({.code = s.kind, .metric = metric_of(s.kind), .value = s.peak, .limit = s.limit,
                                  .target = std::format("{} {:.3f}-{:.3f}s", s.target, s.t0, s.t1), .fix = fix_of(s)});
        }
        for (const auto& e : r.suggested_edits) {
            g.suggested_patches.push_back({.op = "add", .path = "/edits/-", .value = glz::raw_json{edit_op_json(e)}});
        }
        return qa_gate::serialize_gate(std::move(g), p.max_issues);
    }
    AnimQaResponse resp{.passed = r.passed, .clip = loaded->clip.name, .frame_count = r.frame_count, .fps = r.fps,
                    .ground_height = r.ground_height, .max_angular_accel = r.max_angular_accel, .max_jerk = r.max_jerk,
                    .max_slide_m = r.max_slide_m, .max_drift_m = r.max_drift_m,
                    .failure_count = static_cast<u32>(r.spans.size()) - r.exempt_count, .exempt_count = r.exempt_count,
                    .spans = r.spans, .feet = r.feet, .notes = r.notes, .suggested_edits = r.suggested_edits,
                    .edits_applied = static_cast<u32>(p.edits.size())};
    if (resp.spans.size() > kMaxFullSpans) {
        resp.omitted_spans = static_cast<u32>(resp.spans.size() - kMaxFullSpans);
        resp.spans.resize(kMaxFullSpans);
    }
    resp.analyze_ms = since(start);
    return to_json(resp);
}

template <class P, class F>
[[nodiscard]] McpToolHandler handler(const char* tool, std::function<std::filesystem::path()> scene_dir,
                                     const McpEngineHooks& hooks, F run) {
    return [hooks, scene_dir, tool, run](std::string_view params_json) -> Result<std::string> {
        if (auto r = check_request(params_json); !r) return std::unexpected(r.error());
        auto p = parse_params<P>(params_json, tool);
        if (!p) return std::unexpected(p.error());
        return run(hooks, scene_dir(), *p);
    };
}

} // namespace

} // namespace yr::ai_bridge::anim_tools_detail

namespace yr::ai_bridge {

void register_anim_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                         std::function<std::filesystem::path()> scene_dir) {
    using namespace anim_tools_detail;
    constexpr const char* kEditSchema =
        R"({"type":"object","properties":{"op":{"type":"string","enum":["smooth","bridge","rotate_delta","translate_delta","retime"]},"joint":{"type":"string"},"t0":{"type":"number"},"t1":{"type":"number"},"passes":{"type":"integer","default":4},"axis":{"type":"array","items":{"type":"number"}},"angle_deg":{"type":"number"},"offset":{"type":"array","items":{"type":"number"}},"blend":{"type":"string","enum":["bump","ramp_hold","step"],"default":"bump"},"blend_sec":{"type":"number","default":0.1},"speed":{"type":"number","default":1},"fps":{"type":"number","default":30}},"required":["op","t0","t1"]})";
    registry.register_tool(
        McpToolInfo{
            .name = "anim.import",
            .description = "Imports the animations of a skinned .gltf / .glb as .yrclip.json files (skeleton bind pose + "
                           "TRS keys), one per animation (or only `clip`), next to the source or in dest_dir.",
            .input_schema_json =
                R"({"type":"object","properties":{"source_path":{"type":"string"},"clip":{"type":"string"},"dest_dir":{"type":"string"},"overwrite":{"type":"boolean","default":false}},"required":["source_path"]})",
        },
        handler<AnimImportParams>("anim.import", scene_dir, hooks, import_clips));
    registry.register_tool(
        McpToolInfo{
            .name = "anim.edit",
            .description = "Applies clip edits in order (smooth a window, rotate_delta / translate_delta a joint with a "
                           "bump, ramp_hold or step blend, retime a segment) to a .yrclip.json or a glTF animation and "
                           "writes out_path (.yrclip.json). Same op objects as anim.qa edits / suggested patches.",
            .input_schema_json =
                std::string(R"({"type":"object","properties":{"clip_path":{"type":"string"},"source_path":{"type":"string"},"clip":{"type":"string"},"ops":{"type":"array","items":)") +
                kEditSchema +
                R"(},"out_path":{"type":"string"},"overwrite":{"type":"boolean","default":false}},"required":["ops","out_path"]})",
        },
        handler<AnimEditParams>("anim.edit", scene_dir, hooks, edit_clip));
    registry.register_tool(
        McpToolInfo{
            .name = "anim.qa",
            .description = "Render-free motion QA of a clip sampled with ozz: popping (angular acceleration spikes away "
                           "from foot contact changes), jerk, foot slide of planted feet and centre-of-mass drift out "
                           "of the support polygon. options.impacts exempts intended hits. `edits` are applied first; "
                           "gate patches append clip edits to /edits (send \"edits\":[]), re-run to verify.",
            .input_schema_json =
                std::string(R"({"type":"object","properties":{"clip_path":{"type":"string"},"source_path":{"type":"string"},"clip":{"type":"string"},"edits":{"type":"array","items":)") +
                kEditSchema +
                R"(},"fps":{"type":"number","default":30},"options":{"type":"object","properties":{"feet":{"type":"array"},"impacts":{"type":"array"},"ignore_joints":{"type":"array"},"balance_joint":{"type":"string"},"ground_height":{"type":"number"},"contact_height_m":{"type":"number"},"contact_guard_sec":{"type":"number"},"popping_accel_limit":{"type":"number"},"jerk_limit":{"type":"number"},"slide_speed_mps":{"type":"number"},"slide_min_dist_m":{"type":"number"},"support_margin_m":{"type":"number"},"foot_half_width_m":{"type":"number"},"drift_min_sec":{"type":"number"}}},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"max_issues":{"type":"integer","default":8}}})",
        },
        handler<AnimQaParams>("anim.qa", scene_dir, hooks, run_qa));
}

} // namespace yr::ai_bridge
