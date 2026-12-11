#include "yunreal/render/skinned_mesh_renderer.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

namespace yr::render {

namespace {

constexpr u64 kUboBytes = 256; // NVRHI: CBV size must be a multiple of 256
constexpr u32 kMaxSkinJoints = 1024;

struct ConstantsGpu {
    Mat4 view_proj{1.0f};
    std::array<f32, 4> light_dir{0.35f, 0.85f, 0.4f, 0.0f};
    std::array<f32, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<u32, 4> counts{0, 0, 0, 0};
};
static_assert(sizeof(ConstantsGpu) <= kUboBytes);

struct RestVertexGpu {
    std::array<f32, 4> position;
    std::array<f32, 4> normal;
    std::array<u32, 4> joints;
    std::array<f32, 4> weights;
};
static_assert(sizeof(RestVertexGpu) == 64);

template <class T>
[[nodiscard]] std::span<const u8> as_bytes(std::span<const T> v) {
    return {reinterpret_cast<const u8*>(v.data()), v.size_bytes()};
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> resolve_shader(const std::string& override_dir) {
    std::error_code ec;
    if (!override_dir.empty()) {
        const auto dir = std::filesystem::path(
            std::u8string_view(reinterpret_cast<const char8_t*>(override_dir.data()), override_dir.size()));
        if (std::filesystem::is_regular_file(dir / "skinning.slang", ec)) return dir / "skinning.slang";
        return make_error(ErrorCode::NotFound, "skinning.slang not found in shader_dir.", override_dir);
    }
    const auto search = [&](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            const auto candidate = base / "shaders" / "skin" / "skinning.slang";
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/skin/skinning.slang.");
}

[[nodiscard]] u32 div_ceil(u32 a, u32 b) { return (a + b - 1u) / b; }

} // namespace

struct SkinnedMeshRenderer::Impl {
    rhi::IRhiDevice* device = nullptr;
    SkinnedRenderDesc desc;
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 joint_count = 0;
    bool skinned = false;
    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle skin_pso;
    rhi::PipelineHandle draw_pso, ground_pso;
    rhi::BufferHandle ubo, rest, palette, skinned_buf, staging, index_buf;
    rhi::TextureHandle color, depth;
    ConstantsGpu constants;

    void release() {
        if (!device) return;
        device->wait_idle();
        if (skin_pso.is_valid()) device->destroy_compute_pipeline(skin_pso);
        for (auto* p : {&draw_pso, &ground_pso}) {
            if (p->is_valid()) device->destroy_pipeline(*p);
            *p = {};
        }
        for (auto s : shaders) device->destroy_shader(s);
        shaders.clear();
        for (auto* b : {&ubo, &rest, &palette, &skinned_buf, &staging, &index_buf}) {
            if (b->is_valid()) device->destroy_buffer(*b);
            *b = {};
        }
        for (auto* t : {&color, &depth}) {
            if (t->is_valid()) device->destroy_texture(*t);
            *t = {};
        }
        skin_pso = {};
        skinned = false;
    }

    template <class F>
    Result<void> submit(F&& record) {
        auto cmd = device->create_command_list();
        if (!cmd) return std::unexpected(cmd.error());
        (*cmd)->begin();
        record(**cmd);
        (*cmd)->end();
        return device->submit(**cmd);
    }

    Result<void> make_buffer(rhi::BufferHandle& out, const rhi::BufferDesc& d) {
        auto r = device->create_buffer(d);
        if (!r) return std::unexpected(r.error());
        out = *r;
        return {};
    }

    Result<void> create_pipelines() {
        auto path = resolve_shader(desc.shader_dir);
        if (!path) return std::unexpected(path.error());
        auto compiler = asset::create_slang_compiler();
        if (!compiler) return std::unexpected(compiler.error());
        const auto compile = [&](const char* entry, rhi::ShaderStage stage) -> Result<rhi::ShaderHandle> {
            auto c = (*compiler)->compile({.source_path = utf8(*path), .entry_point = entry,
                                           .include_dirs = {utf8(path->parent_path())}});
            if (!c) return std::unexpected(c.error());
            auto s = device->create_shader({.stage = stage, .spirv = std::move(c->bytecode), .entry_point = "main",
                                            .debug_name = entry});
            if (!s) return std::unexpected(s.error());
            shaders.push_back(*s);
            return *s;
        };
        using rhi::BindingKind;
        using B = rhi::ResourceBindingDesc;
        const B cbv{.binding = 0, .kind = BindingKind::ConstantBuffer};
        auto cs = compile("cs_skin", rhi::ShaderStage::Compute);
        if (!cs) return std::unexpected(cs.error());
        auto pso = device->create_compute_pipeline(
            {.compute_shader = *cs,
             .bindings = {cbv, {.binding = 1, .kind = BindingKind::StorageBufferSrv},
                          {.binding = 2, .kind = BindingKind::StorageBufferSrv},
                          {.binding = 3, .kind = BindingKind::StorageBufferUav}},
             .debug_name = "skin_lbs"});
        if (!pso) return std::unexpected(pso.error());
        skin_pso = *pso;
        const auto graphics = [&](const char* vs_entry, const char* fs_entry, std::vector<B> bindings,
                                  rhi::PipelineHandle& out) -> Result<void> {
            auto vs = compile(vs_entry, rhi::ShaderStage::Vertex);
            if (!vs) return std::unexpected(vs.error());
            auto fs = compile(fs_entry, rhi::ShaderStage::Fragment);
            if (!fs) return std::unexpected(fs.error());
            auto g = device->create_graphics_pipeline({.vertex_shader = *vs,
                                                       .fragment_shader = *fs,
                                                       .bindings = std::move(bindings),
                                                       .color_formats = {rhi::Format::RGBA8_UNORM},
                                                       .depth_format = rhi::Format::D32_FLOAT,
                                                       .depth_test = true,
                                                       .depth_write = true,
                                                       .cull_back = false,
                                                       .debug_name = std::string(vs_entry) + "_pso"});
            if (!g) return std::unexpected(g.error());
            out = *g;
            return {};
        };
        if (auto r = graphics("vs_draw", "fs_draw", {cbv, {.binding = 4, .kind = BindingKind::StorageBufferSrv}}, draw_pso); !r) {
            return r;
        }
        return graphics("vs_ground", "fs_ground", {cbv}, ground_pso);
    }

    Result<void> upload(const SkinnedMeshGpuData& mesh, const std::vector<Vec4>& weights) {
        std::vector<RestVertexGpu> rest_cpu(vertex_count);
        for (u32 i = 0; i < vertex_count; ++i) {
            const Vec3& p = mesh.positions[i];
            const Vec3& n = mesh.normals[i];
            const Vec4& w = weights[i];
            rest_cpu[i] = {{p.x, p.y, p.z, 1.0f}, {n.x, n.y, n.z, 0.0f}, mesh.joints[i], {w.x, w.y, w.z, w.w}};
        }
        const u64 skinned_bytes = u64{vertex_count} * 32u;
        for (auto r : {make_buffer(ubo, {.size_bytes = kUboBytes, .uniform_buffer = true, .debug_name = "skin_ubo"}),
                       make_buffer(rest, {.size_bytes = rest_cpu.size() * sizeof(RestVertexGpu), .storage_buffer = true,
                                          .debug_name = "skin_rest"}),
                       make_buffer(palette, {.size_bytes = u64{joint_count} * sizeof(Mat4), .storage_buffer = true,
                                             .debug_name = "skin_palette"}),
                       make_buffer(skinned_buf, {.size_bytes = skinned_bytes, .storage_buffer = true,
                                                 .debug_name = "skin_out"}),
                       make_buffer(staging, {.size_bytes = skinned_bytes, .cpu_readable = true,
                                             .debug_name = "skin_staging"}),
                       make_buffer(index_buf, {.size_bytes = mesh.indices.size() * sizeof(u32), .index_buffer = true,
                                               .debug_name = "skin_indices"})}) {
            if (!r) return r;
        }
        if (auto r = device->upload_buffer(rest, as_bytes(std::span<const RestVertexGpu>(rest_cpu))); !r) return r;
        if (auto r = device->upload_buffer(index_buf, as_bytes(std::span<const u32>(mesh.indices))); !r) return r;
        auto c = device->create_texture({.width = desc.width, .height = desc.height, .format = rhi::Format::RGBA8_UNORM,
                                         .render_target = true, .debug_name = "skin_color"});
        if (!c) return std::unexpected(c.error());
        color = *c;
        auto d = device->create_texture({.width = desc.width, .height = desc.height, .format = rhi::Format::D32_FLOAT,
                                         .render_target = true, .debug_name = "skin_depth"});
        if (!d) return std::unexpected(d.error());
        depth = *d;
        return {};
    }
};

SkinnedMeshRenderer::SkinnedMeshRenderer() : impl_(std::make_unique<Impl>()) {}
SkinnedMeshRenderer::~SkinnedMeshRenderer() {
    if (impl_) impl_->release();
}
SkinnedMeshRenderer::SkinnedMeshRenderer(SkinnedMeshRenderer&&) noexcept = default;
SkinnedMeshRenderer& SkinnedMeshRenderer::operator=(SkinnedMeshRenderer&&) noexcept = default;

Result<std::vector<Vec4>> normalize_skin_weights(std::span<const Vec4> weights) {
    std::vector<Vec4> out;
    out.reserve(weights.size());
    for (usize i = 0; i < weights.size(); ++i) {
        const Vec4& w = weights[i];
        f32 sum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (!std::isfinite(w[k]) || w[k] < 0.0f) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Skin weights must be finite and non-negative (vertex " + std::to_string(i) + ").");
            }
            sum += w[k];
        }
        if (!(sum > kMinSkinWeightSum) || !std::isfinite(sum)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Skin weights of a vertex must not all be zero (vertex " + std::to_string(i) + ").");
        }
        out.push_back(w / sum);
    }
    return out;
}

Result<void> SkinnedMeshRenderer::initialize(rhi::IRhiDevice& device, const SkinnedMeshGpuData& mesh, u32 joint_count,
                                             const SkinnedRenderDesc& desc) {
    impl_->release();
    const usize n = mesh.positions.size();
    if (n == 0 || n > (1u << 24) || mesh.normals.size() != n || mesh.joints.size() != n || mesh.weights.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh needs matching positions/normals/joints/weights.");
    }
    if (mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh index count must be a positive multiple of 3.");
    }
    if (joint_count == 0 || joint_count > kMaxSkinJoints) {
        return make_error(ErrorCode::InvalidArgument, "Skinned mesh joint count must be in [1, 1024].");
    }
    for (const u32 i : mesh.indices) {
        if (i >= n) return make_error(ErrorCode::InvalidArgument, "Skinned mesh index out of range.");
    }
    auto weights = normalize_skin_weights(mesh.weights);
    if (!weights) return std::unexpected(weights.error());
    for (usize i = 0; i < n; ++i) {
        for (int k = 0; k < 4; ++k) {
            if ((*weights)[i][k] != 0.0f && mesh.joints[i][static_cast<usize>(k)] >= joint_count) {
                return make_error(ErrorCode::InvalidArgument, "Skinned vertex references a joint past joint_count.");
            }
        }
    }
    if (desc.width == 0 || desc.height == 0 || desc.width > 4096 || desc.height > 4096) {
        return make_error(ErrorCode::InvalidArgument, "Skinned render size must be 1..4096.");
    }
    impl_->device = &device;
    impl_->desc = desc;
    impl_->vertex_count = static_cast<u32>(n);
    impl_->index_count = static_cast<u32>(mesh.indices.size());
    impl_->joint_count = joint_count;
    impl_->constants.base_color = desc.base_color;
    impl_->constants.counts = {impl_->vertex_count, joint_count, 0u, 0u};
    if (auto r = impl_->create_pipelines(); !r) {
        impl_->release();
        return r;
    }
    if (auto r = impl_->upload(mesh, *weights); !r) {
        impl_->release();
        return r;
    }
    return {};
}

Result<void> SkinnedMeshRenderer::skin(std::span<const Mat4> palette) {
    Impl& s = *impl_;
    if (!s.device || !s.skin_pso.is_valid()) return make_error(ErrorCode::InvalidArgument, "SkinnedMeshRenderer is not initialized.");
    if (palette.size() != s.joint_count) {
        return make_error(ErrorCode::InvalidArgument, "Palette size must equal the joint count.");
    }
    for (const Mat4& m : palette) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                if (!std::isfinite(m[c][r])) return make_error(ErrorCode::InvalidArgument, "Palette is not finite.");
            }
        }
    }
    if (auto r = s.device->upload_buffer(s.palette, as_bytes(palette)); !r) return r;
    if (auto r = s.device->upload_buffer(s.ubo, as_bytes(std::span<const ConstantsGpu>(&s.constants, 1))); !r) return r;
    auto r = s.submit([&](rhi::IRhiCommandList& cmd) {
        cmd.set_compute_pipeline(s.skin_pso);
        cmd.set_uniform_buffer(0, 0, s.ubo, 0, kUboBytes);
        cmd.set_storage_buffer(0, 1, s.rest);
        cmd.set_storage_buffer(0, 2, s.palette);
        cmd.set_storage_buffer(0, 3, s.skinned_buf);
        cmd.dispatch(div_ceil(s.vertex_count, 64u), 1, 1, "skin_lbs");
    });
    s.skinned = r.has_value();
    return r;
}

Result<std::vector<Vec3>> SkinnedMeshRenderer::read_skinned_positions() {
    Impl& s = *impl_;
    if (!s.skinned) return make_error(ErrorCode::InvalidArgument, "Call skin() before read_skinned_positions().");
    const u64 bytes = u64{s.vertex_count} * 32u;
    if (auto r = s.submit([&](rhi::IRhiCommandList& cmd) { cmd.copy_buffer(s.skinned_buf, s.staging, bytes); }); !r) {
        return std::unexpected(r.error());
    }
    std::vector<std::array<f32, 8>> raw(s.vertex_count);
    auto ready = s.device->read_buffer(s.staging, std::span<u8>(reinterpret_cast<u8*>(raw.data()), bytes));
    if (!ready) return std::unexpected(ready.error());
    if (!*ready) return make_error(ErrorCode::RhiError, "Skinned buffer copy did not complete.");
    std::vector<Vec3> out(s.vertex_count);
    for (u32 i = 0; i < s.vertex_count; ++i) out[i] = {raw[i][0], raw[i][1], raw[i][2]};
    return out;
}

Result<asset::ImageRgba8> SkinnedMeshRenderer::render(const Mat4& view_proj) {
    Impl& s = *impl_;
    if (!s.skinned) return make_error(ErrorCode::InvalidArgument, "Call skin() before render().");
    s.constants.view_proj = view_proj;
    if (auto r = s.device->upload_buffer(s.ubo, as_bytes(std::span<const ConstantsGpu>(&s.constants, 1))); !r) {
        return std::unexpected(r.error());
    }
    auto r = s.submit([&](rhi::IRhiCommandList& cmd) {
        cmd.begin_render_pass({.color_targets = {s.color},
                               .clear_colors = {{.rgba = {0.62f, 0.70f, 0.80f, 1.0f}, .should_clear = true}},
                               .depth_target = s.depth,
                               .clear_depth = true,
                               .width = s.desc.width,
                               .height = s.desc.height,
                               .debug_name = "skin_draw"});
        if (s.desc.ground_grid) {
            cmd.set_pipeline(s.ground_pso);
            cmd.set_uniform_buffer(0, 0, s.ubo, 0, kUboBytes);
            cmd.draw({.vertex_count = 6});
        }
        cmd.set_pipeline(s.draw_pso);
        cmd.set_uniform_buffer(0, 0, s.ubo, 0, kUboBytes);
        cmd.set_storage_buffer(0, 4, s.skinned_buf);
        cmd.set_index_buffer(s.index_buf, 0, true);
        cmd.draw_indexed({.index_count = s.index_count});
        cmd.end_render_pass();
    });
    if (!r) return std::unexpected(r.error());
    auto px = s.device->readback_texture(s.color);
    if (!px) return std::unexpected(px.error());
    return asset::ImageRgba8{.width = s.desc.width, .height = s.desc.height, .pixels = std::move(*px)};
}

u32 SkinnedMeshRenderer::vertex_count() const noexcept { return impl_ ? impl_->vertex_count : 0u; }

void SkinnedMeshRenderer::destroy() {
    if (impl_) impl_->release();
}

} // namespace yr::render
