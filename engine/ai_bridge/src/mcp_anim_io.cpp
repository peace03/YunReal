// .yrclip.json clip files and clip sources of the anim.* MCP tools.

#include "mcp_anim_internal.hpp"

#include "yunreal/animation/gltf_rig.hpp"

#include <cmath>
#include <format>
#include <ostream>

namespace yr::ai_bridge::anim_tools_detail {

namespace {

using animation::ClipDesc;
using animation::JointDesc;

[[nodiscard]] LoadedClip from_dto(ClipFileDto dto) {
    LoadedClip out{.source = std::move(dto.source)};
    for (const auto& j : dto.skeleton) {
        out.skeleton.push_back({.name = j.name,
                                .parent = j.parent,
                                .translation = {j.t[0], j.t[1], j.t[2]},
                                .rotation = Quat{j.r[3], j.r[0], j.r[1], j.r[2]},
                                .scale = {j.s[0], j.s[1], j.s[2]}});
    }
    out.clip = ClipDesc{.name = std::move(dto.name), .duration_sec = dto.duration_sec,
                        .tracks = std::vector<animation::JointTrack>(out.skeleton.size())};
    return out;
}

[[nodiscard]] Result<LoadedClip> parse_clip_file(const std::string& text) {
    ClipFileDto dto{};
    if (auto ec = glz::read_json(dto, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .yrclip.json.", glz::format_error(ec, text));
    }
    if (dto.format != kClipFormat) {
        return make_error(ErrorCode::InvalidArgument, "Unsupported clip format: " + dto.format);
    }
    if (dto.skeleton.empty() || dto.skeleton.size() > 1024) {
        return make_error(ErrorCode::InvalidArgument, "Clip skeleton must have 1..1024 joints.");
    }
    std::vector<ClipTrackDto> tracks = std::move(dto.tracks);
    LoadedClip out = from_dto(std::move(dto));
    for (auto& tr : tracks) {
        const i32 j = animation::find_joint(out.skeleton, tr.joint);
        if (j < 0) return make_error(ErrorCode::InvalidArgument, "Clip track names an unknown joint: " + tr.joint);
        auto& dst = out.clip.tracks[static_cast<usize>(j)];
        for (const auto& k : tr.t) dst.translations.push_back({k[0], {k[1], k[2], k[3]}});
        for (const auto& k : tr.r) dst.rotations.push_back({k[0], Quat{k[4], k[1], k[2], k[3]}});
        for (const auto& k : tr.s) dst.scales.push_back({k[0], {k[1], k[2], k[3]}});
    }
    return out;
}

} // namespace

Result<LoadedClip> load_clip(const McpEngineHooks& hooks, const fs::path& scene_dir, const ClipSource& src) {
    if (src.clip_path.has_value() == src.source_path.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "Give one of clip_path (.yrclip.json) or source_path (.gltf/.glb).");
    }
    if (src.clip_path) {
        auto path = checked_path(hooks, scene_dir, *src.clip_path, {kClipSuffix}, "clip_path");
        if (!path) return std::unexpected(path.error());
        std::error_code ec;
        const auto size = fs::file_size(*path, ec);
        if (ec || size > kMaxClipBytes) {
            return make_error(ErrorCode::InvalidArgument, "clip_path is missing or larger than 64 MiB: " + *src.clip_path);
        }
        auto text = read_file(*path);
        if (!text) return std::unexpected(text.error());
        auto clip = parse_clip_file(*text);
        if (!clip) return std::unexpected(clip.error());
        if (auto v = validate_clip(*clip); !v) return std::unexpected(v.error());
        return clip;
    }
    auto path = checked_path(hooks, scene_dir, *src.source_path, {".gltf", ".glb"}, "source_path");
    if (!path) return std::unexpected(path.error());
    auto rig = animation::load_gltf_rig(to_utf8(*path), {.load_meshes = false});
    if (!rig) return std::unexpected(rig.error());
    if (rig->clips.empty()) return make_error(ErrorCode::NotFound, "The glTF has no animations: " + *src.source_path);
    auto it = rig->clips.begin();
    if (src.clip) {
        it = std::ranges::find_if(rig->clips, [&](const ClipDesc& c) { return c.name == *src.clip; });
        if (it == rig->clips.end()) return make_error(ErrorCode::NotFound, "No animation named " + *src.clip);
    }
    LoadedClip out{.skeleton = rig->skin.joints, .clip = std::move(*it), .source = *src.source_path};
    if (auto v = validate_clip(out); !v) return std::unexpected(v.error());
    return out;
}

Result<void> validate_clip(const LoadedClip& c) {
    animation::AnimationSystem sys;
    auto sk = sys.build_skeleton({.joints = c.skeleton});
    if (!sk) return std::unexpected(sk.error());
    if (auto clip = sys.build_clip(*sk, c.clip); !clip) return std::unexpected(clip.error());
    return {};
}

Result<std::string> encode_clip_file(const LoadedClip& c) {
    ClipFileDto dto{.name = c.clip.name, .duration_sec = c.clip.duration_sec, .source = c.source};
    for (const JointDesc& j : c.skeleton) {
        dto.skeleton.push_back({.name = j.name,
                                .parent = j.parent,
                                .t = {j.translation.x, j.translation.y, j.translation.z},
                                .r = {j.rotation.x, j.rotation.y, j.rotation.z, j.rotation.w},
                                .s = {j.scale.x, j.scale.y, j.scale.z}});
    }
    for (usize i = 0; i < c.clip.tracks.size() && i < c.skeleton.size(); ++i) {
        const auto& tr = c.clip.tracks[i];
        if (tr.translations.empty() && tr.rotations.empty() && tr.scales.empty()) continue;
        ClipTrackDto out{.joint = c.skeleton[i].name};
        for (const auto& k : tr.translations) out.t.push_back({k.time, k.value.x, k.value.y, k.value.z});
        for (const auto& k : tr.rotations) out.r.push_back({k.time, k.value.x, k.value.y, k.value.z, k.value.w});
        for (const auto& k : tr.scales) out.s.push_back({k.time, k.value.x, k.value.y, k.value.z});
        dto.tracks.push_back(std::move(out));
    }
    return to_json(dto);
}

Result<std::string> write_clip_file(const McpEngineHooks& hooks, const fs::path& scene_dir, const std::string& path,
                                    const LoadedClip& c, bool overwrite) {
    auto target = checked_path(hooks, scene_dir, path, {kClipSuffix}, "out_path");
    if (!target) return std::unexpected(target.error());
    std::error_code ec;
    if (!overwrite && fs::exists(*target, ec)) {
        return make_error(ErrorCode::AlreadyExists, "Clip file exists (set overwrite to replace it): " + path);
    }
    auto text = encode_clip_file(c);
    if (!text) return std::unexpected(text.error());
    fs::create_directories(target->parent_path(), ec);
    if (ec) return make_error(ErrorCode::IoError, "Failed to create folder for: " + path, ec.message());
    if (auto r = write_file_atomic(*target, [&](std::ostream& out) { out << *text; }); !r) {
        return std::unexpected(r.error());
    }
    return stored_form(path, *target, scene_dir);
}

std::string edit_op_json(const animation::ClipEditOp& op) {
    const auto n = [](f64 v) { return std::format("{}", qa_gate::round4(v)); };
    const auto v3 = [&](const std::array<f32, 3>& a) { return "[" + n(a[0]) + "," + n(a[1]) + "," + n(a[2]) + "]"; };
    std::string out = R"({"op":")" + op.op + "\"";
    if (!op.joint.empty() && op.op != "retime") out += R"(,"joint":")" + op.joint + "\"";
    // Times keep 5 decimals so window ends stay within a microsecond-scale of the frame grid.
    const auto time = [](f64 v) { return std::format("{}", std::isfinite(v) ? std::round(v * 1e5) / 1e5 : 0.0); };
    out += R"(,"t0":)" + time(op.t0) + R"(,"t1":)" + time(op.t1);
    if (op.op == "smooth") out += R"(,"passes":)" + std::to_string(op.passes);
    if (op.op == "rotate_delta") out += R"(,"axis":)" + v3(op.axis) + R"(,"angle_deg":)" + n(op.angle_deg);
    if (op.op == "translate_delta") out += R"(,"offset":)" + v3(op.offset);
    if (op.op == "rotate_delta" || op.op == "translate_delta") {
        out += R"(,"blend":")" + op.blend + "\"";
        if (op.blend == "bump") out += R"(,"blend_sec":)" + n(op.blend_sec);
    }
    if (op.op == "retime") out += R"(,"speed":)" + n(op.speed);
    if (op.op != "retime" && op.fps != 30.0f) out += R"(,"fps":)" + n(op.fps);
    return out + "}";
}

} // namespace yr::ai_bridge::anim_tools_detail
