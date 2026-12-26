// Art style presets (see style_pass.hpp): a small first pass (big pixels or paint smoothing) and one
// full-size pass. Pipelines compile on the first frame that uses them.
#include "yunreal/render/style_pass.hpp"

#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::render {

namespace {

struct alignas(16) StyleConstantsGpu {
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> resolution{};
    std::array<f32, 4> grid{};
    std::array<f32, 4> depth{};
    std::array<f32, 4> params{};
    std::array<f32, 4> ink{};
    std::array<f32, 4> paper{};
    std::array<f32, 4> view_dir{};
};
constexpr u64 kUboStride = 256;
static_assert(sizeof(StyleConstantsGpu) <= kUboStride);
constexpr u32 kUboRing = 8; // one per frame, more than the frames in flight

/// First pass and final entry of a preset.
struct Recipe {
    const char* prep_entry; ///< nullptr = none
    const char* prep_define;
    const char* final_entry;
    u32 paint_radius;       ///< fs_paint only
};
constexpr std::array<Recipe, kStylePresetCount + 1> kRecipes{{ // scene presets, then Clay
    {nullptr, nullptr, nullptr, 0},
    {"fs_paint", nullptr, "fs_cel", 2},
    {"fs_cells", "STYLE_RETRO", "fs_cells", 0},
    {"fs_cells", "STYLE_PIXEL_ART", "fs_cells", 0},
    {"fs_paint", nullptr, "fs_sketch", 1},
    {"fs_paint", nullptr, "fs_watercolor", 4},
    {"fs_cells", nullptr, "fs_1bit", 0},
    {nullptr, nullptr, "fs_wireframe", 0},
    {nullptr, nullptr, "fs_clay", 0},
}};

[[nodiscard]] u32 default_pixel_height(StylePreset p) noexcept {
    switch (p) {
    case StylePreset::Retro3d: return 240u;
    case StylePreset::PixelArt: return 216u;
    case StylePreset::OneBit: return 360u;
    default: return 0u;
    }
}

} // namespace

StyleFrame style_defaults(StylePreset preset) noexcept {
    StyleFrame f{.preset = preset, .pixel_height = default_pixel_height(preset)};
    switch (preset) {
    case StylePreset::CelShading:
        f.levels = 3.0f;
        f.ink = {0.008f, 0.007f, 0.014f};
        break;
    case StylePreset::Retro3d: f.levels = 32.0f; break; // 5 bits per channel
    case StylePreset::PixelArt:
        f.levels = 6.0f;
        f.ink = {0.012f, 0.008f, 0.03f};
        break;
    case StylePreset::Sketch:
        f.ink = {0.035f, 0.035f, 0.042f};
        f.paper = {0.88f, 0.86f, 0.80f};
        break;
    case StylePreset::Watercolor: f.paper = {0.94f, 0.92f, 0.86f}; break;
    case StylePreset::OneBit:
        f.ink = {0.026f, 0.026f, 0.031f};
        f.paper = {0.80f, 0.86f, 0.73f};
        break;
    case StylePreset::Wireframe:
        f.ink = {0.45f, 0.85f, 1.0f};
        f.paper = {0.045f, 0.055f, 0.075f};
        break;
    case StylePreset::Clay: f.paper = {0.62f, 0.60f, 0.57f}; break;
    default: break;
    }
    return f;
}

u32 style_cell_size(const StyleFrame& frame, u32 height) noexcept {
    const u32 def = default_pixel_height(frame.preset);
    if (def == 0u) return 1u;
    const u32 lines = std::clamp(frame.pixel_height != 0u ? frame.pixel_height : def, 1u, (std::max)(height, 1u));
    return (std::max)(static_cast<u32>(std::lround(static_cast<f64>(height) / lines)), 1u);
}

struct StylePass::Impl {
    struct Pipeline {
        const char* entry = nullptr;
        const char* define = nullptr;
        rhi::Format format = rhi::Format::Unknown;
        rhi::PipelineHandle pso{};
    };
    struct Target {
        rhi::TextureHandle texture{};
        UVec2 size{0, 0};
        rhi::Format format = rhi::Format::Unknown;
    };
    struct Retired {
        rhi::TextureHandle texture;
        u64 ready_epoch = 0;
    };
    std::optional<Error> error; ///< sticky: a broken shader must not recompile every frame
    std::unique_ptr<asset::IShaderCompiler> compiler;
    rhi::ShaderHandle vs{};
    std::vector<rhi::ShaderHandle> shaders;
    std::vector<Pipeline> pipelines;
    rhi::SamplerHandle linear{};
    rhi::BufferHandle ubo{};
    rhi::TextureHandle black{};
    u32 ubo_next = 0;
    Target source, prep;
    std::vector<Retired> retired;
    bool reversed_z = true;

    [[nodiscard]] Result<rhi::ShaderHandle> compile(rhi::IRhiDevice& device, const char* file, const char* entry,
                                                    const char* define, rhi::ShaderStage stage);
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, bool reversed);
    [[nodiscard]] Result<rhi::PipelineHandle> pipeline(rhi::IRhiDevice& device, const char* file, const char* entry,
                                                       const char* define, rhi::Format format);
    [[nodiscard]] Result<void> ensure(rhi::IRhiDevice& device, Target& t, UVec2 size, rhi::Format format, bool render_target,
                                      const char* name);
};

Result<rhi::ShaderHandle> StylePass::Impl::compile(rhi::IRhiDevice& device, const char* file, const char* entry,
                                                   const char* define, rhi::ShaderStage stage) {
    const std::string path = postfx_detail::find_shader_path(std::string("shaders/postfx/") + file);
    if (path.empty()) return make_error(ErrorCode::NotFound, std::string("shaders/postfx/") + file + " not found.");
    std::vector<std::string> defines;
    if (reversed_z) defines.emplace_back("YR_REVERSED_Z");
    if (define != nullptr) defines.emplace_back(define);
    auto spirv = compiler->compile({.source_path = path, .entry_point = entry, .target = asset::ShaderTarget::SpirV,
                                    .defines = std::move(defines)});
    if (!spirv) return std::unexpected(spirv.error());
    auto shader = device.create_shader({.stage = stage, .spirv = std::move(spirv->bytecode), .entry_point = "main",
                                        .debug_name = std::string("style_") + entry});
    if (shader) shaders.push_back(*shader);
    return shader;
}

Result<void> StylePass::Impl::initialize(rhi::IRhiDevice& device, bool reversed) {
    if (error) return std::unexpected(*error);
    if (ubo.is_valid()) return {};
    reversed_z = reversed;
    const auto fail = [&](const Error& e) -> Result<void> {
        error = e;
        return std::unexpected(e);
    };
    auto c = asset::create_slang_compiler();
    if (!c) return fail(c.error());
    compiler = std::move(*c);
    auto v = compile(device, "style.slang", "vs_main", nullptr, rhi::ShaderStage::Vertex);
    if (!v) return fail(v.error());
    vs = *v;
    auto s = device.create_sampler({.debug_name = "style_linear"});
    if (!s) return fail(s.error());
    linear = *s;
    auto t = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM, .debug_name = "style_black"});
    if (!t) return fail(t.error());
    black = *t;
    constexpr std::array<u8, 4> kZero{0, 0, 0, 0};
    if (auto r = device.upload_texture(black, kZero, 0); !r) return fail(r.error());
    auto b = device.create_buffer({.size_bytes = kUboStride * kUboRing, .uniform_buffer = true, .debug_name = "style_ubo"});
    if (!b) return fail(b.error());
    ubo = *b;
    return {};
}

Result<rhi::PipelineHandle> StylePass::Impl::pipeline(rhi::IRhiDevice& device, const char* file, const char* entry,
                                                      const char* define, rhi::Format format) {
    // `entry` alone is not unique: fs_cells exists in both files; the define tells the variants apart.
    const std::string_view key_define = define != nullptr ? define : file;
    for (const Pipeline& p : pipelines) {
        if (p.format == format && std::string_view(p.entry) == entry && std::string_view(p.define) == key_define) return p.pso;
    }
    auto fs = compile(device, file, entry, define, rhi::ShaderStage::Fragment);
    if (!fs) {
        error = fs.error();
        return std::unexpected(fs.error());
    }
    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> bindings = {{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 7, .kind = K::Sampler}};
    for (u32 i = 1; i <= 6u; ++i) bindings.push_back({.binding = i, .is_texture = true, .kind = K::TextureSrv});
    auto pso = device.create_graphics_pipeline({
        .vertex_shader = vs,
        .fragment_shader = *fs,
        .bindings = std::move(bindings),
        .color_formats = {format},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = std::string("style_") + entry,
    });
    if (!pso) {
        error = pso.error();
        return std::unexpected(pso.error());
    }
    pipelines.push_back({entry, define != nullptr ? define : file, format, *pso});
    return *pso;
}

Result<void> StylePass::Impl::ensure(rhi::IRhiDevice& device, Target& t, UVec2 size, rhi::Format format, bool render_target,
                                     const char* name) {
    if (t.texture.is_valid() && t.size.x == size.x && t.size.y == size.y && t.format == format) return {};
    if (t.texture.is_valid()) retired.push_back({t.texture, device.completed_submission_count() + 3u});
    t = {};
    auto created = device.create_texture({.width = size.x, .height = size.y, .format = format, .render_target = render_target,
                                          .debug_name = name});
    if (!created) return std::unexpected(created.error());
    t = {.texture = *created, .size = size, .format = format};
    return {};
}

StylePass::StylePass() = default;
StylePass::~StylePass() = default;
StylePass::StylePass(StylePass&&) noexcept = default;
StylePass& StylePass::operator=(StylePass&&) noexcept = default;

bool StylePass::initialized() const noexcept { return impl_ != nullptr; }

Result<void> StylePass::prewarm(rhi::IRhiDevice& device, StylePreset preset, bool reversed_z) {
    const Recipe& recipe = kRecipes[static_cast<usize>(preset)];
    if (recipe.final_entry == nullptr) return {};
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (auto r = impl_->initialize(device, reversed_z); !r) return r;
    if (recipe.prep_entry != nullptr) {
        auto p = impl_->pipeline(device, "style_prep.slang", recipe.prep_entry, recipe.prep_define, rhi::Format::RGBA8_UNORM);
        if (!p) return std::unexpected(p.error());
    }
    auto p = impl_->pipeline(device, "style.slang", recipe.final_entry, nullptr, rhi::Format::RGBA8_UNORM);
    if (!p) return std::unexpected(p.error());
    return {};
}

Result<void> StylePass::record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const StyleFrame& frame,
                               const StyleInputs& in, bool reversed_z) {
    if (!frame.active()) return {};
    if (!in.depth.is_valid() || !in.normal.is_valid() || !in.albedo.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "Style presets need the depth, normal and albedo targets.");
    }
    if (frame.preset == StylePreset::Wireframe && !in.wire_depth.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "The wireframe style needs the depth of the line pass.");
    }
    if (!impl_) impl_ = std::make_unique<Impl>();
    Impl& s = *impl_;
    if (auto r = s.initialize(device, reversed_z); !r) return r;
    const u64 completed = device.completed_submission_count();
    std::erase_if(s.retired, [&](const Impl::Retired& r) {
        if (completed < r.ready_epoch) return false;
        device.destroy_texture(r.texture);
        return true;
    });

    const UVec2 size = device.texture_extent(in.target);
    const rhi::Format format = device.texture_format(in.target);
    if (size.x == 0u || size.y == 0u || format == rhi::Format::Unknown) {
        return make_error(ErrorCode::InvalidArgument, "Style presets need a valid colour target.");
    }
    const Recipe& recipe = kRecipes[static_cast<usize>(frame.preset)];
    rhi::TextureHandle source = s.black;
    if (!in.target_is_empty) {
        if (auto r = s.ensure(device, s.source, size, format, false, "style_source"); !r) return r;
        cmd.copy_texture(s.source.texture, in.target);
        source = s.source.texture;
    }
    const bool clay_ao = frame.preset == StylePreset::Clay && in.ao.is_valid();

    const u32 cell = style_cell_size(frame, size.y);
    const bool cells = cell > 1u || recipe.paint_radius == 0u;
    const UVec2 prep_size = cells ? UVec2((size.x + cell - 1u) / cell, (size.y + cell - 1u) / cell)
                                  : UVec2((std::max)(size.x / 2u, 1u), (std::max)(size.y / 2u, 1u));

    const f32 w = static_cast<f32>(size.x);
    const f32 h = static_cast<f32>(size.y);
    const auto& iv = in.camera.inv_view_proj;
    // Column 2 of the inverse view matrix's rotation = row 2 of the view matrix: toward the viewer.
    const auto& view = in.camera.view;
    const f32 proj11 = (std::max)(std::abs(in.camera.proj[5]), 1e-6f);
    const StyleConstantsGpu c{
        .inv_view_proj = iv,
        .resolution = {w, h, 1.0f / w, 1.0f / h},
        .grid = {static_cast<f32>(prep_size.x), static_cast<f32>(prep_size.y), static_cast<f32>(cell),
                 clay_ao ? 1.0f : static_cast<f32>(recipe.paint_radius)},
        .depth = {in.camera.near_plane, in.camera.far_plane, in.camera.orthographic() ? 1.0f : 0.0f, 2.0f / (proj11 * h)},
        .params = {std::clamp(frame.strength, 0.0f, 1.0f), std::clamp(frame.outline, 0.0f, 2.0f),
                   std::clamp(frame.pattern_scale, 0.25f, 4.0f), frame.levels},
        .ink = {frame.ink[0], frame.ink[1], frame.ink[2], 0.0f},
        .paper = {frame.paper[0], frame.paper[1], frame.paper[2], 0.0f},
        .view_dir = {view[2], view[6], view[10], in.time_s},
    };
    const u64 offset = u64{s.ubo_next} * kUboStride;
    s.ubo_next = (s.ubo_next + 1u) % kUboRing;
    if (auto r = device.upload_buffer(s.ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, offset); !r) return r;

    const auto draw = [&](rhi::PipelineHandle pso, rhi::TextureHandle target, UVec2 extent, rhi::TextureHandle prep,
                          const char* name) {
        cmd.begin_render_pass({.color_targets = {target},
                               .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
                               .width = extent.x,
                               .height = extent.y,
                               .debug_name = name});
        cmd.set_pipeline(pso);
        cmd.set_uniform_buffer(0, 0, s.ubo, offset, kUboStride);
        cmd.set_texture(0, 1, source);
        cmd.set_texture(0, 2, in.depth);
        cmd.set_texture(0, 3, in.normal);
        cmd.set_texture(0, 4, in.albedo);
        cmd.set_texture(0, 5, prep);
        cmd.set_texture(0, 6, in.wire_depth.is_valid() ? in.wire_depth : s.black);
        cmd.set_sampler(0, 7, s.linear);
        cmd.draw({.vertex_count = 3});
        cmd.end_render_pass();
    };
    rhi::TextureHandle prep = clay_ao ? in.ao : s.black;
    if (recipe.prep_entry != nullptr) {
        auto pso = s.pipeline(device, "style_prep.slang", recipe.prep_entry, recipe.prep_define, rhi::Format::RGBA8_UNORM);
        if (!pso) return std::unexpected(pso.error());
        if (auto r = s.ensure(device, s.prep, prep_size, rhi::Format::RGBA8_UNORM, true, "style_prep"); !r) return r;
        draw(*pso, s.prep.texture, prep_size, s.black, "style_prep");
        prep = s.prep.texture;
    }
    auto pso = s.pipeline(device, "style.slang", recipe.final_entry, nullptr, format);
    if (!pso) return std::unexpected(pso.error());
    draw(*pso, in.target, size, prep, "style_final");
    return {};
}

void StylePass::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    device.wait_idle();
    for (const auto& p : impl_->pipelines) device.destroy_pipeline(p.pso);
    for (auto s : impl_->shaders) device.destroy_shader(s);
    if (impl_->linear.is_valid()) device.destroy_sampler(impl_->linear);
    for (auto t : {impl_->black, impl_->source.texture, impl_->prep.texture}) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    for (const auto& r : impl_->retired) device.destroy_texture(r.texture);
    if (impl_->ubo.is_valid()) device.destroy_buffer(impl_->ubo);
    impl_.reset();
}

Result<void> register_wireframe_lines(
    RenderGraph& graph,
    std::function<Result<void>(rhi::IRhiDevice&, rhi::IRhiCommandList&, const PbrGbufferTargets&)> draw_gbuffer) {
    struct Channel {
        const char* name;
        const char* format;
    };
    constexpr std::array<Channel, 6> kChannels{{{"wire_albedo", "RGBA8_UNORM"},
                                                {"wire_normal", "RGBA16_FLOAT"},
                                                {"wire_roughness_metallic", "RGBA8_UNORM"},
                                                {"wire_velocity", "RG16_FLOAT"},
                                                {"wire_emissive", "RGBA16_FLOAT"},
                                                {"wire_depth", "D32_FLOAT"}}};
    RdgPassDesc pass{.name = "wireframe_lines", .type = RdgPassType::Graphics};
    for (const Channel& c : kChannels) {
        auto added = graph.add_resource({.name = c.name, .kind = RdgResourceKind::Texture2D, .format = c.format, .render_target = true});
        if (!added && added.error().code != ErrorCode::AlreadyExists) return added;
        pass.writes.emplace_back(c.name);
    }
    return graph.add_pass(pass, [draw = std::move(draw_gbuffer)](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        cmd.set_wireframe_override(true);
        auto r = draw(*ctx.device, cmd,
                      {.albedo = ctx.texture("wire_albedo"),
                       .normal = ctx.texture("wire_normal"),
                       .roughness_metallic = ctx.texture("wire_roughness_metallic"),
                       .velocity = ctx.texture("wire_velocity"),
                       .depth = ctx.texture("wire_depth"),
                       .emissive = ctx.texture("wire_emissive")});
        cmd.set_wireframe_override(false);
        return r;
    });
}

} // namespace yr::render
