#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/core/vfs.hpp"

#include <algorithm>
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
    u32 frames = 1;
    /// JSON pointer to the camera's Transform in the live scene document
    /// (e.g. "/entities/0/components/Transform"). When set, each pose is applied via scene patch.
    std::optional<std::string> camera_transform_pointer;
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

[[nodiscard]] std::string pose_patch_json(const std::string& pointer, const ReviewCameraPose& pose) {
    std::string pos;
    std::string rot;
    std::string ptr;
    (void)glz::write_json(pose.position, pos);
    (void)glz::write_json(pose.rotation_euler_deg, rot);
    (void)glz::write_json(pointer, ptr); // quoted string; splice the suffix before the closing '"'
    ptr.pop_back();
    return R"([{"op":"replace","path":)" + ptr + R"(/position","value":)" + pos +
           R"(},{"op":"replace","path":)" + ptr + R"(/rotation_euler_deg","value":)" + rot + "}]";
}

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

void register_review_pack_tool(IMcpToolRegistry& registry, McpEngineHooks hooks) {
    using namespace review_pack_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "render.capture_review_pack",
            .description =
                "Captures multi-view review screenshots (hero, 4 orbits, top-down) and writes an "
                "exposure diagnostics report (review_report.json).",
            .input_schema_json =
                R"({"type":"object","properties":{"output_dir":{"type":"string"},"scene_path":{"type":"string"},"bounds_min":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"bounds_max":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"views":{"type":"array","maxItems":12,"items":{"type":"string","enum":["hero","orbit_front","orbit_right","orbit_back","orbit_left","top_down"]}},"width":{"type":"integer","default":1280,"maximum":4096},"height":{"type":"integer","default":720,"maximum":4096},"frames":{"type":"integer","default":1},"camera_transform_pointer":{"type":"string"}},"required":["output_dir"]})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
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
            const bool apply_camera = p.camera_transform_pointer.has_value();
            if (apply_camera && !hooks.patch_live_scene) {
                return make_error(ErrorCode::NotImplemented,
                                  "camera_transform_pointer requires the live scene patch hook.");
            }
            auto poses = compute_review_camera_poses(p.bounds_min, p.bounds_max, p.views);
            if (!poses) {
                return std::unexpected(poses.error());
            }

            const std::filesystem::path out_dir = path_from_utf8(p.output_dir);
            ReviewPackReport report{
                .output_dir = p.output_dir,
                .report_path = path_to_utf8(out_dir / "review_report.json"),
                .camera_applied = apply_camera,
            };
            for (auto& pose : *poses) {
                if (apply_camera) {
                    auto patched =
                        hooks.patch_live_scene(pose_patch_json(*p.camera_transform_pointer, pose));
                    if (!patched) {
                        return std::unexpected(patched.error());
                    }
                }
                auto files = hooks.capture_aov(AovCaptureRequest{
                    .scene_path = p.scene_path,
                    .camera_entity = pose.name,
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
                report.passed = report.passed && stats->warnings.empty();
                std::string analyzed = *png;
                std::string view_name = pose.name;
                report.views.push_back(ReviewViewResult{
                    .name = std::move(view_name),
                    .pose = std::move(pose),
                    .files = std::move(*files),
                    .analyzed_path = std::move(analyzed),
                    .exposure = std::move(*stats),
                });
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
            return out;
        });
}

} // namespace yr::ai_bridge
