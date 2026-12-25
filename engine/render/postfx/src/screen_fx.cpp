// Phase I-4 screen effects pass (see screen_fx.hpp).
#include "yunreal/render/screen_fx.hpp"

#include "postfx_internal.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::render {

namespace {

struct RingGpu {
    std::array<f32, 4> a{};
    std::array<f32, 4> b{};
};

struct alignas(16) ConstantsGpu {
    std::array<f32, 4> resolution{};
    std::array<u32, 4> flags{};
    std::array<f32, 4> reveal0{};
    std::array<f32, 4> reveal1{};
    std::array<f32, 4> reveal2{};
    std::array<f32, 4> cover_color{};
    std::array<f32, 4> edge_color{};
    std::array<f32, 4> distort0{};
    std::array<f32, 4> distort_rect{};
    std::array<f32, 4> distort1{};
    std::array<f32, 4> tint{};
    std::array<f32, 4> lens{};
    std::array<f32, 4> backdrop0{};
    std::array<f32, 4> backdrop_rect{};
    std::array<f32, 4> color_a{};
    std::array<f32, 4> color_b{};
    std::array<f32, 4> camera{};
    std::array<RingGpu, kScreenFxMaxRings> rings{};
};
static_assert(sizeof(ConstantsGpu) == 17u * 16u + kScreenFxMaxRings * 32u);

constexpr u64 kUboStride = 768;
static_assert(sizeof(ConstantsGpu) <= kUboStride);
constexpr u32 kUboRing = 16; // two passes per frame, reused after 8 frames (> frames in flight)

enum Flag : u32 { kReveal = 1, kDistort = 2, kBackdrop = 4, kUiLayer = 8, kPlume = 16, kReversedZ = 32 };

[[nodiscard]] std::array<f32, 4> vec4(const std::array<f32, 3>& c, f32 w = 0.0f) { return {c[0], c[1], c[2], w}; }

[[nodiscard]] ConstantsGpu pack(const ScreenFxFrame& f, const ScreenFxInputs& in, UVec2 size, bool reversed_z, bool snapshot) {
    const auto& r = f.reveal;
    const auto& d = f.distortion;
    const auto& b = f.backdrop;
    const f32 angle = r.angle_deg * std::numbers::pi_v<f32> / 180.0f;
    ConstantsGpu c;
    const f32 w = static_cast<f32>(size.x);
    const f32 h = static_cast<f32>(size.y);
    c.resolution = {w, h, 1.0f / w, 1.0f / h};
    const u32 rings = (std::min)(f.ring_count, kScreenFxMaxRings);
    u32 cover = r.cover;
    if (cover == 1u && !snapshot) cover = 0u; // nothing frozen yet: the plain colour
    if (cover == 3u && (!in.depth.is_valid() || !in.normal.is_valid())) cover = 0u;
    c.flags = {(r.enabled ? kReveal : 0u) | (d.enabled ? kDistort : 0u) | (b.enabled ? kBackdrop : 0u) |
                   (in.under.is_valid() ? kUiLayer : 0u) | (b.plume ? kPlume : 0u) | (reversed_z ? kReversedZ : 0u),
               rings, cover, r.seed};
    c.reveal0 = {r.threshold, r.band, static_cast<f32>(r.mask), r.invert ? 1.0f : 0.0f};
    c.reveal1 = {1.0f / (std::max)(r.noise_scale, 1e-3f), r.noise_amount, r.edge_intensity, d.time};
    c.reveal2 = {std::cos(angle), std::sin(angle), r.center[0], r.center[1]};
    c.cover_color = vec4(r.cover_color);
    c.edge_color = vec4(r.edge_color);
    c.distort0 = {static_cast<f32>(d.kind), d.strength, d.scale, d.dispersion};
    c.distort_rect = d.rect;
    c.distort1 = {d.softness, d.time, d.tint_amount, 0.0f};
    c.tint = vec4(d.tint);
    c.lens = {f.lens_center[0], f.lens_center[1], f.charge, f.lens};
    c.backdrop0 = {b.opacity, b.tiling, b.softness, b.frame};
    c.backdrop_rect = b.rect;
    c.color_a = vec4(b.color_a);
    c.color_b = vec4(b.color_b);
    c.camera = {f.near_plane, f.far_plane, 0.0f, 0.0f};
    for (u32 i = 0; i < rings; ++i) {
        const ScreenFxRing& s = f.rings[i];
        c.rings[i] = {.a = {s.center[0], s.center[1], s.radius, s.width}, .b = {s.strength, s.dispersion, s.glow, 0.0f}};
    }
    return c;
}

} // namespace

struct ScreenFxPass::Impl {
    struct FormatPipeline {
        rhi::Format format = rhi::Format::Unknown;
        rhi::PipelineHandle pso{};
    };
    /// One full-size copy, recreated when the source changes size or format.
    struct Copy {
        rhi::TextureHandle texture{};
        UVec2 size{0, 0};
        rhi::Format format = rhi::Format::Unknown;
    };
    struct Retired {
        rhi::TextureHandle texture;
        u64 ready_epoch = 0;
    };
    std::optional<Error> error;
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    std::vector<FormatPipeline> pipelines;
    rhi::SamplerHandle clamp{};
    rhi::SamplerHandle repeat{};
    rhi::BufferHandle ubo{};
    u32 ubo_next = 0;
    rhi::TextureHandle black{};
    rhi::TextureHandle no_fluid{};
    Copy source, under, snapshot;
    std::vector<Retired> retired;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device);
    [[nodiscard]] Result<rhi::PipelineHandle> pipeline(rhi::IRhiDevice& device, rhi::Format format);
    [[nodiscard]] Result<void> copy(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, Copy& dst, rhi::TextureHandle src,
                                    const char* name);
    void retire(rhi::IRhiDevice& device, Copy& c) {
        if (c.texture.is_valid()) retired.push_back({c.texture, device.completed_submission_count() + 3u});
        c = {};
    }
    void collect(rhi::IRhiDevice& device) {
        const u64 completed = device.completed_submission_count();
        std::erase_if(retired, [&](const Retired& r) {
            if (completed < r.ready_epoch) return false;
            device.destroy_texture(r.texture);
            return true;
        });
    }
};

Result<void> ScreenFxPass::Impl::initialize(rhi::IRhiDevice& device) {
    if (error) return std::unexpected(*error);
    if (ubo.is_valid()) return {};
    const auto fail = [&](const Error& e) -> Result<void> {
        error = e;
        return std::unexpected(e);
    };
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return fail(compiler.error());
    const std::string path = postfx_detail::find_shader_path("shaders/postfx/screen_fx.slang");
    if (path.empty()) return fail({ErrorCode::NotFound, "shaders/postfx/screen_fx.slang not found."});
    const auto compile = [&](const char* entry, rhi::ShaderStage stage) -> Result<rhi::ShaderHandle> {
        asset::ShaderCompileDesc source{.source_path = path, .entry_point = entry, .target = asset::ShaderTarget::SpirV};
        auto spirv = (*compiler)->compile(source);
        if (!spirv) return std::unexpected(spirv.error());
        return device.create_shader({.stage = stage, .spirv = std::move(spirv->bytecode), .entry_point = "main",
                                     .debug_name = std::string("screen_fx_") + entry,
                                     .orthographic = asset::shader_variant(std::move(source), std::move(spirv->dependencies),
                                                                           "YR_ORTHOGRAPHIC")});
    };
    auto v = compile("vs_main", rhi::ShaderStage::Vertex);
    if (!v) return fail(v.error());
    vs = *v;
    auto f = compile("fs_main", rhi::ShaderStage::Fragment);
    if (!f) return fail(f.error());
    fs = *f;
    auto s = device.create_sampler({.debug_name = "screen_fx_clamp"});
    if (!s) return fail(s.error());
    clamp = *s;
    s = device.create_sampler({.address_u = rhi::AddressMode::Repeat, .address_v = rhi::AddressMode::Repeat,
                               .debug_name = "screen_fx_repeat"});
    if (!s) return fail(s.error());
    repeat = *s;
    constexpr std::array<u8, 4> kZero{0, 0, 0, 0};
    constexpr std::array<u8, 4> kStill{0, 0, 128, 128};
    auto t = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM, .debug_name = "screen_fx_black"});
    if (!t) return fail(t.error());
    black = *t;
    if (auto r = device.upload_texture(black, kZero, 0); !r) return fail(r.error());
    t = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM,
                               .debug_name = "screen_fx_no_fluid", .array_size = 2});
    if (!t) return fail(t.error());
    no_fluid = *t;
    for (u32 i = 0; i < 2u; ++i) {
        if (auto r = device.upload_texture_slice(no_fluid, kStill, 0, i); !r) return fail(r.error());
    }
    auto b = device.create_buffer({.size_bytes = kUboStride * kUboRing, .uniform_buffer = true, .debug_name = "screen_fx_ubo"});
    if (!b) return fail(b.error());
    ubo = *b;
    return {};
}

Result<rhi::PipelineHandle> ScreenFxPass::Impl::pipeline(rhi::IRhiDevice& device, rhi::Format format) {
    if (auto it = std::ranges::find(pipelines, format, &FormatPipeline::format); it != pipelines.end()) return it->pso;
    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                                                      {.binding = 7, .kind = K::Sampler},
                                                      {.binding = 8, .kind = K::Sampler}};
    for (u32 i = 1; i <= 6u; ++i) bindings.push_back({.binding = i, .is_texture = true, .kind = K::TextureSrv});
    auto p = device.create_graphics_pipeline({
        .vertex_shader = vs,
        .fragment_shader = fs,
        .bindings = std::move(bindings),
        .color_formats = {format},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "screen_fx_pso",
    });
    if (!p) return std::unexpected(p.error());
    pipelines.push_back({format, *p});
    return *p;
}

Result<void> ScreenFxPass::Impl::copy(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, Copy& dst, rhi::TextureHandle src,
                                      const char* name) {
    const UVec2 size = device.texture_extent(src);
    const rhi::Format format = device.texture_format(src);
    if (size.x == 0u || size.y == 0u || format == rhi::Format::Unknown) {
        return make_error(ErrorCode::InvalidArgument, "Screen effects need a valid colour target.");
    }
    if (dst.texture.is_valid() && (dst.size.x != size.x || dst.size.y != size.y || dst.format != format)) retire(device, dst);
    if (!dst.texture.is_valid()) {
        auto t = device.create_texture({.width = size.x, .height = size.y, .format = format, .debug_name = name});
        if (!t) return std::unexpected(t.error());
        dst = {.texture = *t, .size = size, .format = format};
    }
    cmd.copy_texture(dst.texture, src);
    return {};
}

ScreenFxPass::ScreenFxPass() = default;
ScreenFxPass::~ScreenFxPass() = default;
ScreenFxPass::ScreenFxPass(ScreenFxPass&&) noexcept = default;
ScreenFxPass& ScreenFxPass::operator=(ScreenFxPass&&) noexcept = default;

bool ScreenFxPass::initialized() const noexcept { return impl_ != nullptr; }
bool ScreenFxPass::has_snapshot() const noexcept { return impl_ && impl_->snapshot.texture.is_valid(); }

Result<void> ScreenFxPass::record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const ScreenFxFrame& frame,
                                  const ScreenFxInputs& inputs, bool reversed_z, const char* name) {
    if (!frame.active()) return {};
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (auto r = impl_->initialize(device); !r) return r;
    impl_->collect(device);
    if (auto r = impl_->copy(device, cmd, impl_->source, inputs.target, "screen_fx_source"); !r) return r;
    auto pso = impl_->pipeline(device, impl_->source.format);
    if (!pso) return std::unexpected(pso.error());
    const UVec2 size = impl_->source.size;
    const ConstantsGpu c = pack(frame, inputs, size, reversed_z, has_snapshot());
    const u64 offset = u64{impl_->ubo_next} * kUboStride;
    impl_->ubo_next = (impl_->ubo_next + 1u) % kUboRing;
    if (auto r = device.upload_buffer(impl_->ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, offset); !r) return r;
    cmd.begin_render_pass({.color_targets = {inputs.target},
                           .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
                           .width = size.x,
                           .height = size.y,
                           .debug_name = name});
    cmd.set_pipeline(*pso);
    cmd.set_uniform_buffer(0, 0, impl_->ubo, offset, kUboStride);
    const auto or_black = [&](rhi::TextureHandle t) { return t.is_valid() ? t : impl_->black; };
    cmd.set_texture(0, 1, impl_->source.texture);
    cmd.set_texture(0, 2, or_black(inputs.under));
    cmd.set_texture(0, 3, or_black(impl_->snapshot.texture));
    const bool scan = c.flags[2] == 3u;
    cmd.set_texture(0, 4, scan ? inputs.depth : impl_->black);
    cmd.set_texture(0, 5, scan ? inputs.normal : impl_->black);
    cmd.set_texture(0, 6, inputs.fluid.is_valid() ? inputs.fluid : impl_->no_fluid);
    cmd.set_sampler(0, 7, impl_->clamp);
    cmd.set_sampler(0, 8, impl_->repeat);
    cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
    return {};
}

Result<void> ScreenFxPass::capture_snapshot(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, rhi::TextureHandle source) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->collect(device);
    return impl_->copy(device, cmd, impl_->snapshot, source, "screen_fx_snapshot");
}

void ScreenFxPass::drop_snapshot(rhi::IRhiDevice& device) {
    if (impl_) impl_->retire(device, impl_->snapshot);
}

Result<rhi::TextureHandle> ScreenFxPass::copy_under(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                    rhi::TextureHandle source) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->collect(device);
    if (auto r = impl_->copy(device, cmd, impl_->under, source, "screen_fx_under"); !r) return std::unexpected(r.error());
    return impl_->under.texture;
}

void ScreenFxPass::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    device.wait_idle();
    for (const auto& p : impl_->pipelines) device.destroy_pipeline(p.pso);
    for (auto s : {impl_->vs, impl_->fs}) {
        if (s.is_valid()) device.destroy_shader(s);
    }
    for (auto s : {impl_->clamp, impl_->repeat}) {
        if (s.is_valid()) device.destroy_sampler(s);
    }
    for (auto t : {impl_->black, impl_->no_fluid, impl_->source.texture, impl_->under.texture, impl_->snapshot.texture}) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    for (const auto& r : impl_->retired) device.destroy_texture(r.texture);
    if (impl_->ubo.is_valid()) device.destroy_buffer(impl_->ubo);
    impl_.reset();
}

} // namespace yr::render
