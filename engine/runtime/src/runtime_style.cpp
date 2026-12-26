// Art style presets (RenderStyle -> render::StylePass) and the orthographic / isometric camera: the
// per-frame side and the MCP tools render.set_style_preset, render.get_style_preset, camera.set_projection.
// Also the geometry views "clay" and "wireframe" (render.set_debug_view), which leave the final image alone.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/render_style.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

namespace yr::runtime {

namespace style_json_detail {

struct StyleParams {
    std::string preset;
    std::optional<f32> strength, outline, pattern_scale;
    std::optional<u32> pixel_height, levels;
    std::optional<std::array<f32, 3>> ink, paper;
};

struct ProjectionParams {
    std::string camera_entity;
    std::string mode;
    std::optional<f32> ortho_height_m, yaw_deg, pitch_deg, distance_m;
    std::optional<std::string> target;
    std::optional<std::array<f32, 3>> focus;
};

struct DebugViewParams {
    std::string view;
};

struct DebugViewResponse {
    bool ok = true;
    std::string view;
};

struct PresetInfo {
    std::string name;
    std::string use_for;
};

struct StyleResponse {
    bool ok = true;
    ecs::RenderStyle style;
    bool active = false;        ///< a style pass runs
    u32 pixel_size = 1;         ///< output pixels per big pixel (retro_3d, pixel_art, 1bit)
    std::vector<PresetInfo> presets;
    std::string note;
};

struct ProjectionResponse {
    bool ok = true;
    std::string camera_entity;
    ecs::Camera camera;
    std::array<f32, 3> position{}; ///< where the image is rendered from
    std::array<f32, 3> rotation_euler_deg{};
};

/// Same order as ecs::kStylePresets.
constexpr std::array<std::string_view, 8> kUseFor{
    "realistic look, the default; no pass runs",
    "anime / comic action, bright stylised worlds: light in flat bands, ink outlines",
    "32-bit console nostalgia, lo-fi horror: big pixels, 15-bit colour, ordered dither",
    "pixel-art RPG or strategy, best with an isometric camera: limited palette, one-pixel outlines",
    "pencil story, notebook or concept look: paper, hatching that sticks to surfaces",
    "picture book, calm exploration: washes, pigment edges, paper grain",
    "two-colour e-ink / early computer look, puzzle and mystery: dithered black and white",
    "geometry check and technical / hacker look: visible triangle edges on a dark ground"};

template <class T>
[[nodiscard]] Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    if (params.empty()) return p;
    if (auto e = glz::read_json(p, params)) { // unknown keys fail: a misspelt parameter must not pass silently
        return make_error(ErrorCode::ParseError, std::string(tool) + ": " + glz::format_error(e, params));
    }
    return p;
}

template <class T>
[[nodiscard]] Result<std::string> write(const T& value) {
    std::string out;
    if (glz::write_json(value, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the style state.");
    return out;
}

[[nodiscard]] render::StyleFrame style_frame_of(const ecs::RenderStyle& s) {
    const usize index = ecs::style_preset_index(s.preset).value_or(0u);
    render::StyleFrame f = render::style_defaults(static_cast<render::StylePreset>(index));
    f.strength = s.strength;
    f.outline = s.outline;
    f.pattern_scale = s.pattern_scale;
    if (s.pixel_height != 0u) f.pixel_height = s.pixel_height;
    if (s.levels != 0u) f.levels = static_cast<f32>(s.levels);
    if (s.ink) f.ink = *s.ink;
    if (s.paper) f.paper = *s.paper;
    return f;
}

[[nodiscard]] flecs::entity first_style(ecs::World& world) {
    flecs::entity found;
    world.raw().each([&](flecs::entity e, const ecs::RenderStyle&) {
        if (!found.is_valid()) found = e;
    });
    return found;
}

} // namespace style_json_detail

using namespace style_json_detail;

void EngineRuntime::Impl::begin_style_frame() {
    style_frame = {};
    const flecs::entity e = first_style(world);
    if (!e.is_valid()) return;
    const ecs::RenderStyle& s = e.get<ecs::RenderStyle>();
    if (s.preset == "photoreal") return;
    if (auto r = ecs::validate_render_style(s); !r) {
        if (style_warned != r.error().message) log_warn("RenderStyle ignored: " + r.error().message);
        style_warned = r.error().message;
        return;
    }
    style_frame = style_frame_of(s);
}

ecs::Transform EngineRuntime::Impl::resolve_ortho_camera(const ecs::Camera& cam, const ecs::Transform& authored) {
    ecs::Transform pose = ecs::camera_pose(cam, authored, ecs::isometric_target_position(world, cam));
    const u32 cell = style_frame.active() ? render::style_cell_size(style_frame, render_height) : 1u;
    if (cell <= 1u) return pose;
    const f32 step = cam.ortho_height_m / static_cast<f32>(render_height) * static_cast<f32>(cell);
    const Mat4 rot = ecs::euler_yxz_deg_to_mat4(pose.rotation_euler_deg);
    Vec3 p(pose.position[0], pose.position[1], pose.position[2]);
    for (int axis = 0; axis < 2; ++axis) { // right and up of the image
        const Vec3 dir(rot[axis]);
        const f32 along = glm::dot(p, dir);
        p += dir * (std::round(along / step) * step - along);
    }
    pose.position = {p.x, p.y, p.z};
    return pose;
}

Result<void> EngineRuntime::Impl::register_style_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                        const render::PbrCameraData& unjittered,
                                                        const std::vector<render::PbrDrawItem>& draws) {
    if (!style_frame.active()) return {};
    render::RdgPassDesc pass{.name = "style", .type = render::RdgPassType::Graphics,
                             .reads = {"final_ldr", "depth", "gbuffer_normal", "gbuffer_albedo"}, .writes = {"final_ldr"}};
    const bool wire = style_frame.preset == render::StylePreset::Wireframe;
    if (wire) {
        auto lines = render::register_wireframe_lines(
            graph, [this, camera = unjittered, draws](rhi::IRhiDevice& dev, rhi::IRhiCommandList& cmd,
                                                      const render::PbrGbufferTargets& targets) {
                return pbr_pipeline.render_gbuffer(dev, cmd, camera, draws, targets);
            });
        if (!lines) return lines;
        pass.reads.emplace_back("wire_depth");
    }
    if (!style_pass) style_pass = std::make_unique<render::StylePass>();
    return graph.add_pass(pass, [this, wire, camera](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
        const render::StyleInputs in{.target = ctx.texture("final_ldr"),
                                     .depth = ctx.texture("depth"),
                                     .normal = ctx.texture("gbuffer_normal"),
                                     .albedo = ctx.texture("gbuffer_albedo"),
                                     .wire_depth = wire ? ctx.texture("wire_depth") : rhi::TextureHandle{},
                                     .camera = camera,
                                     .time_s = sim_time_seconds};
        return style_pass->record(*ctx.device, cmd, style_frame, in, true);
    });
}

Result<void> EngineRuntime::Impl::register_view_passes(render::RenderGraph& graph, const render::PbrCameraData& camera,
                                                       const render::PbrCameraData& unjittered,
                                                       const std::vector<render::PbrDrawItem>& draws,
                                                       const std::vector<std::string>& extra_aov_outputs) {
    for (const auto& [view, name, preset] : {std::tuple{DebugView::Clay, "clay", render::StylePreset::Clay},
                                             std::tuple{DebugView::Wireframe, "wireframe", render::StylePreset::Wireframe}}) {
        if (debug_view != view && std::ranges::find(extra_aov_outputs, name) == extra_aov_outputs.end()) continue;
        const bool wire = view == DebugView::Wireframe;
        const std::string output = name;
        if (auto r = graph.add_resource({.name = output, .format = "RGBA8_UNORM", .render_target = true}); !r) return r;
        render::RdgPassDesc pass{.name = "view_" + output, .type = render::RdgPassType::Graphics,
                                 .reads = {"depth", "gbuffer_normal", "gbuffer_albedo", wire ? "wire_depth" : "gtao"},
                                 .writes = {output}};
        // The wireframe style has already registered the same lines.
        if (wire && !(style_frame.active() && style_frame.preset == render::StylePreset::Wireframe)) {
            auto lines = render::register_wireframe_lines(
                graph, [this, camera = unjittered, draws](rhi::IRhiDevice& dev, rhi::IRhiCommandList& cmd,
                                                          const render::PbrGbufferTargets& targets) {
                    return pbr_pipeline.render_gbuffer(dev, cmd, camera, draws, targets);
                });
            if (!lines) return lines;
        }
        if (!view_pass) view_pass = std::make_unique<render::StylePass>();
        auto added = graph.add_pass(pass, [this, wire, preset, output, camera](rhi::IRhiCommandList& cmd,
                                                                               const render::RdgExecutionContext& ctx) -> Result<void> {
            const render::StyleInputs in{.target = ctx.texture(output),
                                         .depth = ctx.texture("depth"),
                                         .normal = ctx.texture("gbuffer_normal"),
                                         .albedo = ctx.texture("gbuffer_albedo"),
                                         .wire_depth = wire ? ctx.texture("wire_depth") : rhi::TextureHandle{},
                                         .camera = camera,
                                         .ao = wire ? rhi::TextureHandle{} : ctx.texture("gtao"),
                                         .target_is_empty = true};
            return view_pass->record(*ctx.device, cmd, render::style_defaults(preset), in, true);
        });
        if (!added) return added;
        if (auto r = graph.mark_output(output); !r) return r;
    }
    return {};
}

Result<std::string> EngineRuntime::Impl::set_debug_view_json(std::string_view params) {
    auto p = parse<DebugViewParams>(params, "render.set_debug_view");
    if (!p) return std::unexpected(p.error());
    if (p->view == "off") debug_view = DebugView::Off;
    else if (p->view == "clay") debug_view = DebugView::Clay;
    else if (p->view == "wireframe") debug_view = DebugView::Wireframe;
    else return make_error(ErrorCode::InvalidArgument, "render.set_debug_view: view must be off, clay or wireframe.");
    return write(DebugViewResponse{.view = p->view});
}

void EngineRuntime::set_debug_view(DebugView view) noexcept {
    if (impl_) impl_->debug_view = view;
}

DebugView EngineRuntime::debug_view() const noexcept { return impl_ ? impl_->debug_view : DebugView::Off; }

void EngineRuntime::Impl::release_style() {
    if (style_pass && device) style_pass->destroy(*device);
    if (view_pass && device) view_pass->destroy(*device);
    view_pass.reset();
    style_pass.reset();
    style_frame = {};
}

Result<std::string> EngineRuntime::Impl::style_json(std::string note) {
    StyleResponse r{.note = std::move(note)};
    if (const flecs::entity e = first_style(world); e.is_valid()) r.style = e.get<ecs::RenderStyle>();
    const render::StyleFrame f = style_frame_of(r.style);
    r.active = f.active() && ecs::validate_render_style(r.style).has_value();
    r.pixel_size = r.active ? render::style_cell_size(f, config.height) : 1u;
    for (usize i = 0; i < kUseFor.size(); ++i) {
        r.presets.push_back({.name = std::string(ecs::kStylePresets[i]), .use_for = std::string(kUseFor[i])});
    }
    return write(r);
}

Result<std::string> EngineRuntime::Impl::set_style_json(std::string_view params) {
    auto p = parse<StyleParams>(params, "render.set_style_preset");
    if (!p) return std::unexpected(p.error());
    flecs::entity e = first_style(world);
    ecs::RenderStyle s = e.is_valid() ? e.get<ecs::RenderStyle>() : ecs::RenderStyle{};
    // A new preset starts from its own tuning; the same (or no) name adjusts the running one.
    if (!p->preset.empty() && p->preset != s.preset) s = ecs::RenderStyle{.preset = p->preset};
    if (p->strength) s.strength = *p->strength;
    if (p->outline) s.outline = *p->outline;
    if (p->pattern_scale) s.pattern_scale = *p->pattern_scale;
    if (p->pixel_height) s.pixel_height = *p->pixel_height;
    if (p->levels) s.levels = *p->levels;
    if (p->ink) s.ink = p->ink;
    if (p->paper) s.paper = p->paper;
    if (auto r = ecs::validate_render_style(s); !r) return std::unexpected(r.error());
    if (!e.is_valid()) {
        if (s.preset == "photoreal") return style_json("already photoreal: nothing was added to the scene");
        e = world.raw().entity("RenderStyle");
    }
    e.set<ecs::RenderStyle>(s);
    return style_json({});
}

Result<std::string> EngineRuntime::Impl::set_projection_json(std::string_view params) {
    auto p = parse<ProjectionParams>(params, "camera.set_projection");
    if (!p) return std::unexpected(p.error());
    flecs::entity e;
    if (!p->camera_entity.empty()) {
        const u64 id = detail::find_scene_entity<ecs::Camera>(world, p->camera_entity);
        if (id == 0) {
            return make_error(ErrorCode::NotFound, "No camera '" + p->camera_entity + "'. Fix: pass the id of an entity with a Camera.");
        }
        e = flecs::entity(world.raw(), id);
    } else {
        world.raw().each([&](flecs::entity c, const ecs::Transform&, const ecs::Camera& cam) {
            if (!e.is_valid() || cam.primary) e = c;
        });
        if (!e.is_valid()) return make_error(ErrorCode::NotFound, "The scene has no camera.");
    }
    ecs::Camera cam = e.get<ecs::Camera>();
    if (!p->mode.empty()) cam.projection = p->mode;
    if (p->ortho_height_m) cam.ortho_height_m = *p->ortho_height_m;
    if (p->yaw_deg) cam.iso_yaw_deg = *p->yaw_deg;
    if (p->pitch_deg) cam.iso_pitch_deg = *p->pitch_deg;
    if (p->distance_m) cam.iso_distance_m = *p->distance_m;
    if (p->focus) cam.iso_focus = *p->focus;
    if (p->target) {
        if (!p->target->empty() && detail::find_scene_entity<ecs::Transform>(world, *p->target) == 0) {
            return make_error(ErrorCode::NotFound, "No entity '" + *p->target + "' to look at.");
        }
        cam.iso_target = *p->target;
    }
    if (auto r = ecs::validate_camera_projection(cam); !r) return std::unexpected(r.error());
    e.set<ecs::Camera>(cam);
    const ecs::Transform authored = e.has<ecs::Transform>() ? e.get<ecs::Transform>() : ecs::Transform{};
    const ecs::Transform pose = ecs::camera_pose(cam, authored, ecs::isometric_target_position(world, cam));
    return write(ProjectionResponse{.camera_entity = std::string(e.name().c_str()), .camera = cam,
                                    .position = pose.position, .rotation_euler_deg = pose.rotation_euler_deg});
}

void EngineRuntime::Impl::register_style_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool({.name = "render.set_style_preset",
                            .description = "Art style of the whole 3D image: photoreal (default, no cost), cel_shading, retro_3d, pixel_art, "
                                           "sketch, watercolor, 1bit, wireframe. The HUD stays sharp on top. Switching the preset resets the "
                                           "tuning; other keys adjust it. Stored as RenderStyle in the scene.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"preset":{"type":"string","enum":["photoreal","cel_shading","retro_3d","pixel_art","sketch","watercolor","1bit","wireframe"]},"strength":{"type":"number","minimum":0,"maximum":1,"description":"blend over the photoreal image"},"outline":{"type":"number","minimum":0,"maximum":2,"description":"line strength"},"pattern_scale":{"type":"number","minimum":0.25,"maximum":4,"description":"stroke spacing (sketch), paper and wash size (watercolor)"},"pixel_height":{"type":"integer","minimum":0,"maximum":1080,"description":"retro_3d, pixel_art, 1bit: image lines, 0 = default"},"levels":{"type":"integer","minimum":0,"maximum":64,"description":"light bands (cel), lightness steps (pixel_art), steps per channel (retro_3d), 0 = default"},"ink":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"dark / line colour, linear RGB"},"paper":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"light / background colour, linear RGB"}}})J"},
                           [this](std::string_view p) { return set_style_json(p); });
    registry.register_tool({.name = "render.get_style_preset",
                            .description = "Current art style and the list of presets with what each is for.",
                            .input_schema_json = R"J({"type":"object","additionalProperties":false,"properties":{}})J"},
                           [this](std::string_view) { return style_json({}); });
    registry.register_tool({.name = "render.set_debug_view",
                            .description = "Renders an untextured clay or a wireframe view of the live camera beside the final image, which "
                                           "does not change (editor split view, profiling). Default off = no cost. One-off captures do not "
                                           "need it: ask render.capture_aov for the aovs lit, clay, wireframe.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"required":["view"],"properties":{"view":{"type":"string","enum":["off","clay","wireframe"]}}})J"},
                           [this](std::string_view p) { return set_debug_view_json(p); });
    registry.register_tool({.name = "camera.set_projection",
                            .description = "Projection of a camera (default: the primary one): perspective, orthographic (parallel rays along its "
                                           "Transform) or isometric (quarter view around target / focus from yaw / pitch; the Transform is kept, "
                                           "so perspective brings the old view back). pitch 35.264 = true isometric, 30 = 2:1 tiles.",
                            .input_schema_json =
                                R"J({"type":"object","additionalProperties":false,"properties":{"camera_entity":{"type":"string"},"mode":{"type":"string","enum":["perspective","orthographic","isometric"]},"ortho_height_m":{"type":"number","exclusiveMinimum":0,"description":"metres from the bottom to the top of the image"},"yaw_deg":{"type":"number","minimum":-360,"maximum":360},"pitch_deg":{"type":"number","minimum":5,"maximum":89},"distance_m":{"type":"number","minimum":0,"description":"0 = automatic"},"target":{"type":"string","description":"entity to follow, \"\" = the world origin"},"focus":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"offset from the target (m)"}}})J"},
                           [this](std::string_view p) { return set_projection_json(p); });
}

} // namespace yr::runtime
