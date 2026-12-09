#include "yunreal/ai_bridge/review_pack.hpp"
#include "look_live.hpp"
#include "yunreal/core/vfs.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace yr::ai_bridge {

namespace review_pack_detail {

constexpr u32 kMaxViews = 12;
constexpr u32 kMaxExtent = 4096;
constexpr f64 kPi = 3.14159265358979323846;

struct ViewAngles {
    std::string_view name;
    f32 yaw_deg;
    f32 pitch_deg;
};

// Yaw 0 looks down -Z, so the "front" camera sits on +Z; yaw 90 looks down -X (camera on +X).
constexpr std::array<ViewAngles, 6> kViewAngles{{
    {"hero", 35.0f, -25.0f},
    {"orbit_front", 0.0f, -15.0f},
    {"orbit_right", 90.0f, -15.0f},
    {"orbit_back", 180.0f, -15.0f},
    {"orbit_left", -90.0f, -15.0f},
    {"top_down", 0.0f, -90.0f},
}};

struct ReviewPackParams {
    std::string output_dir;
    std::string scene_path;
    std::array<f32, 3> bounds_min{-10.0f, -1.0f, -10.0f};
    std::array<f32, 3> bounds_max{10.0f, 6.0f, 10.0f};
    std::vector<std::string> views;
    u32 width = 1280;
    u32 height = 720;
    u32 frames = 16; // TAA, auto exposure, 16-phase cloud reconstruction and SVT settle
    /// JSON pointer to the camera's Transform in the live scene document
    /// (e.g. "/entities/0/components/Transform"); omitted = the primary camera of the live scene.
    /// Each pose is applied to that entity via scene patch.
    std::optional<std::string> camera_transform_pointer;
    /// Named look applied for the whole pack (look.list_presets); the live scene is restored after.
    std::string look_preset;
    std::optional<glz::raw_json> look_overrides;
    std::string look_pack_path;
};

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

[[nodiscard]] Result<void> guard_path(const McpEngineHooks& hooks, std::string& path) {
    if (hooks.allowed_path_roots.empty()) {
        return {};
    }
    auto valid = validate_path_within_roots(path_from_utf8(path), hooks.allowed_path_roots);
    if (!valid) {
        return std::unexpected(valid.error());
    }
    path = path_to_utf8(*valid);
    return {};
}

[[nodiscard]] std::string transform_patch_json(const std::string& pointer,
                                               const std::array<f32, 3>& position,
                                               const std::array<f32, 3>& rotation) {
    std::string ptr;
    std::string pos;
    std::string rot;
    (void)glz::write_json(pointer, ptr); // quoted string; splice the suffix before the closing '"'
    (void)glz::write_json(position, pos);
    (void)glz::write_json(rotation, rot);
    ptr.pop_back();
    return R"([{"op":"replace","path":)" + ptr + R"(/position","value":)" + pos +
           R"(},{"op":"replace","path":)" + ptr + R"(/rotation_euler_deg","value":)" + rot + "}]";
}

/// The camera to pose, held by entity id: a scene patch recreates entities, so the array index of
/// its JSON pointer is only valid until the next patch.
struct CameraTarget {
    std::string id;
    bool in_overrides = false; ///< prefab instances keep their Transform under "overrides"
    ecs::Transform transform;
};

[[nodiscard]] Result<ecs::SceneDocument> live_document(const ecs::World& world) {
    auto json = ecs::save_scene_json(world);
    if (!json) {
        return std::unexpected(json.error());
    }
    return ecs::parse_scene_document(*json);
}

[[nodiscard]] const ecs::SceneComponents* block_of(const ecs::SceneEntityDesc& e, bool overrides) {
    const auto& block = overrides ? e.overrides : e.components;
    return block ? &*block : nullptr;
}

/// Resolves "/entities/<n>/(components|overrides)/Transform".
[[nodiscard]] std::optional<CameraTarget> target_from_pointer(const ecs::SceneDocument& doc,
                                                              std::string_view pointer) {
    constexpr std::string_view kPrefix = "/entities/";
    if (!pointer.starts_with(kPrefix)) {
        return std::nullopt;
    }
    pointer.remove_prefix(kPrefix.size());
    usize index = 0;
    const auto [end, ec] = std::from_chars(pointer.data(), pointer.data() + pointer.size(), index);
    if (ec != std::errc{} || index >= doc.entities.size()) {
        return std::nullopt;
    }
    pointer.remove_prefix(static_cast<usize>(end - pointer.data()));
    const bool overrides = pointer == "/overrides/Transform";
    if (!overrides && pointer != "/components/Transform") {
        return std::nullopt;
    }
    const auto* block = block_of(doc.entities[index], overrides);
    if (!block || !block->transform) {
        return std::nullopt;
    }
    return CameraTarget{doc.entities[index].id, overrides, *block->transform};
}

/// The camera the renderer uses: the primary one, else the first.
[[nodiscard]] std::optional<CameraTarget> primary_camera(const ecs::SceneDocument& doc) {
    std::optional<CameraTarget> found;
    for (const auto& e : doc.entities) {
        for (const bool overrides : {false, true}) {
            const auto* block = block_of(e, overrides);
            if (block && block->camera && block->transform &&
                (!found || block->camera->primary)) {
                found = CameraTarget{e.id, overrides, *block->transform};
            }
        }
    }
    return found;
}

[[nodiscard]] Result<void> patch_camera(const ecs::World& world,
                                        const McpEngineHooks& hooks,
                                        const CameraTarget& target,
                                        const std::array<f32, 3>& position,
                                        const std::array<f32, 3>& rotation) {
    auto doc = live_document(world);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    const auto it = std::ranges::find(doc->entities, target.id, &ecs::SceneEntityDesc::id);
    if (it == doc->entities.end()) {
        return make_error(ErrorCode::NotFound, "Review camera entity disappeared: " + target.id);
    }
    const std::string pointer = "/entities/" + std::to_string(it - doc->entities.begin()) +
                                (target.in_overrides ? "/overrides" : "/components") + "/Transform";
    auto patched = hooks.patch_live_scene(transform_patch_json(pointer, position, rotation));
    if (!patched) {
        return std::unexpected(patched.error());
    }
    return {};
}

/// The live entities as JSON (values and order).
[[nodiscard]] Result<std::string> snapshot_entities(const ecs::World& world,
                                                    const McpEngineHooks& hooks) {
    if (hooks.snapshot_entities) {
        return hooks.snapshot_entities();
    }
    auto doc = live_document(world);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    std::string out;
    if (glz::write_json(doc->entities, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the live scene entities.");
    }
    return out;
}

/// Puts the live scene back when the capture scope exits, and verifies that it is back.
struct CameraRestoreGuard {
    const ecs::World& world;
    const McpEngineHooks& hooks;
    CameraTarget original;
    std::string entities_before;
    bool armed = true;

    CameraRestoreGuard(const ecs::World& w, const McpEngineHooks& h, CameraTarget target,
                       std::string before)
        : world(w), hooks(h), original(std::move(target)), entities_before(std::move(before)) {}
    CameraRestoreGuard(const CameraRestoreGuard&) = delete;
    CameraRestoreGuard& operator=(const CameraRestoreGuard&) = delete;
    ~CameraRestoreGuard() { (void)restore(); }

    bool restore() {
        if (!armed) {
            return false;
        }
        armed = false;
        // The outcome is judged by the scene itself, not by whether a patch was accepted.
        (void)patch_camera(world, hooks, original, original.transform.position,
                           original.transform.rotation_euler_deg);
        const auto is_restored = [&] {
            const auto now = snapshot_entities(world, hooks);
            return now && *now == entities_before;
        };
        if (is_restored()) {
            return true;
        }
        (void)hooks.patch_live_scene(R"([{"op":"replace","path":"/entities","value":)" +
                                     entities_before + "}]");
        return is_restored();
    }
};

} // namespace review_pack_detail

Result<std::vector<ReviewCameraPose>> compute_review_camera_poses(
    const std::array<f32, 3>& bounds_min,
    const std::array<f32, 3>& bounds_max,
    const std::vector<std::string>& views) {
    using namespace review_pack_detail;
    f64 radius_sq = 0.0;
    std::array<f64, 3> center{};
    for (usize i = 0; i < 3; ++i) {
        if (!std::isfinite(bounds_min[i]) || !std::isfinite(bounds_max[i]) ||
            bounds_max[i] < bounds_min[i]) {
            return make_error(ErrorCode::InvalidArgument,
                              "bounds_min/bounds_max must be finite with max >= min.");
        }
        center[i] = 0.5 * (static_cast<f64>(bounds_min[i]) + bounds_max[i]);
        const f64 half = 0.5 * (static_cast<f64>(bounds_max[i]) - bounds_min[i]);
        radius_sq += half * half;
    }
    const f64 radius = (std::max)(std::sqrt(radius_sq), 0.5);
    // Fit the bounding sphere inside a ~60 degree vertical FOV with a small margin.
    const f64 distance = radius / std::sin(30.0 * kPi / 180.0) * 1.1;

    std::vector<std::string> names = views;
    if (names.empty()) {
        names.assign(kDefaultReviewViews.begin(), kDefaultReviewViews.end());
    }
    std::vector<ReviewCameraPose> poses;
    poses.reserve(names.size());
    for (const auto& name : names) {
        const auto it = std::ranges::find(kViewAngles, std::string_view(name), &ViewAngles::name);
        if (it == kViewAngles.end()) {
            return make_error(ErrorCode::InvalidArgument, "Unknown review view: " + name);
        }
        const f64 yaw = it->yaw_deg * kPi / 180.0;
        const f64 pitch = it->pitch_deg * kPi / 180.0;
        // Forward of R = Ry(yaw) * Rx(pitch) applied to -Z.
        const std::array<f64, 3> fwd{-std::cos(pitch) * std::sin(yaw), std::sin(pitch),
                                     -std::cos(pitch) * std::cos(yaw)};
        ReviewCameraPose pose{.name = name};
        for (usize i = 0; i < 3; ++i) {
            pose.position[i] = static_cast<f32>(center[i] - distance * fwd[i]);
        }
        pose.rotation_euler_deg = {it->pitch_deg, it->yaw_deg, 0.0f};
        poses.push_back(std::move(pose));
    }
    return poses;
}

Result<ExposureStats> analyze_rgba8_exposure(const asset::ImageRgba8& image) {
    const usize count = static_cast<usize>(image.width) * image.height;
    if (count == 0 || image.pixels.size() < count * 4) {
        return make_error(ErrorCode::InvalidArgument, "Image is empty or pixel buffer is short.");
    }
    // ponytail: 256-bin histogram gives percentiles at 1/255 precision, plenty for exposure checks.
    std::array<u64, 256> histogram{};
    f64 sum = 0.0;
    u64 crushed = 0;
    u64 clipped = 0;
    for (usize i = 0; i < count; ++i) {
        const u8* px = &image.pixels[i * 4];
        const f64 luma = (0.2126 * px[0] + 0.7152 * px[1] + 0.0722 * px[2]) / 255.0;
        sum += luma;
        crushed += luma < 0.03 ? 1u : 0u;
        clipped += luma > 0.97 ? 1u : 0u;
        ++histogram[static_cast<usize>(std::lround(luma * 255.0))];
    }
    const auto percentile = [&](f64 q) {
        const u64 target = static_cast<u64>(std::ceil(q * static_cast<f64>(count)));
        u64 acc = 0;
        for (usize b = 0; b < histogram.size(); ++b) {
            acc += histogram[b];
            if (acc >= (std::max)(target, u64{1})) {
                return static_cast<f64>(b) / 255.0;
            }
        }
        return 1.0;
    };

    ExposureStats s{
        .mean_luma = sum / static_cast<f64>(count),
        .p05_luma = percentile(0.05),
        .median_luma = percentile(0.5),
        .p95_luma = percentile(0.95),
        .crushed_black_ratio = static_cast<f64>(crushed) / static_cast<f64>(count),
        .clipped_white_ratio = static_cast<f64>(clipped) / static_cast<f64>(count),
    };
    if (s.mean_luma < 0.04) {
        s.warnings.emplace_back("near_black_frame");
    }
    if (s.crushed_black_ratio > 0.45) {
        s.warnings.emplace_back("underexposed");
    }
    if (s.clipped_white_ratio > 0.15) {
        s.warnings.emplace_back("overexposed");
    }
    if (s.p95_luma - s.p05_luma < 0.08) {
        s.warnings.emplace_back("flat_contrast");
    }
    return s;
}

void register_review_pack_tool(IMcpToolRegistry& registry,
                               ecs::World& world,
                               McpEngineHooks hooks) {
    using namespace review_pack_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "render.capture_review_pack",
            .description =
                "Captures multi-view review screenshots (hero, 4 orbits, top-down) and writes an "
                "exposure diagnostics report (review_report.json).",
            .input_schema_json =
                R"({"type":"object","properties":{"output_dir":{"type":"string"},"scene_path":{"type":"string"},"bounds_min":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"bounds_max":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"views":{"type":"array","maxItems":12,"items":{"type":"string","enum":["hero","orbit_front","orbit_right","orbit_back","orbit_left","top_down"]}},"width":{"type":"integer","default":1280,"maximum":4096},"height":{"type":"integer","default":720,"maximum":4096},"frames":{"type":"integer","default":16},"camera_transform_pointer":{"type":"string"},"look_preset":{"type":"string"},"look_overrides":{"type":"object"},"look_pack_path":{"type":"string"}},"required":["output_dir"]})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            ReviewPackParams p{};
            if (auto ec = glz::read_json(p, params_json); ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse render.capture_review_pack parameters.");
            }
            if (p.output_dir.empty()) {
                return make_error(ErrorCode::InvalidArgument, "output_dir cannot be empty.");
            }
            if (p.views.size() > kMaxViews) {
                return make_error(ErrorCode::InvalidArgument, "views must contain at most 12 entries.");
            }
            if (p.width == 0 || p.height == 0 || p.width > kMaxExtent || p.height > kMaxExtent) {
                return make_error(ErrorCode::InvalidArgument,
                                  "width/height must be in [1, 4096].");
            }
            for (std::string* path : {&p.output_dir, &p.scene_path}) {
                if (!path->empty()) {
                    if (auto ok = guard_path(hooks, *path); !ok) {
                        return std::unexpected(ok.error());
                    }
                }
            }
            if (!hooks.capture_aov) {
                return make_error(ErrorCode::NotImplemented,
                                  "render.capture_aov hook is not bound.");
            }
            if (!p.look_preset.empty() && !hooks.patch_live_scene) {
                return make_error(ErrorCode::NotImplemented,
                                  "look_preset requires the live scene patch hook.");
            }
            if (p.look_preset.empty() && (p.look_overrides || !p.look_pack_path.empty())) {
                return make_error(ErrorCode::InvalidArgument,
                                  "look_overrides / look_pack_path need a look_preset.");
            }
            if (p.camera_transform_pointer && !hooks.patch_live_scene) {
                return make_error(ErrorCode::NotImplemented,
                                  "camera_transform_pointer requires the live scene patch hook.");
            }
            auto poses = compute_review_camera_poses(p.bounds_min, p.bounds_max, p.views);
            if (!poses) {
                return std::unexpected(poses.error());
            }

            // Pick the camera (and its original Transform) before the first patch.
            std::optional<CameraTarget> camera;
            if (hooks.patch_live_scene) {
                if (!p.scene_path.empty() && hooks.ensure_scene) {
                    if (auto ok = hooks.ensure_scene(p.scene_path); !ok) {
                        return std::unexpected(ok.error());
                    }
                }
                auto doc = live_document(world);
                if (!doc) {
                    return std::unexpected(doc.error());
                }
                if (p.camera_transform_pointer) {
                    camera = target_from_pointer(*doc, *p.camera_transform_pointer);
                    if (!camera) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "camera_transform_pointer does not resolve to a "
                                          "/entities/<n>/(components|overrides)/Transform: " +
                                              *p.camera_transform_pointer);
                    }
                } else {
                    camera = primary_camera(*doc);
                }
            }
            const bool apply_camera = camera.has_value();
            std::optional<CameraRestoreGuard> restore_guard;
            if (apply_camera) {
                // Without a snapshot the scene could not be put back: stop before the first patch.
                auto before = snapshot_entities(world, hooks);
                if (!before) {
                    return std::unexpected(before.error());
                }
                restore_guard.emplace(world, hooks, *camera, std::move(*before));
            }

            // The look goes on after the camera snapshot, so restoring it also restores the camera.
            std::unique_ptr<look_live::LookSession> look;
            if (!p.look_preset.empty()) {
                auto begun = look_live::LookSession::begin(
                    world, hooks, hooks.active_scene_dir ? hooks.active_scene_dir() : std::filesystem::path{},
                    look_live::LookRequest{p.look_preset, p.look_overrides ? p.look_overrides->str : std::string{},
                                           p.look_pack_path});
                if (!begun) {
                    return std::unexpected(begun.error());
                }
                look = std::move(*begun);
            }

            const std::filesystem::path out_dir = path_from_utf8(p.output_dir);
            ReviewPackReport report{
                .output_dir = p.output_dir,
                .report_path = path_to_utf8(out_dir / "review_report.json"),
                .camera_applied = apply_camera,
                .camera_entity = apply_camera ? camera->id : std::string{},
            };
            const auto capture_view = [&](const ReviewCameraPose& pose) -> Result<ReviewViewResult> {
                if (apply_camera) {
                    auto patched = patch_camera(world, hooks, *camera, pose.position,
                                                pose.rotation_euler_deg);
                    if (!patched) {
                        return std::unexpected(patched.error());
                    }
                }
                auto files = hooks.capture_aov(AovCaptureRequest{
                    // Already ensured above: a per-view reload would discard the pose and edits.
                    .scene_path = hooks.patch_live_scene && hooks.ensure_scene ? std::string{}
                                                                              : p.scene_path,
                    .camera_entity = apply_camera ? camera->id : std::string{},
                    .width = p.width,
                    .height = p.height,
                    .aovs = {"lit"},
                    .output_dir = path_to_utf8(out_dir / pose.name),
                    .frames = p.frames,
                });
                if (!files) {
                    return std::unexpected(files.error());
                }
                const auto png = std::ranges::find_if(*files, [](const std::string& f) {
                    return path_from_utf8(f).extension() == ".png";
                });
                if (png == files->end()) {
                    return make_error(ErrorCode::NotFound,
                                      "capture_aov produced no PNG for view: " + pose.name);
                }
                auto image = asset::load_image_rgba8(*png);
                if (!image) {
                    return std::unexpected(image.error());
                }
                auto stats = analyze_rgba8_exposure(*image);
                if (!stats) {
                    return std::unexpected(stats.error());
                }
                std::string analyzed = *png;
                return ReviewViewResult{
                    .name = pose.name,
                    .pose = pose,
                    .files = std::move(*files),
                    .analyzed_path = std::move(analyzed),
                    .exposure = std::move(*stats),
                };
            };

            std::optional<Error> failure;
            for (const auto& pose : *poses) {
                auto view = capture_view(pose);
                if (!view) {
                    // Keep the views captured so far and record why this one failed.
                    failure = view.error();
                    report.passed = false;
                    report.views.push_back(ReviewViewResult{
                        .name = pose.name, .pose = pose, .error = describe(*failure)});
                    break;
                }
                report.passed = report.passed && view->exposure.warnings.empty();
                report.views.push_back(std::move(*view));
            }
            if (look) {
                report.look_preset = p.look_preset;
                report.look_restored = look->restore();
            }
            if (restore_guard) {
                report.camera_restored = restore_guard->restore();
            }

            std::string out;
            if (glz::write_json(report, out)) {
                return make_error(ErrorCode::ParseError, "Failed to serialize review report.");
            }
            std::error_code dir_ec;
            std::filesystem::create_directories(out_dir, dir_ec);
            std::ofstream file(out_dir / "review_report.json", std::ios::binary | std::ios::trunc);
            if (dir_ec || !file.write(out.data(), static_cast<std::streamsize>(out.size()))) {
                return make_error(ErrorCode::IoError,
                                  "Failed to write review_report.json: " + report.report_path);
            }
            if (failure) {
                failure->detail = "partial report: " + report.report_path +
                                  (failure->detail.empty() ? "" : "; " + failure->detail);
                return std::unexpected(std::move(*failure));
            }
            return out;
        });
}

} // namespace yr::ai_bridge
