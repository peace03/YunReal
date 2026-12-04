#include "vfx_review_sheet.hpp"

#include "gif_writer.hpp"
#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/render/vfx_review_renderer.hpp"

#include <algorithm>
#include <charconv>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <map>
#include <system_error>

namespace yr::cli {

namespace {

constexpr f64 kPi = 3.14159265358979323846;
constexpr u32 kCostRepeats = 9;
constexpr u32 kGutter = 2;
// P2 GPU budget (simulate + draw, ms at the cost resolution) per scalability tier: low, medium, high.
constexpr std::array<f64, 3> kTierBudgetMs{0.15, 0.3, 0.5};

struct Zoom {
    const char* name;
    f32 distance_scale; ///< x the orbit distance that fits the recipe bounds
    f32 pitch_deg;
};
// near = closest look, combat = typical play distance, far = minimum-zoom readability.
constexpr std::array<Zoom, 3> kZooms{{{"near", 1.0f, -15.0f}, {"combat", 2.0f, -30.0f}, {"far", 4.0f, -50.0f}}};

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

/// Orbit pose around `center` at `distance`, engine Transform convention (YXZ degrees, looks down -Z).
[[nodiscard]] ai_bridge::ReviewCameraPose orbit_pose(std::string name, const std::array<f32, 3>& center, f32 distance,
                                                     f32 yaw_deg, f32 pitch_deg) {
    const f64 yaw = yaw_deg * kPi / 180.0;
    const f64 pitch = pitch_deg * kPi / 180.0;
    const std::array<f64, 3> fwd{-std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
    ai_bridge::ReviewCameraPose pose{.name = std::move(name), .rotation_euler_deg = {pitch_deg, yaw_deg, 0.0f}};
    for (usize i = 0; i < 3; ++i) pose.position[i] = static_cast<f32>(center[i] - distance * fwd[i]);
    return pose;
}

[[nodiscard]] render::PbrCameraData make_camera(const ai_bridge::ReviewCameraPose& pose, u32 width, u32 height,
                                                f32 far_plane) {
    const Mat4 rot = ecs::euler_yxz_deg_to_mat4(pose.rotation_euler_deg);
    const Vec3 pos(pose.position[0], pose.position[1], pose.position[2]);
    const Vec3 fwd = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
    const Vec3 up = glm::normalize(Vec3(rot * Vec4(0.0f, 1.0f, 0.0f, 0.0f)));
    const Mat4 view = glm::lookAtRH(pos, pos + fwd, up);
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<f32>(width) / static_cast<f32>(height),
                                            0.05f, far_plane);
    const Mat4 vp = proj * view;
    const Mat4 inv = glm::inverse(vp);
    render::PbrCameraData cam;
    std::memcpy(cam.view.data(), glm::value_ptr(view), 64);
    std::memcpy(cam.proj.data(), glm::value_ptr(proj), 64);
    std::memcpy(cam.view_proj.data(), glm::value_ptr(vp), 64);
    std::memcpy(cam.inv_view_proj.data(), glm::value_ptr(inv), 64);
    cam.position = pose.position;
    cam.width = width;
    cam.height = height;
    cam.far_plane = far_plane;
    return cam;
}

[[nodiscard]] Result<void> write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot write file.", utf8(path));
    f << text;
    return f ? Result<void>{} : make_error(ErrorCode::IoError, "Failed writing file.", utf8(path));
}

template <typename T>
[[nodiscard]] Result<void> write_json(const std::filesystem::path& path, const T& value) {
    std::string text;
    if (auto ec = glz::write<glz::opts{.prettify = true}>(value, text); ec) {
        return make_error(ErrorCode::Unknown, "JSON serialisation failed.", utf8(path));
    }
    return write_text(path, text);
}

/// Stills in row-major order (rows = background x zoom, columns = 8 yaws) tiled with gutters.
[[nodiscard]] asset::ImageRgba8 contact_sheet(const std::vector<asset::ImageRgba8>& stills, u32 cols) {
    const u32 w = stills[0].width;
    const u32 h = stills[0].height;
    const u32 rows = static_cast<u32>(stills.size()) / cols;
    asset::ImageRgba8 sheet{.width = cols * w + (cols + 1) * kGutter, .height = rows * h + (rows + 1) * kGutter};
    sheet.pixels.assign(usize{sheet.width} * sheet.height * 4u, 0);
    for (usize i = 0; i < sheet.pixels.size(); i += 4) {
        sheet.pixels[i] = sheet.pixels[i + 1] = sheet.pixels[i + 2] = 96;
        sheet.pixels[i + 3] = 255;
    }
    for (u32 i = 0; i < stills.size(); ++i) {
        const u32 x0 = kGutter + (i % cols) * (w + kGutter);
        const u32 y0 = kGutter + (i / cols) * (h + kGutter);
        for (u32 y = 0; y < h; ++y) {
            std::memcpy(&sheet.pixels[(usize{y0 + y} * sheet.width + x0) * 4u], &stills[i].pixels[usize{y} * w * 4u], usize{w} * 4u);
        }
    }
    return sheet;
}

[[nodiscard]] f64 median(std::vector<f64> v) {
    if (v.empty()) return 0.0;
    std::ranges::sort(v);
    return v[v.size() / 2];
}

/// GPU timings and overdraw at the budget resolution (separate renderer, same recipe and steps).
[[nodiscard]] Result<VfxCostReport> measure_cost(rhi::IRhiDevice& device, const render::VfxRecipe& recipe,
                                                 const VfxReviewOptions& opts, u32 prewarm_steps, f32 dt,
                                                 const std::vector<std::pair<std::string, ai_bridge::ReviewCameraPose>>& views,
                                                 f32 far_plane, std::vector<VfxOverdrawReport>& overdraw) {
    render::VfxReviewRenderer r;
    if (auto i = r.initialize(device, recipe, {.width = opts.cost_width, .height = opts.cost_height, .quality_floor = opts.quality_floor}); !i) {
        return std::unexpected(i.error());
    }
    if (auto a = r.advance(prewarm_steps, dt); !a) return std::unexpected(a.error());
    std::map<std::string, std::vector<f64>> samples;
    std::vector<f64> sort_ms;
    const auto collect = [&](bool sim_only) {
        std::map<std::string, f64> frame;
        for (const auto& t : device.last_pass_timings()) {
            if (t.pass_name.starts_with("vfx_") && (sim_only == (t.pass_name == "vfx_simulate"))) frame[t.pass_name] += t.gpu_time_ms;
        }
        for (const auto& [name, ms] : frame) samples[name].push_back(ms);
    };
    const auto cam = make_camera(views.front().second, opts.cost_width, opts.cost_height, far_plane);
    for (u32 i = 0; i < kCostRepeats; ++i) {
        if (auto a = r.advance(1, dt); !a) return std::unexpected(a.error());
        collect(true);
        if (auto img = r.render(cam, render::VfxBackground::Dark); !img) return std::unexpected(img.error());
        collect(false);
        sort_ms.push_back(r.last_sort_ms());
    }
    for (const auto& [name, pose] : views) {
        auto od = r.measure_overdraw(make_camera(pose, opts.cost_width, opts.cost_height, far_plane));
        if (!od) return std::unexpected(od.error());
        overdraw.push_back({.view = name, .mean_layers = od->mean_layers, .mean_covered_layers = od->mean_covered_layers,
                            .coverage = od->coverage, .max_layers = od->max_layers});
    }
    VfxCostReport cost{.width = opts.cost_width, .height = opts.cost_height, .repeats = kCostRepeats};
    for (const auto& [name, v] : samples) {
        const f64 ms = median(v);
        cost.passes.push_back({.pass = name, .gpu_ms = ms});
        if (name == "vfx_simulate" || name == "vfx_draw") {
            cost.vfx_ms += ms;
        } else {
            cost.review_post_ms += ms;
        }
    }
    cost.within_budget = cost.vfx_ms <= cost.budget_ms;
    if (opts.quality_floor) cost.sort_cpu_ms = median(sort_ms);
    return cost;
}

/// Readability of one still against the same camera's background-only render.
[[nodiscard]] VfxReadabilityStill readability(std::string file, const asset::ImageRgba8& img, const asset::ImageRgba8& bg) {
    const auto luma = [](const u8* p) { return (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 255.0; };
    u64 covered = 0;
    f64 delta = 0.0;
    for (usize i = 0; i + 3 < img.pixels.size(); i += 4) {
        const u8* a = &img.pixels[i];
        const u8* b = &bg.pixels[i];
        const int d = (std::max)({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
        if (d < 8) continue;
        ++covered;
        delta += std::abs(luma(a) - luma(b));
    }
    const f64 pixels = static_cast<f64>(img.pixels.size() / 4u);
    return {.file = std::move(file), .coverage = static_cast<f64>(covered) / pixels,
            .contrast = covered ? delta / static_cast<f64>(covered) : 0.0};
}

} // namespace

std::vector<VfxGateReport> readability_gates(const std::vector<VfxReadabilityStill>& stills, const render::VfxReadabilityDesc& want) {
    VfxGateReport cov{.gate = "far_coverage", .value = 1.0, .threshold = want.min_far_coverage,
                      .hint = "the effect covers too little of the screen at minimum zoom: raise density/size of a "
                              "far-LOD layer (lods: [far]) or add a silhouette layer"};
    VfxGateReport con{.gate = "far_contrast", .value = 1.0, .threshold = want.min_far_contrast,
                      .hint = "the effect does not stand out from the background at minimum zoom: raise alpha/intensity "
                              "of the far-LOD layers or shift their colour away from both backgrounds"};
    if (stills.empty()) { // nothing measured is not a pass
        cov.value = con.value = 0.0;
        cov.worst = con.worst = "(no far stills)";
    }
    for (const auto& s : stills) {
        if (s.coverage < cov.value) cov.value = s.coverage, cov.worst = s.file;
        if (s.contrast < con.value) con.value = s.contrast, con.worst = s.file;
    }
    cov.passed = cov.value >= cov.threshold;
    con.passed = con.value >= con.threshold;
    if (cov.passed) cov.hint.clear();
    if (con.passed) con.hint.clear();
    return {cov, con};
}

namespace {

/// Built-in probe effect for the overlap test: a dense magenta alpha cloud that sits half inside the
/// reviewed effect, so some yaws see it in front and others behind.
[[nodiscard]] render::VfxRecipe probe_recipe(f32 extent) {
    render::VfxLayerDesc l{.name = "probe", .count = 48, .lifetime_sec = 1.0f};
    l.emitter = {.shape = "sphere", .radius = 0.22f * extent, .speed = {0.0f, 0.0f}};
    l.size = {0.3f * extent, 0.3f * extent};
    l.color_start = {0.60f, 0.16f, 0.52f, 0.85f};
    l.color_end = l.color_start;
    return {.name = "overlap_probe", .seed = 7, .layers = {l}};
}

/// P2 overlap test scene: the recipe + the probe effect + an opaque pillar crossing the effect volume,
/// near zoom, dark background, 8 yaws -> overlap/*.png and overlap_sheet.png.
[[nodiscard]] Result<VfxQualityFloorReport> render_overlap(rhi::IRhiDevice& device, const render::VfxRecipe& recipe,
                                                           const VfxReviewOptions& opts, const std::array<f32, 3>& center,
                                                           f32 fit, f32 far_plane, u32 prewarm_steps, f32 dt,
                                                           const std::filesystem::path& out) {
    VfxQualityFloorReport q{.overlap_sheet = "overlap_sheet.png"};
    const auto& b = recipe.bounds;
    const f32 hx = 0.5f * (b.max[0] - b.min[0]);
    const f32 hz = 0.5f * (b.max[2] - b.min[2]);
    const f32 extent = (std::max)({hx, hz, 0.25f});
    q.probe_offset = {center[0] + 0.55f * extent, center[1], center[2]};
    q.occluder_min = {center[0] - 0.65f * extent, b.min[1], center[2] - 0.12f * extent};
    q.occluder_max = {center[0] - 0.40f * extent, b.max[1], center[2] + 0.12f * extent};
    if (recipe.layers.size() + 1 > render::kVfxMaxLayers) return q; // no room for the probe layer
    const std::array<render::VfxEffectPlacement, 2> effects{{{.recipe = recipe},
                                                            {.recipe = probe_recipe(extent), .offset = q.probe_offset}}};
    render::VfxReviewRenderer r;
    if (auto i = r.initialize(device, effects,
                              {.width = opts.width, .height = opts.height, .quality_floor = true, .occluder = true,
                               .occluder_min = q.occluder_min, .occluder_max = q.occluder_max});
        !i) {
        return std::unexpected(i.error());
    }
    if (auto a = r.advance(prewarm_steps, dt); !a) return std::unexpected(a.error());
    std::filesystem::create_directories(out / "overlap");
    std::vector<asset::ImageRgba8> stills;
    for (u32 k = 0; k < 8; ++k) {
        char file[64];
        std::snprintf(file, sizeof(file), "overlap/near_yaw%03u.png", k * 45u);
        const f32 yaw = static_cast<f32>(k) * 45.0f;
        auto pose = orbit_pose(file, center, fit * kZooms[0].distance_scale, yaw, kZooms[0].pitch_deg);
        auto img = r.render(make_camera(pose, opts.width, opts.height, far_plane), render::VfxBackground::Dark);
        if (!img) return std::unexpected(img.error());
        if (auto w = asset::write_png_rgba8(utf8(out / file), *img); !w) return std::unexpected(w.error());
        q.overlap.push_back({.file = file, .background = "dark", .zoom = "near", .yaw_deg = yaw, .pose = pose});
        stills.push_back(std::move(*img));
    }
    if (auto w = asset::write_png_rgba8(utf8(out / q.overlap_sheet), contact_sheet(stills, 8)); !w) return std::unexpected(w.error());
    return q;
}

} // namespace

Result<VfxReviewReport> run_vfx_review(const VfxReviewOptions& opts) {
    if (opts.fps == 0 || opts.fps > 100) return make_error(ErrorCode::InvalidArgument, "--fps must be within 1..100.");
    auto recipe = render::load_vfx_recipe(path_from_utf8(opts.recipe_path));
    if (!recipe) return std::unexpected(recipe.error());
    if (opts.seed) recipe->seed = *opts.seed;
    const render::VfxRecipe authored = *recipe;
    if (opts.quality_floor) {
        auto tier = render::parse_vfx_tier(opts.tier);
        if (!tier) return std::unexpected(tier.error());
        auto tiered = render::apply_vfx_tier(*recipe, *tier);
        if (!tiered) return std::unexpected(tiered.error());
        recipe = std::move(*tiered);
    }

    const auto out = path_from_utf8(opts.out_dir);
    std::error_code ec;
    std::filesystem::create_directories(out / "stills", ec);
    std::filesystem::create_directories(out / "frames", ec);
    if (ec) return make_error(ErrorCode::IoError, "Cannot create output directory.", opts.out_dir);

    auto base = ai_bridge::compute_review_camera_poses(recipe->bounds.min, recipe->bounds.max, {"orbit_front"});
    if (!base) return std::unexpected(base.error());
    std::array<f32, 3> center{};
    f32 fit = 0.0f;
    for (usize i = 0; i < 3; ++i) {
        center[i] = 0.5f * (recipe->bounds.min[i] + recipe->bounds.max[i]);
        fit += (base->front().position[i] - center[i]) * (base->front().position[i] - center[i]);
    }
    fit = std::sqrt(fit);
    const f32 far_plane = fit * kZooms.back().distance_scale * 4.0f + 10.0f;

    const f32 dt = 1.0f / static_cast<f32>(opts.fps);
    const u32 prewarm_steps = static_cast<u32>(std::lround(recipe->prewarm_sec * static_cast<f32>(opts.fps)));
    const u32 clip_frames = (std::max)(1u, static_cast<u32>(std::lround(recipe->duration_sec * static_cast<f32>(opts.fps))));
    // Stills and clip frames are held in memory for the contact sheet and the GIF: cap their pixels
    // (2^28 = 1 GiB of RGBA8; the 384x216 default with 3 s at 25 fps is ~10M).
    if (opts.width > 8192 || opts.height > 8192 || (48u + u64{clip_frames}) * opts.width * opts.height > (u64{1} << 28)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Review sheet too large: (48 stills + " + std::to_string(clip_frames) +
                              " frames) x width x height exceeds 2^28 pixels; lower --width/--height/--fps or duration_sec.");
    }

    auto device = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                          .enable_validation = false, .enable_gpu_timestamps = true});
    if (!device) return std::unexpected(device.error());
    auto& dev = **device;

    VfxReviewReport report{.recipe = opts.recipe_path, .name = recipe->name, .seed = recipe->seed, .width = opts.width,
                           .height = opts.height, .fps = opts.fps, .prewarm_steps = prewarm_steps};
    {
        render::VfxReviewRenderer renderer;
        if (auto r = renderer.initialize(dev, *recipe, {.width = opts.width, .height = opts.height, .quality_floor = opts.quality_floor});
            !r) {
            return std::unexpected(r.error());
        }
        if (auto r = renderer.advance(prewarm_steps, dt); !r) return std::unexpected(r.error());

        // 2 backgrounds x 3 zooms x 8 yaws from the same simulated instant.
        std::vector<asset::ImageRgba8> stills;
        std::vector<VfxReadabilityStill> far_readability;
        for (const auto bg : {render::VfxBackground::Dark, render::VfxBackground::Light}) {
            const std::string bg_name = bg == render::VfxBackground::Dark ? "dark" : "light";
            for (const Zoom& z : kZooms) {
                for (u32 k = 0; k < 8; ++k) {
                    char file[64];
                    std::snprintf(file, sizeof(file), "stills/%s_%s_yaw%03u.png", bg_name.c_str(), z.name, k * 45u);
                    const f32 yaw = static_cast<f32>(k) * 45.0f;
                    auto pose = orbit_pose(file, center, fit * z.distance_scale, yaw, z.pitch_deg);
                    auto img = renderer.render(make_camera(pose, opts.width, opts.height, far_plane), bg);
                    if (!img) return std::unexpected(img.error());
                    if (auto w = asset::write_png_rgba8(utf8(out / file), *img); !w) return std::unexpected(w.error());
                    if (opts.quality_floor && &z == &kZooms.back()) {
                        auto empty = renderer.render(make_camera(pose, opts.width, opts.height, far_plane), bg, false);
                        if (!empty) return std::unexpected(empty.error());
                        far_readability.push_back(readability(file, *img, *empty));
                    }
                    report.stills.push_back({.file = file, .background = bg_name, .zoom = z.name, .yaw_deg = yaw, .pose = pose});
                    stills.push_back(std::move(*img));
                }
            }
        }
        if (opts.quality_floor) {
            report.quality_floor = VfxQualityFloorReport{.far_readability = std::move(far_readability)};
        }
        report.contact_sheet = "contact_sheet.png";
        if (auto w = asset::write_png_rgba8(utf8(out / report.contact_sheet), contact_sheet(stills, 8)); !w) return std::unexpected(w.error());

        // Clip: combat zoom, 3/4 view, dark background, one simulation step per frame.
        const auto clip_cam = make_camera(orbit_pose("clip", center, fit * kZooms[1].distance_scale, 45.0f, kZooms[1].pitch_deg),
                                          opts.width, opts.height, far_plane);
        std::vector<asset::ImageRgba8> frames;
        for (u32 f = 0; f < clip_frames; ++f) {
            if (f > 0) {
                if (auto r = renderer.advance(1, dt); !r) return std::unexpected(r.error());
            }
            auto img = renderer.render(clip_cam, render::VfxBackground::Dark);
            if (!img) return std::unexpected(img.error());
            char file[64];
            std::snprintf(file, sizeof(file), "frames/frame_%03u.png", f);
            if (auto w = asset::write_png_rgba8(utf8(out / file), *img); !w) return std::unexpected(w.error());
            report.frames.emplace_back(file);
            frames.push_back(std::move(*img));
        }
        report.gif = "review.gif";
        const auto delay = static_cast<u16>((std::max)(1L, std::lround(100.0 / opts.fps)));
        if (auto w = write_gif(utf8(out / report.gif), frames, delay); !w) return std::unexpected(w.error());
    }

    if (opts.quality_floor) {
        auto q = render_overlap(dev, *recipe, opts, center, fit, far_plane, prewarm_steps, dt, out);
        if (!q) return std::unexpected(q.error());
        q->far_readability = std::move(report.quality_floor->far_readability);
        q->tier = opts.tier;
        for (const auto& l : recipe->layers) q->particles += l.count;
        q->gates = readability_gates(q->far_readability, recipe->readability);
        q->gates_passed = std::ranges::all_of(q->gates, [](const VfxGateReport& g) { return g.passed; });
        report.quality_floor = std::move(*q);
        for (const Zoom& z : kZooms) {
            const auto cam = make_camera(orbit_pose(z.name, center, fit * z.distance_scale, 0.0f, z.pitch_deg), opts.width,
                                         opts.height, far_plane);
            const u32 lod = render::vfx_select_lod(recipe->bounds, {}, cam);
            VfxLodReport l{.zoom = z.name, .lod = std::string(render::kVfxLodNames[lod])};
            for (const auto& layer : recipe->layers) {
                if (render::vfx_layer_in_lod(layer, lod)) l.layers.push_back(layer.name);
            }
            report.quality_floor->lods.push_back(std::move(l));
        }
    }

    if (opts.cost_width > 0 && opts.cost_height > 0) {
        const std::vector<std::pair<std::string, ai_bridge::ReviewCameraPose>> views{
            {"combat_yaw045", orbit_pose("combat_yaw045", center, fit * kZooms[1].distance_scale, 45.0f, kZooms[1].pitch_deg)},
            {"near_yaw000", orbit_pose("near_yaw000", center, fit * kZooms[0].distance_scale, 0.0f, kZooms[0].pitch_deg)},
        };
        auto cost = measure_cost(dev, *recipe, opts, prewarm_steps, dt, views, far_plane, report.overdraw);
        if (!cost) return std::unexpected(cost.error());
        if (opts.quality_floor) {
            cost->tiers.emplace();
            for (u32 t = 0; t < 3; ++t) {
                auto tiered = render::apply_vfx_tier(authored, static_cast<render::VfxTier>(t));
                if (!tiered) continue; // no layer left at this tier
                std::vector<VfxOverdrawReport> unused;
                auto c = measure_cost(dev, *tiered, opts, prewarm_steps, dt, {views.front()}, far_plane, unused);
                if (!c) return std::unexpected(c.error());
                VfxTierCost tc{.tier = std::string(render::kVfxTierNames[t]), .vfx_ms = c->vfx_ms,
                               .sort_cpu_ms = c->sort_cpu_ms.value_or(0.0), .budget_ms = kTierBudgetMs[t]};
                for (const auto& l : tiered->layers) tc.particles += l.count;
                tc.within_budget = tc.vfx_ms <= tc.budget_ms;
                cost->tiers->push_back(tc);
            }
        }
        if (auto w = write_json(out / "gpu_cost.json", *cost); !w) return std::unexpected(w.error());
    }

    if (!opts.golden_dir.empty()) {
        auto diff = ai_bridge::compare_png_files(utf8(out / report.contact_sheet),
                                                 utf8(path_from_utf8(opts.golden_dir) / "contact_sheet.png"));
        if (!diff) return std::unexpected(diff.error());
        report.golden = *diff;
    }
    if (auto w = write_json(out / "review.json", report); !w) return std::unexpected(w.error());
    return report;
}

int handle_vfx_review(std::span<std::string_view> args) {
    VfxReviewOptions opts;
    const auto parse_u64 = [](std::string_view sv, u64 lo, u64 hi, u64& out) {
        u64 v = 0;
        const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v, 10);
        if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size() || v < lo || v > hi) return false;
        out = v;
        return true;
    };
    for (usize i = 0; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (!a.starts_with("--")) {
            if (!opts.recipe_path.empty()) {
                std::cerr << "Error: vfx-review takes one recipe path.\n";
                return 1;
            }
            opts.recipe_path = std::string(a);
            continue;
        }
        if (a == "--p2") {
            opts.quality_floor = true;
            continue;
        }
        if (i + 1 >= args.size()) {
            std::cerr << "Error: " << a << " requires a value.\n";
            return 1;
        }
        const std::string_view v = args[++i];
        u64 n = 0;
        bool ok = true;
        if (a == "--out") {
            opts.out_dir = std::string(v);
        } else if (a == "--golden") {
            opts.golden_dir = std::string(v);
        } else if (a == "--seed") {
            ok = parse_u64(v, 0, UINT64_MAX, n);
            opts.seed = n;
        } else if (a == "--width" || a == "--height" || a == "--cost-width" || a == "--cost-height") {
            ok = parse_u64(v, a.starts_with("--cost") ? 0 : 8, 8192, n);
            (a == "--width" ? opts.width : a == "--height" ? opts.height : a == "--cost-width" ? opts.cost_width : opts.cost_height) =
                static_cast<u32>(n);
        } else if (a == "--tier") {
            opts.tier = std::string(v);
            ok = render::parse_vfx_tier(v).has_value();
        } else if (a == "--fps") {
            ok = parse_u64(v, 1, 100, n);
            opts.fps = static_cast<u32>(n);
        } else {
            std::cerr << "Error: unknown argument for vfx-review: " << a << '\n';
            return 1;
        }
        if (!ok) {
            std::cerr << "Error: invalid value for " << a << ": " << v << '\n';
            return 1;
        }
    }
    if (opts.recipe_path.empty() || opts.out_dir.empty()) {
        std::cerr << "Error: usage: vfx-review <recipe.json> --out <dir>\n";
        return 1;
    }
    auto report = run_vfx_review(opts);
    if (!report) {
        std::string msg;
        (void)glz::write_json(describe(report.error()), msg);
        std::cout << "{\"ok\":false,\"error\":" << msg << "}\n";
        return 1;
    }
    std::string dir;
    (void)glz::write_json(opts.out_dir, dir);
    std::cout << "{\"ok\":true,\"out\":" << dir << ",\"stills\":" << report->stills.size()
              << ",\"frames\":" << report->frames.size();
    if (!report->quality_floor) {
        std::cout << "}\n";
        return 0;
    }
    std::string gates;
    (void)glz::write_json(report->quality_floor->gates, gates);
    std::cout << ",\"gates_passed\":" << (report->quality_floor->gates_passed ? "true" : "false") << ",\"gates\":" << gates << "}\n";
    return report->quality_floor->gates_passed ? 0 : 2;
}

} // namespace yr::cli
