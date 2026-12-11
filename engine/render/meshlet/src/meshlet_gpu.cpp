#include "meshlet_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <system_error>

namespace yr::render {

using namespace meshlet_detail;
using rhi::BindingKind;

namespace {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool has_meshlet_shaders(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / "meshlet_cull.slang", ec) && !ec;
}

[[nodiscard]] std::filesystem::path search_upward(std::filesystem::path base) {
    for (int i = 0; i < 8; ++i) {
        const auto candidate = base / "shaders" / "meshlet";
        if (has_meshlet_shaders(candidate)) {
            return candidate.lexically_normal();
        }
        if (!base.has_parent_path() || base.parent_path() == base) {
            break;
        }
        base = base.parent_path();
    }
    return {};
}

using Binding = std::pair<u32, BindingKind>;

[[nodiscard]] std::vector<rhi::ResourceBindingDesc> layout(std::initializer_list<Binding> items) {
    std::vector<rhi::ResourceBindingDesc> out;
    for (const auto& [binding, kind] : items) {
        out.push_back({.set = 0, .binding = binding, .kind = kind});
    }
    return out;
}

constexpr BindingKind kCb = BindingKind::ConstantBuffer;
constexpr BindingKind kSrv = BindingKind::StorageBufferSrv;
constexpr BindingKind kUav = BindingKind::StorageBufferUav;
constexpr BindingKind kTexSrv = BindingKind::TextureSrv;
constexpr BindingKind kTexUav = BindingKind::TextureUav;

struct ShaderCompiler {
    rhi::IRhiDevice& device;
    asset::IShaderCompiler& compiler;
    std::filesystem::path dir;
    std::vector<rhi::ShaderHandle>& owned;
    bool reversed_z = false;

    [[nodiscard]] Result<rhi::ShaderHandle> operator()(std::string_view file, std::string_view entry,
                                                       rhi::ShaderStage stage,
                                                       std::vector<std::string> defines = {}) const {
        if (reversed_z) {
            defines.emplace_back("YR_REVERSED_Z");
        }
        auto compiled = compiler.compile({
            .source_path = path_to_utf8(dir / std::filesystem::path(file)),
            .entry_point = std::string(entry),
            .target = asset::ShaderTarget::SpirV,
            .include_dirs = {path_to_utf8(dir)},
            .defines = std::move(defines),
            .debug_info = true,
        });
        if (!compiled) {
            return std::unexpected(compiled.error());
        }
        auto shader = device.create_shader({
            .stage = stage,
            .spirv = std::move(compiled->bytecode),
            .entry_point = "main",
            .debug_name = std::string(entry),
        });
        if (shader) {
            owned.push_back(*shader);
        }
        return shader;
    }
};

#define YR_TRY_ASSIGN(var, expr)            \
    auto var##_res = (expr);                \
    if (!var##_res) {                       \
        return std::unexpected(var##_res.error()); \
    }                                       \
    var = *var##_res

} // namespace

Result<std::filesystem::path> resolve_meshlet_shader_dir() {
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto found = search_upward(cwd); !found.empty()) {
            return found;
        }
    }
    const std::filesystem::path this_file = yr::source_path(__FILE__);
    if (this_file.has_parent_path()) {
        if (auto found = search_upward(this_file.parent_path()); !found.empty()) {
            return found;
        }
    }
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/meshlet directory.");
}

u32 meshlet_mip_count(u32 width, u32 height) noexcept {
    u32 levels = 1;
    for (u32 s = (std::max)(width, height); s > 1u; s >>= 1u) {
        ++levels;
    }
    return levels;
}

Result<void> MeshletPipeline::Impl::create_pipelines(rhi::IRhiDevice& dev) {
    auto dir = resolve_meshlet_shader_dir();
    if (!dir) {
        return std::unexpected(dir.error());
    }
    auto compiler = asset::create_slang_compiler();
    if (!compiler) {
        return std::unexpected(compiler.error());
    }
    const ShaderCompiler compile{dev, **compiler, *dir, shaders, desc.reversed_z};
    using Stage = rhi::ShaderStage;

    struct ComputeDef {
        rhi::ComputePipelineHandle* out;
        std::string_view file;
        std::string_view entry;
        std::vector<rhi::ResourceBindingDesc> bindings;
    };
    const ComputeDef computes[] = {
        {&cp_reset, "meshlet_cull.slang", "cs_reset", layout({{4, kUav}})},
        {&cp_cull_frustum, "meshlet_cull.slang", "cs_cull_frustum",
         layout({{0, kCb}, {1, kSrv}, {2, kSrv}, {3, kUav}, {4, kUav}})},
        {&cp_cull_occlusion, "meshlet_cull.slang", "cs_cull_occlusion",
         layout({{0, kCb}, {1, kSrv}, {2, kSrv}, {3, kUav}, {4, kUav}, {5, kSrv}, {6, kTexSrv}})},
        {&cp_build_args, "meshlet_cull.slang", "cs_build_args", layout({{4, kUav}, {7, kUav}})},
        {&cp_write_stats, "meshlet_cull.slang", "cs_write_stats", layout({{4, kUav}, {8, kTexUav}})},
        {&cp_hiz_copy, "hiz_build.slang", "cs_hiz_copy", layout({{0, kCb}, {1, kTexSrv}, {3, kTexUav}})},
        {&cp_hiz_down, "hiz_build.slang", "cs_hiz_down", layout({{0, kCb}, {2, kTexSrv}, {3, kTexUav}})},
    };
    for (const auto& def : computes) {
        auto shader = compile(def.file, def.entry, Stage::Compute);
        if (!shader) {
            return std::unexpected(shader.error());
        }
        auto pso = dev.create_compute_pipeline({.compute_shader = *shader, .bindings = def.bindings,
                                                .debug_name = std::string(def.entry)});
        if (!pso) {
            return std::unexpected(pso.error());
        }
        *def.out = *pso;
    }

    const auto geometry = layout({{0, kCb}, {1, kSrv}, {2, kSrv}, {3, kSrv}, {4, kSrv}, {5, kSrv}, {6, kSrv}});
    auto with_counters = geometry;
    with_counters.push_back({.set = 0, .binding = 7, .kind = kSrv});

    const std::vector<std::string> depth_only{"YR_DEPTH_ONLY"};
    const rhi::CompareOp depth_compare =
        desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual;
    rhi::ShaderHandle fs_depth, fs_color;
    YR_TRY_ASSIGN(fs_depth, compile("meshlet_vis.slang", "fs_depth_only", Stage::Fragment, depth_only));
    YR_TRY_ASSIGN(fs_color, compile("meshlet_vis.slang", "fs_color", Stage::Fragment));

    if (use_mesh_shader) {
        rhi::ShaderHandle ms, ms_depth;
        YR_TRY_ASSIGN(ms, compile("meshlet_vis.slang", "ms_main", Stage::Mesh));
        YR_TRY_ASSIGN(ms_depth, compile("meshlet_vis.slang", "ms_main", Stage::Mesh, depth_only));
        auto depth = dev.create_meshlet_pipeline({
            .mesh_shader = ms_depth,
            .fragment_shader = fs_depth,
            .binding_layouts = with_counters,
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_compare = depth_compare,
            .cull_mode = rhi::CullMode::None,
            .debug_name = "meshlet_mesh_depth",
        });
        if (!depth) {
            return std::unexpected(depth.error());
        }
        mesh_depth_pso = *depth;
        auto color = dev.create_meshlet_pipeline({
            .mesh_shader = ms,
            .fragment_shader = fs_color,
            .binding_layouts = with_counters,
            .color_formats = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA8_UNORM},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_compare = depth_compare,
            .cull_mode = rhi::CullMode::None,
            .blend_mode = rhi::BlendMode::AlphaBlend,
            .debug_name = "meshlet_mesh_color",
        });
        if (!color) {
            return std::unexpected(color.error());
        }
        mesh_color_pso = *color;
    } else {
        rhi::ShaderHandle vs, vs_depth;
        YR_TRY_ASSIGN(vs, compile("meshlet_vis.slang", "vs_main", Stage::Vertex));
        YR_TRY_ASSIGN(vs_depth, compile("meshlet_vis.slang", "vs_main", Stage::Vertex, depth_only));
        auto depth = dev.create_graphics_pipeline({
            .vertex_shader = vs_depth,
            .fragment_shader = fs_depth,
            .bindings = geometry,
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .cull_back = false,
            .debug_name = "meshlet_vs_depth",
            .depth_compare = depth_compare,
        });
        if (!depth) {
            return std::unexpected(depth.error());
        }
        vs_depth_pso = *depth;
        auto color = dev.create_graphics_pipeline({
            .vertex_shader = vs,
            .fragment_shader = fs_color,
            .bindings = geometry,
            .color_formats = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA8_UNORM},
            .depth_format = rhi::Format::D32_FLOAT,
            .cull_back = false,
            .debug_name = "meshlet_vs_color",
            .blend_enable = true,
            .depth_compare = depth_compare,
        });
        if (!color) {
            return std::unexpected(color.error());
        }
        vs_color_pso = *color;

        std::vector<u32> identity(kMaxMeshletTriangles * 3);
        for (u32 i = 0; i < identity.size(); ++i) {
            identity[i] = i;
        }
        auto ib = dev.create_buffer({.size_bytes = identity.size() * sizeof(u32), .index_buffer = true,
                                     .debug_name = "meshlet_identity_indices"});
        if (!ib) {
            return std::unexpected(ib.error());
        }
        identity_indices = *ib;
        if (auto up = dev.upload_buffer(*ib, bytes_of(identity)); !up) {
            return std::unexpected(up.error());
        }
    }
    return {};
}

Result<MeshletPipeline::Impl::UboSlice> MeshletPipeline::Impl::upload_ubo(std::span<const u8> data) {
    const u64 size = (data.size() + kUboSlice - 1) / kUboSlice * kUboSlice;
    const u64 epoch = device->completed_submission_count();
    UboPage* target = nullptr;
    for (auto& page : ubo_pages) {
        // Recycle a page only when it is full AND a submission completed since it was filled
        // (page.epoch < epoch); resetting eagerly would clobber slices an unsubmitted list
        // still references. ponytail: residual race if a page fills mid-record; use recorded
        // writes if that ever shows up.
        if (page.cursor + size > kUboPageBytes && page.epoch < epoch) {
            page.cursor = 0;
            page.epoch = epoch;
        }
        if (!target && page.cursor + size <= kUboPageBytes) {
            target = &page;
        }
    }
    if (!target) {
        auto buf = device->create_buffer({.size_bytes = kUboPageBytes, .uniform_buffer = true,
                                          .debug_name = "meshlet_ubo_page"});
        if (!buf) {
            return std::unexpected(buf.error());
        }
        target = &ubo_pages.emplace_back(UboPage{.buffer = *buf, .cursor = 0, .epoch = epoch});
    }
    const u64 offset = target->cursor;
    if (auto up = device->upload_buffer(target->buffer, data, offset); !up) {
        return std::unexpected(up.error());
    }
    target->cursor += size;
    return UboSlice{.buffer = target->buffer, .offset = offset};
}

void MeshletPipeline::Impl::release_all() {
    if (!device) {
        return;
    }
    device->wait_idle();
    release_geometry();
    for (auto* h : {&counters, &args, &identity_indices}) {
        if (h->is_valid()) {
            device->destroy_buffer(*h);
            *h = {};
        }
    }
    for (auto& page : ubo_pages) {
        device->destroy_buffer(page.buffer);
    }
    ubo_pages.clear();
    if (stats_tex.is_valid()) {
        device->destroy_texture(stats_tex);
        stats_tex = {};
    }
    for (auto* h : {&cp_reset, &cp_cull_frustum, &cp_cull_occlusion, &cp_build_args, &cp_write_stats,
                    &cp_hiz_copy, &cp_hiz_down}) {
        if (h->is_valid()) {
            device->destroy_compute_pipeline(*h);
            *h = {};
        }
    }
    for (auto* h : {&vs_depth_pso, &vs_color_pso}) {
        if (h->is_valid()) {
            device->destroy_pipeline(*h);
            *h = {};
        }
    }
    for (auto* h : {&mesh_depth_pso, &mesh_color_pso}) {
        if (h->is_valid()) {
            device->destroy_meshlet_pipeline(*h);
            *h = {};
        }
    }
    for (auto s : shaders) {
        device->destroy_shader(s);
    }
    shaders.clear();
    initialized = false;
}

} // namespace yr::render
