#include "player_aov_extras.hpp"

#include "player_options.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace yr::player {

namespace {

struct alignas(16) DepthFrameConstants {
    Mat4 view_proj{1.0f};
    Vec3 camera_pos{0.0f, 0.0f, 5.0f};
    f32 near_plane = 0.1f;
    Vec3 sun_dir{0.4f, 0.8f, 0.4f};
    f32 far_plane = 250.0f;
    Vec3 sun_color{3.0f, 2.88f, 2.7f};
    u32 aov_mode = 4u;
};
static_assert(sizeof(DepthFrameConstants) == 112);

struct alignas(16) DepthMaterialConstants {
    Mat4 model{1.0f};
    Mat4 normal_matrix{1.0f};
    Vec4 base_color{0.8f, 0.8f, 0.8f, 1.0f};
    f32 metallic = 0.0f;
    f32 roughness = 0.5f;
    f32 pad0 = 0.0f;
    f32 pad1 = 0.0f;
};
static_assert(sizeof(DepthMaterialConstants) == 160);

template <typename T>
std::span<const u8> as_bytes(const T& val) noexcept {
    return std::span<const u8>(reinterpret_cast<const u8*>(&val), sizeof(T));
}

} // namespace

Result<std::string> capture_depth_aov_png(runtime::EngineRuntime& runtime,
                                          u32 width,
                                          u32 height,
                                          const std::filesystem::path& out_png) {
    rhi::IRhiDevice* device = runtime.rhi_device();
    if (!device) {
        return make_error(ErrorCode::RhiError, "RHI device unavailable for depth AOV capture.");
    }

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) return std::unexpected(compiler_res.error());
    const std::string shader_path =
        path_to_utf8(resolve_repo_or_existing_path("shaders/passes/pbr_forward.slang"));
    // Reversed-Z like the runtime (extract_active_camera uses ecs::perspective_reversed_z).
    const ActiveCamera cam = extract_active_camera(runtime.world(), width, height);
    std::vector<std::string> depth_defines{"YR_REVERSED_Z"};
    if (cam.near_plane < 0.0f) depth_defines.emplace_back("YR_ORTHOGRAPHIC");
    auto vs_comp = (*compiler_res)->compile(
        {.source_path = shader_path, .entry_point = "vs_main", .defines = depth_defines});
    if (!vs_comp) return std::unexpected(vs_comp.error());
    auto fs_comp = (*compiler_res)->compile(
        {.source_path = shader_path, .entry_point = "fs_main", .defines = depth_defines});
    if (!fs_comp) return std::unexpected(fs_comp.error());

    struct DepthMesh {
        rhi::BufferHandle vb{};
        rhi::BufferHandle ib{};
        rhi::BufferHandle ubo{};
        u32 index_count = 0;
    };

    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::TextureHandle color_tex{};
    rhi::TextureHandle depth_tex{};
    rhi::BufferHandle frame_ubo{};
    rhi::PipelineHandle pso{};
    std::vector<DepthMesh> meshes;

    auto cleanup = [&]() {
        device->wait_idle();
        for (const auto& m : meshes) {
            if (m.ubo.is_valid()) device->destroy_buffer(m.ubo);
            if (m.ib.is_valid()) device->destroy_buffer(m.ib);
            if (m.vb.is_valid()) device->destroy_buffer(m.vb);
        }
        if (pso.is_valid()) device->destroy_pipeline(pso);
        if (frame_ubo.is_valid()) device->destroy_buffer(frame_ubo);
        if (depth_tex.is_valid()) device->destroy_texture(depth_tex);
        if (color_tex.is_valid()) device->destroy_texture(color_tex);
        if (fs.is_valid()) device->destroy_shader(fs);
        if (vs.is_valid()) device->destroy_shader(vs);
        device->wait_idle();
    };
    auto fail = [&](const Error& err) -> Result<std::string> {
        cleanup();
        return std::unexpected(err);
    };

    auto vs_r = device->create_shader({.stage = rhi::ShaderStage::Vertex,
                                       .spirv = std::move(vs_comp->bytecode),
                                       .entry_point = "main",
                                       .debug_name = "player_depth_vs"});
    if (!vs_r) return fail(vs_r.error());
    vs = *vs_r;

    auto fs_r = device->create_shader({.stage = rhi::ShaderStage::Fragment,
                                       .spirv = std::move(fs_comp->bytecode),
                                       .entry_point = "main",
                                       .debug_name = "player_depth_fs"});
    if (!fs_r) return fail(fs_r.error());
    fs = *fs_r;

    auto color_r = device->create_texture({.width = width,
                                           .height = height,
                                           .format = rhi::Format::RGBA8_UNORM,
                                           .render_target = true,
                                           .debug_name = "player_depth_color"});
    if (!color_r) return fail(color_r.error());
    color_tex = *color_r;

    auto depth_r = device->create_texture({.width = width,
                                           .height = height,
                                           .format = rhi::Format::D32_FLOAT,
                                           .render_target = true,
                                           .debug_name = "player_depth_z"});
    if (!depth_r) return fail(depth_r.error());
    depth_tex = *depth_r;

    auto fubo_r = device->create_buffer({.size_bytes = sizeof(DepthFrameConstants),
                                         .uniform_buffer = true,
                                         .debug_name = "player_depth_frame_ubo"});
    if (!fubo_r) return fail(fubo_r.error());
    frame_ubo = *fubo_r;

    auto pso_r = device->create_graphics_pipeline({
        .vertex_shader = vs,
        .fragment_shader = fs,
        .vertex_attributes =
            {
                {.semantic_name = "POSITION",
                 .format = rhi::Format::RGB32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position))},
                {.semantic_name = "NORMAL",
                 .format = rhi::Format::RGB32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, normal))},
                {.semantic_name = "TANGENT",
                 .format = rhi::Format::RGBA32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, tangent))},
                {.semantic_name = "TEXCOORD",
                 .format = rhi::Format::RG32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, uv0))},
            },
        .bindings = {{.set = 0, .binding = 0}, {.set = 0, .binding = 1}},
        .vertex_stride_bytes = sizeof(asset::Vertex),
        .color_formats = {rhi::Format::RGBA8_UNORM},
        .depth_format = rhi::Format::D32_FLOAT,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = "player_depth_pso",
        .depth_compare = rhi::CompareOp::GreaterOrEqual,
    });
    if (!pso_r) return fail(pso_r.error());
    pso = *pso_r;

    const DepthFrameConstants fc{
        .view_proj = cam.view_proj,
        .camera_pos = cam.pos,
        .near_plane = cam.near_plane,
        .far_plane = cam.far_plane,
        .aov_mode = 4u,
    };
    if (auto r = device->upload_buffer(frame_ubo, as_bytes(fc)); !r) return fail(r.error());

    std::optional<Error> upload_err;
    runtime.world().raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::MeshRenderer& mr) {
        if (upload_err.has_value() || !mr.visible) return;
        // Every glTF node placement is drawn. Depth AOV is a one-off capture, so each instance
        // simply gets its own buffer copy instead of sharing vertex data like the live renderer.
        const auto model = runtime.load_scene_model(mr.mesh);
        for (const auto& inst : model.instances) {
            if (upload_err.has_value() || inst.mesh_index >= model.meshes.size()) break;
            const asset::MeshAsset& mesh = model.meshes[inst.mesh_index];
            if (mesh.vertices.empty() || mesh.indices.empty()) continue;
            const auto vb_bytes = std::span<const u8>(
                reinterpret_cast<const u8*>(mesh.vertices.data()),
                mesh.vertices.size() * sizeof(asset::Vertex));
            const auto ib_bytes = std::span<const u8>(
                reinterpret_cast<const u8*>(mesh.indices.data()),
                mesh.indices.size() * sizeof(u32));

            auto vb = device->create_buffer({.size_bytes = vb_bytes.size(), .vertex_buffer = true});
            auto ib = device->create_buffer({.size_bytes = ib_bytes.size(), .index_buffer = true});
            auto ubo = device->create_buffer({.size_bytes = sizeof(DepthMaterialConstants), .uniform_buffer = true});
            if (!vb || !ib || !ubo) {
                if (vb) device->destroy_buffer(*vb);
                if (ib) device->destroy_buffer(*ib);
                if (ubo) device->destroy_buffer(*ubo);
                upload_err = Error{ErrorCode::RhiError, "Failed to allocate depth AOV mesh buffers.", {}};
                break;
            }
            meshes.push_back(DepthMesh{*vb, *ib, *ubo, static_cast<u32>(mesh.indices.size())});
            DepthMaterialConstants mc{};
            Mat4 node_world(1.0f);
            std::memcpy(&node_world, inst.world.data(), sizeof(node_world)); // column-major
            mc.model = ecs::world_matrix(e, tr) * node_world;
            if (auto r = device->upload_buffer(*vb, vb_bytes); !r) { upload_err = r.error(); break; }
            if (auto r = device->upload_buffer(*ib, ib_bytes); !r) { upload_err = r.error(); break; }
            if (auto r = device->upload_buffer(*ubo, as_bytes(mc)); !r) { upload_err = r.error(); break; }
        }
    });
    if (upload_err.has_value()) return fail(*upload_err);

    auto cmd_res = device->create_command_list();
    if (!cmd_res) return fail(cmd_res.error());
    auto& cmd = **cmd_res;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {color_tex},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
        .depth_target = depth_tex,
        .clear_depth = true,
        .depth_clear_value = 0.0f,
        .width = width,
        .height = height,
        .debug_name = "player_aov_depth",
    });
    cmd.set_pipeline(pso);
    cmd.set_uniform_buffer(0, 0, frame_ubo);
    for (const auto& m : meshes) {
        cmd.set_vertex_buffer(0, m.vb);
        cmd.set_index_buffer(m.ib, 0, true);
        cmd.set_uniform_buffer(0, 1, m.ubo);
        cmd.draw_indexed({.index_count = m.index_count});
    }
    cmd.end_render_pass();
    cmd.end();
    if (auto r = device->submit(cmd); !r) return fail(r.error());

    auto pixels = device->readback_texture(color_tex);
    if (!pixels) return fail(pixels.error());

    const std::string out_utf8 = path_to_utf8(out_png);
    auto write_res = asset::write_png_rgba8(
        out_utf8, {.width = width, .height = height, .pixels = std::move(*pixels)});
    cleanup();
    if (!write_res) return std::unexpected(write_res.error());
    return out_utf8;
}

} // namespace yr::player
