#include "portrait_review.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/render/portrait/portrait_renderer.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>

namespace yr::cli {

struct PortraitViewFile {
    std::string name;
    std::array<f32, 3> eye{};
    std::array<f32, 3> forward{0.0f, 0.0f, -1.0f};
    f32 tan_half_fov = 0.128333f;
    f32 focus_distance = 1.445f;
    f32 aperture = 0.0085f;
    f32 exposure = 1.85f;
    f32 backdrop = 1.0f;
    f32 key_yaw = -44.0f, key_pitch = 43.0f, key_level = 1.0f, fill_level = 1.0f, rim_level = 1.0f;
    f32 fill_yaw = 87.0f, fill_pitch = 15.0f;
    f32 mouth_open = 0.0f;
    std::array<f32, 16> head_pose{}; ///< column-major; all zero = the pose of the package
};

struct FrameStats {
    f64 p50 = 0.0, p99 = 0.0, mean = 0.0, max = 0.0;
};

struct PortraitViewReport {
    std::string name;
    std::string image;
    FrameStats frame_ms;              ///< CPU wall time between frames, two frames in flight, no presentation
    FrameStats gpu_ms;                ///< sum of the GPU pass timers of one frame
    FrameStats hair_ms;               ///< the hair passes of that sum (names that start with "hair"), 0 without hair
    std::map<std::string, f64> pass_ms; ///< p50 per frame
};

struct PortraitPersonReport {
    std::string file;
    f64 create_ms = 0.0;
    f64 own_mib = 0.0;         ///< buffers and textures of this person
    f64 added_vram_mib = 0.0;  ///< growth of the process, pool growth included; with several persons after each drew a frame
    std::map<std::string, f64> memory; ///< MiB by name, from 0.05 up
};

struct PortraitReviewReport {
    std::string adapter;
    u32 width = 0, height = 0;
    u32 settle_frames = 0, measured_frames = 0;
    bool head_moves = false;
    bool hair = false;
    bool validation_layer = false;
    u32 validation_errors = 0;
    f64 pool_ms = 0.0;       ///< creating the pool
    f64 vram_idle_mib = 0.0; ///< whole process, device-local heaps, before the pool was created
    f64 vram_pool_mib = 0.0; ///< same with the pool alone; it grows with the first person
    f64 vram_mib = 0.0;      ///< same at the end
    f64 pool_mib = 0.0;      ///< the pool's own buffers and textures at the end
    std::map<std::string, f64> pool_memory; ///< MiB by name, from 0.05 up
    std::vector<PortraitPersonReport> persons;
    std::vector<PortraitViewReport> views;
};

namespace {

using Clock = std::chrono::steady_clock;

// argv is UTF-8 (the executable's manifest sets the code page).
[[nodiscard]] std::filesystem::path utf8_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
[[nodiscard]] std::string utf8_text(const std::filesystem::path& path) {
    const auto s = path.u8string();
    return std::string(s.begin(), s.end());
}
[[nodiscard]] f64 ms_since(Clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - start).count();
}

[[nodiscard]] FrameStats stats(std::vector<f64> v) {
    if (v.empty()) return {};
    std::ranges::sort(v);
    // Nearest-rank percentile.
    const auto rank = [&](f64 p) { return v[static_cast<usize>(std::max(1.0, std::ceil(p * static_cast<f64>(v.size()))) - 1.0)]; };
    f64 sum = 0.0;
    for (const f64 x : v) sum += x;
    return {.p50 = rank(0.5), .p99 = rank(0.99), .mean = sum / static_cast<f64>(v.size()), .max = v.back()};
}

struct SceneSun {
    Vec3 to_light{0.0f, 0.0f, 1.0f};
    Vec3 colour{1.0f};
    f32 lux = 0.0f;
};

struct Options {
    std::optional<SceneSun> sun;
    std::filesystem::path pool = "assets/third_party/nobody/human_pool.yhpool";
    std::filesystem::path shaders = "shaders/third_party/nobody";
    std::vector<std::filesystem::path> persons; ///< the views show the first; the others are loaded and drawn once
    bool hair = false;
    render::PortraitMaps maps = render::PortraitMaps::AsPackaged;
    std::filesystem::path views, out;
    std::filesystem::path scene; ///< its DirectionalLight replaces the key, fill and rim of the views
    std::string only;
    u32 width = 1920, height = 1080;
    u32 settle = 96;
    u32 measure = 0;
    bool head_moves = false;
    bool validation = true;
};

/// Small idle motion, so that every geometry pass runs in every frame.
[[nodiscard]] Mat4 idle_pose(const Mat4& rest, u32 frame) {
    const f32 t = static_cast<f32>(frame) / 60.0f;
    return glm::rotate(Mat4(1.0f), glm::radians(0.6f * std::sin(1.7f * t)), Vec3(0.0f, 1.0f, 0.0f)) * rest;
}

/// One frame with the default camera, so that everything a person allocates lazily exists.
[[nodiscard]] Result<void> draw_once(rhi::IRhiDevice& device, render::PortraitRenderer& portrait) {
    render::PortraitView view;
    view.head_pose = portrait.rest_pose();
    auto cmd = device.create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    if (auto r = portrait.record(**cmd, view); !r) return r;
    (*cmd)->end();
    if (auto r = device.submit(**cmd); !r) return r;
    device.wait_idle();
    return {};
}

/// Direction, colour and illuminance of the scene's DirectionalLight.
[[nodiscard]] Result<SceneSun> scene_sun(const std::filesystem::path& path) {
    ecs::World world;
    if (auto loaded = ecs::load_scene_file(world, path); !loaded) return std::unexpected(loaded.error());
    std::optional<SceneSun> sun;
    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::DirectionalLight& light) {
        const Mat4 turn = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
        // A directional light shines along the -Z of its entity.
        sun = SceneSun{.to_light = Vec3(turn * Vec4(0.0f, 0.0f, 1.0f, 0.0f)),
                       .colour = {light.color[0], light.color[1], light.color[2]}, .lux = light.intensity_lux};
    });
    if (!sun) return make_error(ErrorCode::InvalidArgument, "The scene has no DirectionalLight with a Transform.");
    return *sun;
}

[[nodiscard]] Result<PortraitViewReport> review(rhi::IRhiDevice& device, render::PortraitRenderer& portrait, const PortraitViewFile& file,
                                                const Options& opts) {
    render::PortraitView view{.eye = {file.eye[0], file.eye[1], file.eye[2]},
                              .forward = {file.forward[0], file.forward[1], file.forward[2]},
                              .tan_half_fov = file.tan_half_fov,
                              .focus_distance = file.focus_distance,
                              .aperture = file.aperture,
                              .exposure = file.exposure,
                              .backdrop = file.backdrop,
                              .key_yaw = file.key_yaw,
                              .key_pitch = file.key_pitch,
                              .key_level = file.key_level,
                              .fill_level = file.fill_level,
                              .rim_level = file.rim_level,
                              .fill_yaw = file.fill_yaw,
                              .fill_pitch = file.fill_pitch,
                              .mouth_open = file.mouth_open};
    if (opts.sun) render::set_main_light(view, opts.sun->to_light, opts.sun->colour, opts.sun->lux);
    Mat4 pose = portrait.rest_pose();
    if (file.head_pose[15] != 0.0f) std::memcpy(&pose, file.head_pose.data(), sizeof(pose));

    portrait.reset_history();
    std::vector<f64> frame_ms, gpu_ms, hair_ms;
    std::map<std::string, std::vector<f64>> passes;
    std::deque<std::unique_ptr<rhi::IRhiCommandList>> in_flight;
    const auto frame = [&](u32 index, bool measured) -> Result<void> {
        const auto start = Clock::now();
        view.head_pose = opts.head_moves ? idle_pose(pose, index) : pose;
        auto cmd = device.create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        if (auto r = portrait.record(**cmd, view); !r) return r;
        (*cmd)->end();
        if (auto r = device.submit_async(**cmd); !r) return r;
        in_flight.push_back(std::move(*cmd));
        const u64 id = device.last_submission_id();
        if (id > 2) {
            device.wait_for_submission(id - 2);           // a frame is two submissions: the upload batch and itself
            (void)device.take_pass_timings(id - 2);       // hands the timer queries back
        }
        if (in_flight.size() > 3) in_flight.pop_front();
        if (measured) frame_ms.push_back(ms_since(start));
        return {};
    };
    for (u32 i = 0; i < opts.settle; ++i) {
        if (auto r = frame(i, false); !r) return std::unexpected(r.error());
    }
    for (u32 i = 0; i < opts.measure; ++i) {
        if (auto r = frame(opts.settle + i, true); !r) return std::unexpected(r.error());
    }
    // GPU pass timers need one finished submission at a time; wall time above stays free of that wait.
    for (u32 i = 0; i < opts.measure; ++i) {
        device.wait_idle();
        (void)device.take_pass_timings(device.last_submission_id());
        if (auto r = frame(opts.settle + opts.measure + i, false); !r) return std::unexpected(r.error());
        device.wait_idle();
        f64 total = 0.0, hair = 0.0;
        std::map<std::string, f64> one;
        for (const auto& t : device.take_pass_timings(device.last_submission_id())) {
            total += t.gpu_time_ms;
            if (t.pass_name.starts_with("hair")) hair += t.gpu_time_ms;
            one[t.pass_name] += t.gpu_time_ms;
        }
        gpu_ms.push_back(total);
        hair_ms.push_back(hair);
        for (const auto& [name, ms] : one) passes[name].push_back(ms);
    }
    device.wait_idle();

    PortraitViewReport report{.name = file.name, .image = file.name + ".png", .frame_ms = stats(frame_ms), .gpu_ms = stats(gpu_ms),
                             .hair_ms = stats(hair_ms)};
    for (const auto& [name, ms] : passes) report.pass_ms[name] = stats(ms).p50;
    auto pixels = device.readback_texture(portrait.output());
    if (!pixels) return std::unexpected(pixels.error());
    if (auto r = asset::write_png_rgba8(utf8_text(opts.out / utf8_path(report.image)),
                                        {.width = opts.width, .height = opts.height, .pixels = std::move(*pixels)});
        !r) {
        return std::unexpected(r.error());
    }
    return report;
}

[[nodiscard]] Result<PortraitReviewReport> run(const Options& opts) {
    std::ifstream in(opts.views, std::ios::binary);
    if (!in) return make_error(ErrorCode::IoError, "Cannot open " + utf8_text(opts.views));
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    std::vector<PortraitViewFile> views;
    if (const auto e = glz::read_json(views, text)) return make_error(ErrorCode::ParseError, glz::format_error(e, text));

    auto device = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = opts.validation,
                                          .enable_gpu_timestamps = true});
    if (!device) return std::unexpected(device.error());
    auto& dev = **device;
    const auto vram = [&] { return static_cast<f64>(dev.resource_stats().vram_usage_bytes) / (1024.0 * 1024.0); };
    PortraitReviewReport report{.adapter = dev.capabilities().adapter_name, .width = opts.width, .height = opts.height,
                                .settle_frames = opts.settle, .measured_frames = opts.measure, .head_moves = opts.head_moves,
                                .hair = opts.hair,
                                .validation_layer = dev.validation_layer_active(), .vram_idle_mib = vram()};
    {
        constexpr f64 kMib = 1024.0 * 1024.0;
        const auto by_name = [&](const std::vector<render::PortraitMemory>& items) {
            std::map<std::string, f64> out;
            for (const auto& item : items) {
                if (static_cast<f64>(item.bytes) >= 0.05 * kMib) out[item.name] = static_cast<f64>(item.bytes) / kMib;
            }
            return out;
        };
        const auto start = Clock::now();
        auto pool = render::PortraitPool::create(dev, {.package = opts.pool, .shader_dir = opts.shaders, .width = opts.width, .height = opts.height});
        if (!pool) return std::unexpected(pool.error());
        report.pool_ms = ms_since(start);
        dev.wait_idle();
        report.vram_pool_mib = vram();
        std::vector<std::unique_ptr<render::PortraitRenderer>> persons;
        for (const auto& file : opts.persons) {
            const f64 before = vram();
            const auto person_start = Clock::now();
            auto person = render::PortraitRenderer::create(*pool, {.person = file, .hair = opts.hair, .maps = opts.maps});
            if (!person) return std::unexpected(person.error());
            PortraitPersonReport r{.file = utf8_text(file.filename()), .create_ms = ms_since(person_start)};
            if (opts.persons.size() > 1) { // alone, the first view stays the first frame
                if (auto drawn = draw_once(dev, **person); !drawn) return std::unexpected(drawn.error());
            }
            r.own_mib = static_cast<f64>((*person)->memory_bytes()) / kMib;
            r.added_vram_mib = vram() - before;
            r.memory = by_name((*person)->memory());
            report.persons.push_back(std::move(r));
            persons.push_back(std::move(*person));
        }
        for (const auto& view : views) {
            if (!opts.only.empty() && view.name != opts.only) continue;
            auto r = review(dev, *persons.front(), view, opts);
            if (!r) return std::unexpected(r.error());
            report.views.push_back(std::move(*r));
        }
        report.pool_mib = static_cast<f64>((*pool)->memory_bytes()) / kMib;
        report.pool_memory = by_name((*pool)->memory());
        report.vram_mib = vram();
    }
    dev.wait_idle();
    report.validation_errors = dev.validation_error_count();
    return report;
}

} // namespace

int handle_portrait_review(std::span<std::string_view> args) {
    Options opts;
    const auto usage = [] {
        std::cerr << "Usage: yunreal_cli portrait-review --views <views.json> --out <dir> [--person <file.yhuman>]... [--pool <file.yhpool>]\n"
                     "       [--only <view>] [--width 1920] [--height 1080] [--settle 96] [--measure <frames>] [--move-head] [--hair]\n"
                     "       [--maps packaged|compact|exact] [--shaders <dir>] [--no-validation] [--scene <file.yun.scene.json>]\n"
                     "--scene takes the first DirectionalLight of the scene as the main light.\n"
                     "The views show the first person; further ones are loaded and drawn once, to measure their memory.\n";
        return 1;
    };
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--move-head") {
            opts.head_moves = true;
            continue;
        }
        if (args[i] == "--hair") {
            opts.hair = true;
            continue;
        }
        if (args[i] == "--no-validation") {
            opts.validation = false;
            continue;
        }
        if (i + 1 >= args.size()) return usage();
        const std::string_view key = args[i], value = args[++i];
        const auto number = [&](u32& target) {
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), target);
            return ec == std::errc{} && end == value.data() + value.size();
        };
        bool ok = true;
        if (key == "--views") opts.views = utf8_path(value);
        else if (key == "--out") opts.out = utf8_path(value);
        else if (key == "--person") opts.persons.push_back(utf8_path(value));
        else if (key == "--pool") opts.pool = utf8_path(value);
        else if (key == "--maps" && value == "packaged") opts.maps = render::PortraitMaps::AsPackaged;
        else if (key == "--maps" && value == "compact") opts.maps = render::PortraitMaps::Compact;
        else if (key == "--maps" && value == "exact") opts.maps = render::PortraitMaps::Exact;
        else if (key == "--shaders") opts.shaders = utf8_path(value);
        else if (key == "--only") opts.only = std::string(value);
        else if (key == "--scene") opts.scene = utf8_path(value);
        else if (key == "--width") ok = number(opts.width) && opts.width >= 64 && opts.width <= 4096;
        else if (key == "--height") ok = number(opts.height) && opts.height >= 64 && opts.height <= 4096;
        else if (key == "--settle") ok = number(opts.settle) && opts.settle > 0 && opts.settle <= 10000;
        else if (key == "--measure") ok = number(opts.measure) && opts.measure <= 10000;
        else ok = false;
        if (!ok) return usage();
    }
    if (opts.views.empty() || opts.out.empty()) return usage();
    if (opts.persons.empty()) opts.persons.emplace_back("assets/third_party/nobody/adam58.yhuman");
    std::error_code ec;
    std::filesystem::create_directories(opts.out, ec);
    if (!opts.scene.empty()) {
        auto sun = scene_sun(opts.scene);
        if (!sun) {
            std::cerr << "Error: " << describe(sun.error()) << '\n';
            return 1;
        }
        opts.sun = *sun;
    }
    auto report = run(opts);
    if (!report) {
        std::cerr << "Error: " << describe(report.error()) << '\n';
        return 1;
    }
    std::string json;
    if (glz::write<glz::opts{.prettify = true}>(*report, json)) return 1;
    std::ofstream(opts.out / "report.json", std::ios::binary) << json << '\n';
    std::cout << json << '\n';
    return report->validation_errors == 0 ? 0 : 2;
}

} // namespace yr::cli
