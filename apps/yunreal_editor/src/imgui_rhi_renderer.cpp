#include "yunreal/editor/imgui_rhi_renderer.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <system_error>

namespace yr::editor {

namespace {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path find_imgui_shader_path(
    const std::filesystem::path& shader_root) {
    std::error_code ec;
    if (!shader_root.empty()) {
        const auto direct = shader_root / "editor" / "imgui.slang";
        if (std::filesystem::is_regular_file(direct, ec) && !ec) {
            return direct.lexically_normal();
        }
        const auto flat = shader_root / "imgui.slang";
        if (std::filesystem::is_regular_file(flat, ec) && !ec) {
            return flat.lexically_normal();
        }
    }

    const std::filesystem::path rel = std::filesystem::path("shaders") / "editor" / "imgui.slang";
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / rel;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                return candidate.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        return {};
    };

    if (auto cwd_hit = search_up(std::filesystem::current_path(ec)); !cwd_hit.empty()) {
        return cwd_hit;
    }
    return search_up(yr::source_path(__FILE__).parent_path());
}

[[nodiscard]] u64 pack_handle_key(rhi::TextureHandle h) noexcept {
    return (static_cast<u64>(h.generation) << 32u) | static_cast<u64>(h.index);
}

} // namespace

Result<void> ImGuiRhiRenderer::initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root) {
    if (initialized_) {
        destroy(device);
    }

    const std::filesystem::path shader_path = find_imgui_shader_path(shader_root);
    if (shader_path.empty()) {
        return make_error(ErrorCode::NotFound, "Could not locate shaders/editor/imgui.slang.");
    }

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }

    const std::string shader_utf8 = path_to_utf8(shader_path);
    auto vs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "vs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!vs_comp) {
        return std::unexpected(vs_comp.error());
    }

    auto fs_comp = (*compiler_res)->compile({
        .source_path = shader_utf8,
        .entry_point = "fs_main",
        .target = asset::ShaderTarget::SpirV,
    });
    if (!fs_comp) {
        return std::unexpected(fs_comp.error());
    }

    auto vs_res = device.create_shader({
        .stage = rhi::ShaderStage::Vertex,
        .spirv = std::move(vs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "imgui_vs",
    });
    if (!vs_res) {
        destroy(device);
        return std::unexpected(vs_res.error());
    }
    vs_shader_ = *vs_res;

    auto fs_res = device.create_shader({
        .stage = rhi::ShaderStage::Fragment,
        .spirv = std::move(fs_comp->bytecode),
        .entry_point = "main",
        .debug_name = "imgui_fs",
    });
    if (!fs_res) {
        destroy(device);
        return std::unexpected(fs_res.error());
    }
    fs_shader_ = *fs_res;

    auto sampler_res = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "imgui_linear_clamp",
    });
    if (!sampler_res) {
        destroy(device);
        return std::unexpected(sampler_res.error());
    }
    sampler_ = *sampler_res;

    if (ImGui::GetCurrentContext() == nullptr) {
        destroy(device);
        return make_error(ErrorCode::InvalidArgument,
                          "ImGui context must be created before ImGuiRhiRenderer::initialize().");
    }

    if (auto up = upload_font_atlas(device); !up) {
        destroy(device);
        return up;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "yunreal_rhi";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

    auto cmd_res = device.create_command_list();
    if (!cmd_res) {
        destroy(device);
        return std::unexpected(cmd_res.error());
    }
    cmd_list_ = std::move(*cmd_res);

    if (auto pipe = get_or_create_pipeline(device, rhi::Format::RGBA8_UNORM); !pipe) {
        destroy(device);
        return std::unexpected(pipe.error());
    }

    initialized_ = true;
    return {};
}

Result<void> ImGuiRhiRenderer::upload_font_atlas(rhi::IRhiDevice& device) {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* font_pixels = nullptr;
    int font_w = 0;
    int font_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&font_pixels, &font_w, &font_h);
    if (!font_pixels || font_w <= 0 || font_h <= 0) {
        return make_error(ErrorCode::RhiError, "Failed to build Dear ImGui RGBA32 font atlas.");
    }
    auto tex_res = device.create_texture({
        .width = static_cast<u32>(font_w),
        .height = static_cast<u32>(font_h),
        .format = rhi::Format::RGBA8_UNORM,
        .render_target = false,
        .debug_name = "imgui_font_atlas",
    });
    if (!tex_res) {
        return std::unexpected(tex_res.error());
    }
    const usize atlas_bytes = static_cast<usize>(font_w) * static_cast<usize>(font_h) * 4u;
    if (auto up = device.upload_texture(*tex_res, std::span<const u8>(font_pixels, atlas_bytes)); !up) {
        device.destroy_texture(*tex_res);
        return up;
    }
    if (font_texture_.is_valid()) {
        // Frames in flight may still sample the old atlas: retire it instead of wait_idle().
        retired_font_textures_.push_back({.handle = font_texture_, .frames_left = kFontRetireFrames});
    }
    font_texture_ = *tex_res;
    io.Fonts->SetTexID(encode_texture_id(font_texture_));
    return {};
}

Result<void> ImGuiRhiRenderer::rebuild_font_atlas(rhi::IRhiDevice& device) {
    if (!initialized_ || ImGui::GetCurrentContext() == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "rebuild_font_atlas needs an initialized renderer and ImGui context.");
    }
    return upload_font_atlas(device);
}

void ImGuiRhiRenderer::destroy(rhi::IRhiDevice& device) {
    device.wait_idle();

    cmd_list_.reset();

    for (auto& retired : retired_buffers_) {
        if (retired.handle.is_valid()) {
            device.destroy_buffer(retired.handle);
        }
    }
    retired_buffers_.clear();
    for (const auto& retired : retired_font_textures_) {
        device.destroy_texture(retired.handle);
    }
    retired_font_textures_.clear();

    for (auto& slot : slots_) {
        if (slot.uniform_buffer.is_valid()) device.destroy_buffer(slot.uniform_buffer);
        if (slot.index_buffer.is_valid()) device.destroy_buffer(slot.index_buffer);
        if (slot.vertex_buffer.is_valid()) device.destroy_buffer(slot.vertex_buffer);
        slot = FrameSlot{};
    }

    for (auto& [fmt, pipe] : pipelines_by_format_) {
        (void)fmt;
        if (pipe.is_valid()) {
            device.destroy_pipeline(pipe);
        }
    }
    pipelines_by_format_.clear();

    if (font_texture_.is_valid()) {
        device.destroy_texture(font_texture_);
        font_texture_ = rhi::TextureHandle{};
    }
    if (sampler_.is_valid()) {
        device.destroy_sampler(sampler_);
        sampler_ = rhi::SamplerHandle{};
    }
    if (fs_shader_.is_valid()) {
        device.destroy_shader(fs_shader_);
        fs_shader_ = rhi::ShaderHandle{};
    }
    if (vs_shader_.is_valid()) {
        device.destroy_shader(vs_shader_);
        vs_shader_ = rhi::ShaderHandle{};
    }

    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->SetTexID(static_cast<ImTextureID>(0));
    }

    texture_modes_.clear();
    slot_cursor_ = 0;
    initialized_ = false;
}

void ImGuiRhiRenderer::set_texture_mode(rhi::TextureHandle handle, ImGuiTextureMode mode) {
    if (!handle.is_valid()) {
        return;
    }
    texture_modes_[pack_handle_key(handle)] = mode;
}

void ImGuiRhiRenderer::clear_texture_modes() {
    texture_modes_.clear();
}

ImGuiTextureMode ImGuiRhiRenderer::resolve_texture_mode(
    rhi::TextureHandle handle) const noexcept {
    if (!handle.is_valid()) {
        return ImGuiTextureMode::Rgba;
    }
    const auto it = texture_modes_.find(pack_handle_key(handle));
    return (it != texture_modes_.end()) ? it->second : ImGuiTextureMode::Rgba;
}

void ImGuiRhiRenderer::collect_retired_buffers(rhi::IRhiDevice& device) {
    const u64 completed = device.completed_submission_count();
    auto it = retired_buffers_.begin();
    while (it != retired_buffers_.end()) {
        if (it->retire_after_epoch <= completed) {
            if (it->handle.is_valid()) {
                device.destroy_buffer(it->handle);
            }
            it = retired_buffers_.erase(it);
        } else {
            ++it;
        }
    }
}

void ImGuiRhiRenderer::collect_retired_textures(rhi::IRhiDevice& device) {
    std::erase_if(retired_font_textures_, [&](RetiredTexture& t) {
        if (t.frames_left > 0u) {
            --t.frames_left;
            return false;
        }
        device.destroy_texture(t.handle);
        return true;
    });
}

Result<rhi::PipelineHandle> ImGuiRhiRenderer::get_or_create_pipeline(
    rhi::IRhiDevice& device,
    rhi::Format target_format) {
    const u32 key = static_cast<u32>(target_format);
    if (auto it = pipelines_by_format_.find(key); it != pipelines_by_format_.end()) {
        return it->second;
    }

    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_shader = vs_shader_;
    desc.fragment_shader = fs_shader_;
    desc.vertex_stride_bytes = static_cast<u32>(sizeof(ImDrawVert));
    desc.vertex_attributes = {
        rhi::VertexAttribute{
            .semantic_name = "POSITION",
            .format = rhi::Format::RG32_FLOAT,
            .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, pos)),
            .buffer_slot = 0,
        },
        rhi::VertexAttribute{
            .semantic_name = "TEXCOORD",
            .format = rhi::Format::RG32_FLOAT,
            .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, uv)),
            .buffer_slot = 0,
        },
        rhi::VertexAttribute{
            .semantic_name = "COLOR",
            .format = rhi::Format::RGBA8_UNORM,
            .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, col)),
            .buffer_slot = 0,
        },
    };
    desc.bindings = {
        rhi::ResourceBindingDesc{.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        rhi::ResourceBindingDesc{
            .set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        rhi::ResourceBindingDesc{.set = 0, .binding = 2, .kind = rhi::BindingKind::Sampler},
    };
    desc.color_formats = {target_format};
    desc.depth_format = rhi::Format::Unknown;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.cull_back = false;
    desc.blend_enable = true;
    desc.debug_name = "imgui_ui_pipeline";

    auto pipe_res = device.create_graphics_pipeline(desc);
    if (!pipe_res) {
        return std::unexpected(pipe_res.error());
    }
    pipelines_by_format_.emplace(key, *pipe_res);
    return *pipe_res;
}

} // namespace yr::editor
