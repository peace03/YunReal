// Phase J-1: pipelines and groom upload of render::HairStrands.
#include "hair_strands_gpu.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>

namespace yr::render {

using namespace hair_detail;

namespace {

/// Fibre crossings within the 8 mm the solid depth is pushed back that make a place opaque.
constexpr f32 kSolidFibres = 3.0f;
constexpr f32 kSolidOffset = 0.008f;

[[nodiscard]] Result<std::filesystem::path> shader_dir() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto dir = base / "shaders" / "hair";
            std::error_code ec;
            if (std::filesystem::is_regular_file(dir / "hair_draw.slang", ec)) return dir.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/hair/hair_draw.slang.");
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] u32 pack_unorm4(const std::array<f32, 4>& v) {
    u32 out = 0;
    for (u32 k = 0; k < 4u; ++k) out |= static_cast<u32>(std::clamp(v[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (8u * k);
    return out;
}

template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const std::vector<T>& v) {
    return {reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(T)};
}

} // namespace

Result<rhi::ShaderHandle> HairStrands::Impl::compile(rhi::IRhiDevice& device, const char* file, const char* entry, rhi::ShaderStage stage,
                                                     const char* define) {
    auto dir = shader_dir();
    if (!dir) return std::unexpected(dir.error());
    if (!compiler) {
        auto made = asset::create_slang_compiler();
        if (!made) return std::unexpected(made.error());
        compiler = std::move(*made);
    }
    std::vector<std::string> defines{"YR_REVERSED_Z"};
    if (define != nullptr) defines.emplace_back(define);
    auto c = compiler->compile({.source_path = utf8(*dir / file),
                                .entry_point = entry,
                                .target = asset::ShaderTarget::SpirV,
                                .include_dirs = {utf8(*dir)},
                                .defines = std::move(defines),
                                .debug_info = true});
    if (!c) return std::unexpected(c.error());
    auto s = device.create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                   .debug_name = std::string("hair_") + entry});
    if (s) shaders.push_back(*s);
    return s;
}

Result<void> HairStrands::Impl::create(rhi::IRhiDevice& device) {
    auto u = device.create_buffer({.size_bytes = kUboSlotBytes * kUboSlots, .uniform_buffer = true, .debug_name = "hair_ubo"});
    if (!u) return std::unexpected(u.error());
    ubo = *u;
    struct Entry {
        const char* file;
        const char* name;
        rhi::ShaderStage stage;
        rhi::ShaderHandle shader;
    };
    using S = rhi::ShaderStage;
    std::array<Entry, 11> e{{{"hair_light.slang", "cs_light", S::Compute, {}},
                            {"hair_light.slang", "cs_shade", S::Compute, {}},
                            {"hair_draw.slang", "vs_solid", S::Vertex, {}},
                            {"hair_draw.slang", "fs_solid", S::Fragment, {}},
                            {"hair_draw.slang", "vs_strand", S::Vertex, {}},
                            {"hair_draw.slang", "fs_accum", S::Fragment, {}},
                            {"hair_draw.slang", "vs_fullscreen", S::Vertex, {}},
                            {"hair_draw.slang", "fs_resolve", S::Fragment, {}},
                            {"hair_draw.slang", "fs_surface", S::Fragment, {}},
                            {"hair_draw.slang", "vs_front", S::Vertex, {}},
                            {"hair_draw.slang", "fs_occlusion", S::Fragment, {}}}};
    for (Entry& s : e) {
        auto r = compile(device, s.file, s.name, s.stage);
        if (!r) return std::unexpected(r.error());
        s.shader = *r;
    }

    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    const B cbv{.binding = 0, .kind = K::ConstantBuffer};
    const auto srv = [](u32 b) { return B{.binding = b, .kind = K::StorageBufferSrv}; };
    const auto uav = [](u32 b) { return B{.binding = b, .kind = K::StorageBufferUav}; };
    const auto tex = [](u32 b) { return B{.binding = b, .is_texture = true, .kind = K::TextureSrv}; };
    const auto smp = [](u32 b) { return B{.binding = b, .kind = K::Sampler}; };
    auto light = device.create_compute_pipeline(
        {.compute_shader = e[0].shader, .bindings = {cbv, srv(3), uav(5)}, .debug_name = "hair_light"});
    if (!light) return std::unexpected(light.error());
    light_pipe = *light;
    auto shade = device.create_compute_pipeline(
        {.compute_shader = e[1].shader,
         .bindings = {cbv, srv(1), srv(2), srv(3), srv(4), srv(6), uav(7), tex(9), tex(10), tex(11), smp(12), smp(13)},
         .debug_name = "hair_shade"});
    if (!shade) return std::unexpected(shade.error());
    shade_pipe = *shade;

    const auto graphics = [&](rhi::PipelineHandle& out, rhi::GraphicsPipelineDesc d) -> Result<void> {
        d.cull_back = false;
        d.depth_compare = rhi::CompareOp::GreaterOrEqual;
        auto r = device.create_graphics_pipeline(d);
        if (!r) return std::unexpected(r.error());
        out = *r;
        return {};
    };
    using F = rhi::Format;
    if (auto r = graphics(solid_pipe, {.vertex_shader = e[2].shader, .fragment_shader = e[3].shader,
                                       .bindings = {cbv, srv(1), srv(2)}, .color_formats = {}, .depth_format = F::D32_FLOAT,
                                       .debug_name = "hair_solid"});
        !r) {
        return r;
    }
    if (auto r = graphics(front_pipe, {.vertex_shader = e[9].shader, .fragment_shader = e[3].shader,
                                       .bindings = {cbv, srv(1), srv(2)}, .color_formats = {}, .depth_format = F::D32_FLOAT,
                                       .debug_name = "hair_front"});
        !r) {
        return r;
    }
    const std::vector<u8> rgb = {rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB};
    if (auto r = graphics(occlusion_pipe, {.vertex_shader = e[6].shader, .fragment_shader = e[10].shader,
                                           .bindings = {cbv, srv(3), srv(4), tex(14)}, .color_formats = {F::RGBA16_FLOAT},
                                           .depth_test = false, .depth_write = false, .debug_name = "hair_occlusion",
                                           .blend_enable = true, .color_write_masks = rgb,
                                           .blend_equation = rhi::BlendEquation::Premultiplied});
        !r) {
        return r;
    }
    if (auto r = graphics(accum_pipe, {.vertex_shader = e[4].shader, .fragment_shader = e[5].shader,
                                       .bindings = {cbv, srv(1), srv(2), srv(8), tex(14)},
                                       .color_formats = {F::RGBA16_FLOAT, F::RGBA16_FLOAT}, .depth_format = F::D32_FLOAT,
                                       .depth_write = false, .debug_name = "hair_accum", .blend_enable = true,
                                       .blend_equation = rhi::BlendEquation::Additive});
        !r) {
        return r;
    }
    if (auto r = graphics(resolve_pipe, {.vertex_shader = e[6].shader, .fragment_shader = e[7].shader,
                                         .bindings = {tex(15), tex(16)}, .color_formats = {F::RGBA16_FLOAT},
                                         .depth_test = false, .depth_write = false, .debug_name = "hair_resolve",
                                         .blend_enable = true,
                                         .color_write_masks = rgb,
                                         .blend_equation = rhi::BlendEquation::Premultiplied});
        !r) {
        return r;
    }
    if (auto r = graphics(surface_pipe, {.vertex_shader = e[6].shader, .fragment_shader = e[8].shader,
                                         .bindings = {cbv, tex(16)}, .color_formats = {F::RG16_FLOAT},
                                         .depth_format = F::D32_FLOAT, .debug_name = "hair_surface"});
        !r) {
        return r;
    }
    auto l = device.create_sampler({.debug_name = "hair_linear"});
    if (!l) return std::unexpected(l.error());
    linear = *l;
    auto c = device.create_sampler({.comparison_enable = true, .compare_op = rhi::CompareOp::LessOrEqual, .debug_name = "hair_shadow_cmp"});
    if (!c) return std::unexpected(c.error());
    shadow_cmp = *c;
    auto t = device.create_texture({.format = F::D32_FLOAT, .render_target = true, .debug_name = "hair_no_shadow",
                                    .array_size = CsmCascadeData::kMaxCascades});
    if (!t) return std::unexpected(t.error());
    no_shadow = *t;
    ready = true;
    return {};
}

void HairStrands::Impl::release_groom(rhi::IRhiDevice& device, Groom& g) {
    for (auto* b : {&g.points, &g.strands, &g.density, &g.visibility, &g.light, &g.shade, &g.indices, &g.opacity}) {
        if (b->is_valid()) device.destroy_buffer(*b);
        *b = {};
    }
}

void HairStrands::Impl::release(rhi::IRhiDevice& device) {
    for (auto& [id, g] : grooms) release_groom(device, g);
    grooms.clear();
    if (ubo.is_valid()) device.destroy_buffer(ubo);
    for (const auto s : shaders) device.destroy_shader(s);
    for (const auto p : {light_pipe, shade_pipe, opacity_pipe, fast_shade_pipe}) {
        if (p.is_valid()) device.destroy_compute_pipeline(p);
    }
    for (const auto p : {solid_pipe, front_pipe, occlusion_pipe, accum_pipe, resolve_pipe, surface_pipe}) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    for (const auto s : {linear, shadow_cmp}) {
        if (s.is_valid()) device.destroy_sampler(s);
    }
    for (const auto t : {no_shadow, scatter_lut}) {
        if (t.is_valid()) device.destroy_texture(t);
    }
    *this = {};
}

Result<u32> HairStrands::add_groom(rhi::IRhiDevice& device, const HairStrandsMesh& mesh) {
    const usize count = mesh.strands.size();
    const UVec3 vs = mesh.volume_size;
    const usize voxels = static_cast<usize>(vs.x) * vs.y * vs.z;
    if (mesh.points < 2u || count == 0 || mesh.positions.size() != count * mesh.points || voxels == 0 ||
        mesh.density.size() != voxels || mesh.visibility.size() != voxels) {
        return make_error(ErrorCode::InvalidArgument, "HairStrandsMesh is empty or its arrays do not match.");
    }
    if (!impl_->ready) {
        if (auto r = impl_->create(device); !r) {
            device.wait_idle();
            impl_->release(device);
            return std::unexpected(r.error());
        }
    }
    if (mesh.dual_scattering || mesh.opacity_map || mesh.min_width_px > 0.0f) {
        if (auto r = impl_->create_fast(device); !r) return std::unexpected(r.error());
    }
    Groom g;
    g.info = mesh;
    g.info.positions = {};
    g.info.density = {};
    g.info.visibility = {};
    g.info.strands.clear();
    g.strand_count = static_cast<u32>(count);

    Vec3 lo(1e9f), hi(-1e9f);
    f64 length = 0.0;
    for (usize i = 0; i < mesh.positions.size(); ++i) {
        lo = glm::min(lo, mesh.positions[i]);
        hi = glm::max(hi, mesh.positions[i]);
        if (i % mesh.points != 0) length += static_cast<f64>(glm::length(mesh.positions[i] - mesh.positions[i - 1]));
    }
    g.lo = lo;
    g.step = glm::max(hi - lo, Vec3(1e-4f)) / 2097151.0f;
    g.centre = 0.5f * (lo + hi);
    g.radius = 0.5f * glm::length(hi - lo);
    g.segment_m = static_cast<f32>(length / static_cast<f64>(count * (mesh.points - 1u)));

    // Places where 8 mm of hair hide what is behind, away from the groom's edge (3^3 mean).
    std::vector<u8> solid(voxels, 0);
    const auto at = [&](u32 x, u32 y, u32 z) { return x + static_cast<usize>(vs.x) * (y + static_cast<usize>(vs.y) * z); };
    for (u32 z = 1; z + 1u < vs.z; ++z) {
        for (u32 y = 1; y + 1u < vs.y; ++y) {
            for (u32 x = 1; x + 1u < vs.x; ++x) {
                if (mesh.density[at(x, y, z)] * kSolidOffset < kSolidFibres) continue;
                f32 sum = 0.0f;
                for (u32 k = 0; k < 27u; ++k) {
                    sum += (std::min)(mesh.density[at(x + k % 3u - 1u, y + (k / 3u) % 3u - 1u, z + k / 9u - 1u)], 2.0f * kSolidFibres / kSolidOffset);
                }
                solid[at(x, y, z)] = sum / 27.0f * kSolidOffset > kSolidFibres ? 1u : 0u;
            }
        }
    }
    std::vector<u32> points(mesh.positions.size() * 2u);
    for (usize i = 0; i < mesh.positions.size(); ++i) {
        const Vec3 p = mesh.positions[i];
        const UVec3 q = glm::min(UVec3((p - lo) / g.step + 0.5f), UVec3(0x1FFFFFu));
        const UVec3 v = glm::min(UVec3(glm::max((p - mesh.volume_origin) / mesh.volume_cell_m, Vec3(0.0f))), vs - 1u);
        points[2 * i] = q.x | (q.y << 21u);
        points[2 * i + 1] = (q.y >> 11u) | (q.z << 10u) | (static_cast<u32>(solid[at(v.x, v.y, v.z)]) << 31u);
    }
    std::vector<u32> strands(count), visibility(voxels), indices;
    for (usize i = 0; i < count; ++i) {
        const auto& s = mesh.strands[i];
        const auto root = [](f32 v) { return std::sqrt((std::max)(v, 0.0f)); };
        strands[i] = pack_unorm4({root(s[0]), root(s[1]), root(s[2]), 0.5f * s[3]});
    }
    for (usize i = 0; i < voxels; ++i) {
        const Vec4 v = mesh.visibility[i];
        visibility[i] = pack_unorm4({0.5f + 0.5f * v.x, 0.5f + 0.5f * v.y, 0.5f + 0.5f * v.z, v.w});
    }
    for (u32 k = 0; k + 1u < mesh.points; ++k) {
        for (const u32 i : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(2u * k + i);
    }
    const std::vector<f32> density(mesh.density.begin(), mesh.density.end());

    const auto make = [&](rhi::BufferHandle& out, u64 size, std::span<const u8> data, bool index, const char* name) -> Result<void> {
        auto b = device.create_buffer({.size_bytes = size, .index_buffer = index, .storage_buffer = !index, .debug_name = name});
        if (!b) return std::unexpected(b.error());
        out = *b;
        g.bytes += size;
        return data.empty() ? Result<void>{} : device.upload_buffer(out, data);
    };
    const auto fill = [&]() -> Result<void> {
        if (auto r = make(g.points, points.size() * 4u, bytes_of(points), false, "hair_points"); !r) return r;
        if (auto r = make(g.strands, strands.size() * 4u, bytes_of(strands), false, "hair_strand_info"); !r) return r;
        if (auto r = make(g.density, density.size() * 4u, bytes_of(density), false, "hair_density"); !r) return r;
        if (auto r = make(g.visibility, visibility.size() * 4u, bytes_of(visibility), false, "hair_visibility"); !r) return r;
        if (auto r = make(g.light, voxels * 4u, {}, false, "hair_voxel_light"); !r) return r;
        if (auto r = make(g.shade, strands.size() * (mesh.points / 2u + 1u) * 4u, {}, false, "hair_shade"); !r) return r;
        if (mesh.opacity_map) {
            if (auto r = make(g.opacity, u64{kOpacitySize} * kOpacitySize * kMaxLights * 8u, {}, false, "hair_opacity"); !r) return r;
        }
        return make(g.indices, indices.size() * 4u, bytes_of(indices), true, "hair_indices");
    };
    if (auto r = fill(); !r) {
        impl_->release_groom(device, g);
        return std::unexpected(r.error());
    }
    const u32 id = impl_->next_id++;
    impl_->grooms.emplace(id, std::move(g));
    return id;
}

} // namespace yr::render
