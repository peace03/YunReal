#include "vfx_review_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"
#include "yunreal/render/vfx_flipbook.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <system_error>

namespace yr::render::vfx_detail {

namespace {

[[nodiscard]] std::array<f32, 4> normalized(const std::array<f32, 3>& v, f32 w) {
    const f32 len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return {v[0] / len, v[1] / len, v[2] / len, w}; // recipes reject zero vectors
}

[[nodiscard]] u32 shape_index(const std::string& shape) {
    if (shape == "sphere") return 1u;
    if (shape == "disc") return 2u;
    if (shape == "ring") return 3u;
    return 0u;
}

template <usize N>
[[nodiscard]] u32 index_of(const std::array<std::string_view, N>& names, const std::string& name) {
    for (u32 i = 0; i < N; ++i) {
        if (names[i] == name) return i;
    }
    return 0u; // the recipe was validated: unreachable
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

} // namespace

Result<std::filesystem::path> resolve_shader_dir(const std::string& override_dir) {
    std::error_code ec;
    if (!override_dir.empty()) {
        const std::filesystem::path dir = std::filesystem::path(std::u8string_view(
            reinterpret_cast<const char8_t*>(override_dir.data()), override_dir.size()));
        if (std::filesystem::is_regular_file(dir / "vfx_review.slang", ec)) return dir;
        return make_error(ErrorCode::NotFound, "vfx_review.slang not found in shader_dir.", override_dir);
    }
    const auto search = [&](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "vfx";
            if (std::filesystem::is_regular_file(candidate / "vfx_review.slang", ec)) return candidate.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/vfx/vfx_review.slang.");
}

PackedLayers pack_layers(std::span<const VfxEffectPlacement> effects) {
    PackedLayers out;
    u32 index = 0;
    for (usize e = 0; e < effects.size(); ++e) {
        const auto& o = effects[e].offset;
        for (const VfxLayerDesc& l : effects[e].recipe.layers) {
            const bool ribbon = l.renderer == "ribbon";
            const u32 points = ribbon ? l.ribbon_points : 1u;
            const u32 vertices = l.count * 6u * (ribbon ? points - 1u : 1u);
            const auto& f = l.forces;
            LayerGpu g;
            g.slots = {out.total_slots, l.count, ribbon ? 1u : 0u, points};
            g.draw = {out.history_points, out.total_vertices, vertices, l.blend == "additive" ? 1u : 0u};
            g.emit_pos = {l.emitter.position[0] + o[0], l.emitter.position[1] + o[1], l.emitter.position[2] + o[2], l.emitter.radius};
            g.emit_dir = normalized(l.emitter.direction, l.emitter.spread);
            g.speed_life = {l.emitter.speed[0], l.emitter.speed[1], l.lifetime_sec, l.lifetime_jitter};
            g.gravity_drag = {f.gravity[0], f.gravity[1], f.gravity[2], f.drag};
            g.vortex_origin = {f.vortex.origin[0] + o[0], f.vortex.origin[1] + o[1], f.vortex.origin[2] + o[2], f.vortex.tangential};
            g.vortex_axis = normalized(f.vortex.axis, f.vortex.radial);
            g.vortex_misc = {f.vortex.lift, f.vortex.core_radius, f.noise.strength, f.noise.frequency};
            g.size_misc = {l.size[0], l.size[1], l.intensity, l.fade_in};
            g.color_start = l.color_start;
            g.color_end = l.color_end;
            g.misc = {shape_index(l.emitter.shape), index++, static_cast<u32>(e), l.emission == "burst" ? 1u : 0u};
            g.shading = {l.lit, l.soft, l.emissive, static_cast<f32>(l.bands)};
            g.sprite = {l.stretch, l.aspect, f.ground.height + o[1], f.ground.bounce};
            g.modes = {l.orient == "velocity" ? 1u : 0u, index_of(kVfxMaskNames, l.mask),
                       f.ground.response == "die" ? 1u : f.ground.response == "bounce" ? 2u : 0u, std::bit_cast<u32>(f.ground.friction)};
            if (!l.flipbook.source.empty() && !ribbon) {
                // Every source has a fixed band of the stacked atlas (see flipbook_atlas_sources).
                const u32 source = index_of(kVfxFlipbookSources, l.flipbook.source);
                const f32 scale = 1.0f / static_cast<f32>(kVfxFlipbookSources.size());
                const u32 flags = kFlipbookEnabled | (l.flipbook.motion_vectors ? kFlipbookMotionVectors : 0u) |
                                  (l.flipbook.random_start ? kFlipbookRandomStart : 0u) | (source << 8u);
                g.flipbook = {flags, std::bit_cast<u32>(l.flipbook.fps), std::bit_cast<u32>(scale * static_cast<f32>(source)),
                              std::bit_cast<u32>(scale)};
                out.flipbook_sources |= 1u << source;
                out.flipbook_resolution = (std::max)(out.flipbook_resolution, l.flipbook.resolution);
            }
            out.layers.push_back(g);
            out.total_slots += l.count;
            out.total_vertices += vertices;
            if (ribbon) out.history_points += l.count * points;
        }
    }
    return out;
}

void Pipelines::release(rhi::IRhiDevice& device) {
    for (auto* p : {&reset, &simulate, &background, &prefilter, &blur_h, &blur_v, &tonemap, &scene}) {
        if (p->is_valid()) device.destroy_compute_pipeline(*p);
        *p = {};
    }
    for (auto* p : {&draw, &overdraw, &draw_p2}) {
        if (p->is_valid()) device.destroy_pipeline(*p);
        *p = {};
    }
    for (auto s : shaders) {
        if (s.is_valid()) device.destroy_shader(s);
    }
    shaders.clear();
}

Result<Pipelines> create_pipelines(rhi::IRhiDevice& device, const std::string& shader_dir, bool quality_floor) {
    auto dir = resolve_shader_dir(shader_dir);
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());

    Pipelines p;
    const auto fail = [&](const Error& e) -> std::unexpected<Error> {
        p.release(device);
        return std::unexpected(e);
    };
    const auto compile = [&](std::string_view entry, rhi::ShaderStage stage) -> Result<rhi::ShaderHandle> {
        auto c = (*compiler)->compile({
            .source_path = utf8(*dir / "vfx_review.slang"),
            .entry_point = std::string(entry),
            .target = asset::ShaderTarget::SpirV,
            .include_dirs = {utf8(*dir)},
            .debug_info = true,
        });
        if (!c) return std::unexpected(c.error());
        auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                       .debug_name = std::string(entry)});
        if (!s) return std::unexpected(s.error());
        p.shaders.push_back(*s);
        return *s;
    };

    using rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    const B cbv{.binding = 0, .kind = BindingKind::ConstantBuffer};
    const B layers{.binding = 1, .kind = BindingKind::StorageBufferSrv};
    const B state_rw{.binding = 2, .kind = BindingKind::StorageBufferUav};
    const B state_ro{.binding = 3, .kind = BindingKind::StorageBufferSrv};
    const B history_rw{.binding = 4, .kind = BindingKind::StorageBufferUav};
    const B history_ro{.binding = 5, .kind = BindingKind::StorageBufferSrv};
    const B hdr_out{.binding = 6, .is_texture = true, .kind = BindingKind::TextureUav};
    const B src{.binding = 7, .is_texture = true, .kind = BindingKind::TextureSrv};
    const B bloom{.binding = 8, .is_texture = true, .kind = BindingKind::TextureSrv};
    const B ldr_out{.binding = 9, .is_texture = true, .kind = BindingKind::TextureUav};
    const B depth_out{.binding = 10, .is_texture = true, .kind = BindingKind::TextureUav};
    const B depth_in{.binding = 11, .is_texture = true, .kind = BindingKind::TextureSrv};
    const B order{.binding = 12, .kind = BindingKind::StorageBufferSrv};

    struct ComputeSpec {
        rhi::ComputePipelineHandle* out;
        std::string_view entry;
        std::vector<B> bindings;
    };
    const std::array<ComputeSpec, 7> computes{{
        {&p.reset, "cs_reset", {cbv, layers, state_rw}},
        {&p.simulate, "cs_simulate", {cbv, layers, state_rw, history_rw}},
        {&p.background, "cs_background", {cbv, hdr_out}},
        {&p.prefilter, "cs_bloom_prefilter", {cbv, src, hdr_out}},
        {&p.blur_h, "cs_bloom_blur_h", {cbv, src, hdr_out}},
        {&p.blur_v, "cs_bloom_blur_v", {cbv, src, hdr_out}},
        {&p.tonemap, "cs_tonemap", {cbv, src, bloom, ldr_out}},
    }};
    for (const auto& c : computes) {
        auto cs = compile(c.entry, rhi::ShaderStage::Compute);
        if (!cs) return fail(cs.error());
        auto pso = device.create_compute_pipeline(
            {.compute_shader = *cs, .bindings = c.bindings, .debug_name = std::string(c.entry)});
        if (!pso) return fail(pso.error());
        *c.out = *pso;
    }

    auto vs = compile("vs_draw", rhi::ShaderStage::Vertex);
    if (!vs) return fail(vs.error());
    auto fs = compile("fs_draw", rhi::ShaderStage::Fragment);
    if (!fs) return fail(fs.error());
    auto fs_od = compile("fs_overdraw", rhi::ShaderStage::Fragment);
    if (!fs_od) return fail(fs_od.error());
    const auto graphics = [&](rhi::ShaderHandle frag, rhi::Format format, const char* name,
                              std::vector<B> extra = {}, std::optional<rhi::ShaderHandle> vert = std::nullopt) {
        std::vector<B> bindings{cbv, layers, state_ro, history_ro};
        bindings.insert(bindings.end(), extra.begin(), extra.end());
        return device.create_graphics_pipeline({.vertex_shader = vert.value_or(*vs),
                                                .fragment_shader = frag,
                                                .bindings = std::move(bindings),
                                                .color_formats = {format},
                                                .depth_format = rhi::Format::Unknown,
                                                .depth_test = false,
                                                .depth_write = false,
                                                .cull_back = false,
                                                .debug_name = name,
                                                .blend_enable = true});
    };
    auto draw = graphics(*fs, rhi::Format::RGBA16_FLOAT, "vfx_draw_pso");
    if (!draw) return fail(draw.error());
    p.draw = *draw;
    auto overdraw = graphics(*fs_od, rhi::Format::RGBA32_FLOAT, "vfx_overdraw_pso");
    if (!overdraw) return fail(overdraw.error());
    p.overdraw = *overdraw;
    if (!quality_floor) return p;

    auto scene = compile("cs_scene", rhi::ShaderStage::Compute);
    if (!scene) return fail(scene.error());
    auto scene_pso = device.create_compute_pipeline({.compute_shader = *scene, .bindings = {cbv, hdr_out, depth_out}, .debug_name = "cs_scene"});
    if (!scene_pso) return fail(scene_pso.error());
    p.scene = *scene_pso;
    auto fs_p2 = compile("fs_draw_p2", rhi::ShaderStage::Fragment);
    if (!fs_p2) return fail(fs_p2.error());
    auto vs_p2 = compile("vs_draw_p2", rhi::ShaderStage::Vertex);
    if (!vs_p2) return fail(vs_p2.error());
    auto draw_p2 = graphics(*fs_p2, rhi::Format::RGBA16_FLOAT, "vfx_draw_p2_pso", {depth_in, order}, *vs_p2);
    if (!draw_p2) return fail(draw_p2.error());
    p.draw_p2 = *draw_p2;
    return p;
}

} // namespace yr::render::vfx_detail
