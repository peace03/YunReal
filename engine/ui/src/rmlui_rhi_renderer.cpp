#include "rmlui_rhi_renderer.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <system_error>

namespace yr::ui::detail {

namespace {

struct alignas(16) UiDrawConstants {
    std::array<f32, 16> mvp{};
    std::array<f32, 4> translation{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> clip_rect{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> msdf_params{0.0f, 4.0f, 1.0f, 1.0f};
};

static_assert(sizeof(UiDrawConstants) <= RmlUiRhiRenderer::kUboSliceAlignment);
static_assert(sizeof(Rml::Vertex) == 20, "Unexpected Rml::Vertex layout.");

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path find_ui_shader_path(const std::filesystem::path& shader_root) {
    std::error_code ec;
    if (!shader_root.empty()) {
        for (const auto& cand : {shader_root / "ui" / "rmlui_msdf.slang", shader_root / "rmlui_msdf.slang"}) {
            if (std::filesystem::is_regular_file(cand, ec) && !ec) return cand.lexically_normal();
        }
    }
    const std::filesystem::path rel = std::filesystem::path("shaders") / "ui" / "rmlui_msdf.slang";
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int d = 0; d < 10 && !cur.empty(); ++d) {
            const auto cand = cur / rel;
            if (std::filesystem::is_regular_file(cand, ec) && !ec) return cand.lexically_normal();
            const auto parent = cur.parent_path();
            if (parent == cur) break;
            cur = parent;
        }
        return {};
    };
    if (auto hit = search_up(std::filesystem::current_path(ec)); !hit.empty()) return hit;
    return search_up(yr::source_path(__FILE__).parent_path());
}

[[nodiscard]] Mat4 make_ui_ortho(f32 width, f32 height) noexcept {
    const f32 rl = (std::max)(width, 1.0f);
    const f32 tb = -(std::max)(height, 1.0f); // top=0 -> +1, bottom=height -> -1 (Vulkan Y-up NDC)
    Mat4 ortho(1.0f);
    ortho[0] = Vec4(2.0f / rl, 0.0f, 0.0f, 0.0f);
    ortho[1] = Vec4(0.0f, 2.0f / tb, 0.0f, 0.0f);
    ortho[2] = Vec4(0.0f, 0.0f, 0.5f, 0.0f);
    ortho[3] = Vec4(-1.0f, 1.0f, 0.5f, 1.0f);
    return ortho;
}

} // namespace

RmlUiRhiRenderer::RmlUiRhiRenderer(std::filesystem::path shader_root)
    : shader_root_(std::move(shader_root)) {}

Rml::CompiledGeometryHandle RmlUiRhiRenderer::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                              Rml::Span<const int> indices) {
    if (vertices.empty() || indices.empty()) return 0;
    CpuGeometry g;
    g.vertices.assign(vertices.begin(), vertices.end());
    g.indices.reserve(indices.size());
    for (int idx : indices) {
        g.indices.push_back(static_cast<u32>(idx));
    }
    const u64 id = next_geom_id_++;
    geometries_.emplace(id, std::move(g));
    return static_cast<Rml::CompiledGeometryHandle>(id);
}

void RmlUiRhiRenderer::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                      Rml::Vector2f translation,
                                      Rml::TextureHandle texture) {
    if (geometry == 0 || !geometries_.contains(static_cast<u64>(geometry))) return;
    FrameDraw draw;
    draw.geom = geometry;
    draw.tex = texture;
    draw.translation = {translation.x, translation.y};
    draw.clip_rect = scissor_enabled_
                         ? scissor_rect_
                         : std::array<f32, 4>{0.0f, 0.0f, static_cast<f32>(active_width_),
                                              static_cast<f32>(active_height_)};
    draw.transform = current_transform_;
    frame_draws_.push_back(draw);
}

void RmlUiRhiRenderer::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
    geometries_.erase(static_cast<u64>(geometry));
}

Rml::TextureHandle RmlUiRhiRenderer::LoadTexture(Rml::Vector2i& texture_dimensions,
                                                 const Rml::String& source) {
    if (source.rfind("yr_msdf://", 0) == 0 && msdf_provider_) {
        const MsdfAtlasSnapshot snap = msdf_provider_(source);
        if (snap.width == 0 || snap.height == 0 || snap.rgba.empty()) return 0;
        CpuTexture t;
        t.kind = TexKind::Msdf;
        t.width = snap.width;
        t.height = snap.height;
        t.px_range = snap.px_range;
        t.rgba.assign(snap.rgba.begin(), snap.rgba.end());
        t.dirty = true;
        const u64 id = next_tex_id_++;
        textures_.emplace(id, std::move(t));
        texture_dimensions = Rml::Vector2i(static_cast<int>(snap.width), static_cast<int>(snap.height));
        return static_cast<Rml::TextureHandle>(id);
    }

    auto img = asset::load_image_rgba8(source);
    if (!img) return 0;
    CpuTexture t;
    t.kind = TexKind::Rgba;
    t.width = img->width;
    t.height = img->height;
    // Premultiply RGB by alpha to match RmlUi premultiplied pipeline.
    t.rgba = std::move(img->pixels);
    for (usize i = 0; i + 3 < t.rgba.size(); i += 4) {
        const u32 a = t.rgba[i + 3];
        t.rgba[i + 0] = static_cast<u8>((static_cast<u32>(t.rgba[i + 0]) * a + 127u) / 255u);
        t.rgba[i + 1] = static_cast<u8>((static_cast<u32>(t.rgba[i + 1]) * a + 127u) / 255u);
        t.rgba[i + 2] = static_cast<u8>((static_cast<u32>(t.rgba[i + 2]) * a + 127u) / 255u);
    }
    t.dirty = true;
    const u64 id = next_tex_id_++;
    textures_.emplace(id, std::move(t));
    texture_dimensions = Rml::Vector2i(static_cast<int>(img->width), static_cast<int>(img->height));
    return static_cast<Rml::TextureHandle>(id);
}

Rml::TextureHandle RmlUiRhiRenderer::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                     Rml::Vector2i source_dimensions) {
    if (source.empty() || source_dimensions.x <= 0 || source_dimensions.y <= 0) return 0;
    CpuTexture t;
    t.kind = TexKind::Rgba;
    t.width = static_cast<u32>(source_dimensions.x);
    t.height = static_cast<u32>(source_dimensions.y);
    t.rgba.assign(source.begin(), source.end());
    t.dirty = true;
    const u64 id = next_tex_id_++;
    textures_.emplace(id, std::move(t));
    return static_cast<Rml::TextureHandle>(id);
}

void RmlUiRhiRenderer::ReleaseTexture(Rml::TextureHandle texture) {
    auto it = textures_.find(static_cast<u64>(texture));
    if (it == textures_.end()) return;
    if (it->second.gpu.is_valid()) {
        pending_destroy_textures_.push_back(it->second.gpu);
    }
    textures_.erase(it);
}

void RmlUiRhiRenderer::EnableScissorRegion(bool enable) {
    scissor_enabled_ = enable;
}

void RmlUiRhiRenderer::SetScissorRegion(Rml::Rectanglei region) {
    scissor_rect_ = {
        static_cast<f32>(region.Left()),
        static_cast<f32>(region.Top()),
        static_cast<f32>(region.Right()),
        static_cast<f32>(region.Bottom()),
    };
}

void RmlUiRhiRenderer::SetTransform(const Rml::Matrix4f* transform) {
    if (!transform) {
        current_transform_ = Mat4(1.0f);
        return;
    }
    std::memcpy(glm::value_ptr(current_transform_), transform->data(), sizeof(f32) * 16u);
}

Result<void> RmlUiRhiRenderer::ensure_gpu_init(rhi::IRhiDevice& device) {
    if (gpu_initialized_) return {};
    const auto shader_path = find_ui_shader_path(shader_root_);
    if (shader_path.empty()) {
        return make_error(ErrorCode::NotFound, "Could not locate shaders/ui/rmlui_msdf.slang.");
    }
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());

    const std::string utf8_path = path_to_utf8(shader_path);
    auto vs_c = (*compiler)->compile({.source_path = utf8_path, .entry_point = "vs_main", .target = asset::ShaderTarget::SpirV});
    if (!vs_c) return std::unexpected(vs_c.error());
    auto fs_c = (*compiler)->compile({.source_path = utf8_path, .entry_point = "fs_main", .target = asset::ShaderTarget::SpirV});
    if (!fs_c) return std::unexpected(fs_c.error());

    auto vs = device.create_shader({.stage = rhi::ShaderStage::Vertex, .spirv = std::move(vs_c->bytecode), .entry_point = "main", .debug_name = "rmlui_vs"});
    if (!vs) return std::unexpected(vs.error());
    vs_shader_ = *vs;

    auto fs = device.create_shader({.stage = rhi::ShaderStage::Fragment, .spirv = std::move(fs_c->bytecode), .entry_point = "main", .debug_name = "rmlui_fs"});
    if (!fs) { destroy_gpu(device); return std::unexpected(fs.error()); }
    fs_shader_ = *fs;

    auto smp = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "rmlui_linear",
    });
    if (!smp) { destroy_gpu(device); return std::unexpected(smp.error()); }
    sampler_ = *smp;

    auto white = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM, .debug_name = "rmlui_white"});
    if (!white) { destroy_gpu(device); return std::unexpected(white.error()); }
    const std::array<u8, 4> px{255, 255, 255, 255};
    if (auto up = device.upload_texture(*white, px); !up) {
        device.destroy_texture(*white);
        destroy_gpu(device);
        return up;
    }
    white_texture_ = *white;

    auto cl = device.create_command_list();
    if (!cl) { destroy_gpu(device); return std::unexpected(cl.error()); }
    cmd_list_ = std::move(*cl);
    gpu_initialized_ = true;
    return {};
}

Result<rhi::PipelineHandle> RmlUiRhiRenderer::get_or_create_pipeline(rhi::IRhiDevice& device, rhi::Format fmt) {
    const u32 key = static_cast<u32>(fmt);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) return it->second;

    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_shader = vs_shader_;
    desc.fragment_shader = fs_shader_;
    desc.vertex_stride_bytes = static_cast<u32>(sizeof(Rml::Vertex));
    desc.vertex_attributes = {
        {.semantic_name = "POSITION", .format = rhi::Format::RG32_FLOAT, .offset_bytes = static_cast<u32>(offsetof(Rml::Vertex, position)), .buffer_slot = 0},
        {.semantic_name = "COLOR", .format = rhi::Format::RGBA8_UNORM, .offset_bytes = static_cast<u32>(offsetof(Rml::Vertex, colour)), .buffer_slot = 0},
        {.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT, .offset_bytes = static_cast<u32>(offsetof(Rml::Vertex, tex_coord)), .buffer_slot = 0},
    };
    desc.bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .kind = rhi::BindingKind::Sampler},
    };
    desc.color_formats = {fmt};
    desc.depth_format = rhi::Format::Unknown;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.cull_back = false;
    desc.blend_enable = true;
    desc.blend_equation = rhi::BlendEquation::Premultiplied;
    desc.debug_name = "rmlui_msdf_pipeline";

    auto pipe = device.create_graphics_pipeline(desc);
    if (!pipe) return std::unexpected(pipe.error());
    pipelines_.emplace(key, *pipe);
    return *pipe;
}

Result<void> RmlUiRhiRenderer::ensure_slot_buffer(rhi::IRhiDevice& device,
                                                  rhi::BufferHandle& handle,
                                                  u64& capacity,
                                                  u64 required_bytes,
                                                  u64 last_epoch,
                                                  bool is_vb,
                                                  bool is_ib,
                                                  bool is_ubo,
                                                  const char* name) {
    if (handle.is_valid() && capacity >= required_bytes) return {};
    if (handle.is_valid()) {
        retired_buffers_.push_back({.handle = handle, .retire_after_epoch = last_epoch});
        handle = {};
        capacity = 0;
    }
    const u64 min_bytes = is_ubo ? (kUboSliceAlignment * 32u) : 4096u;
    const u64 alloc_bytes = (std::max)(min_bytes, required_bytes + required_bytes / 2u);
    auto buf = device.create_buffer({
        .size_bytes = alloc_bytes,
        .vertex_buffer = is_vb,
        .index_buffer = is_ib,
        .uniform_buffer = is_ubo,
        .debug_name = name,
    });
    if (!buf) return std::unexpected(buf.error());
    handle = *buf;
    capacity = alloc_bytes;
    return {};
}

void RmlUiRhiRenderer::collect_retired(rhi::IRhiDevice& device) {
    const u64 completed = device.completed_submission_count();
    std::erase_if(retired_buffers_, [&](const RetiredBuffer& b) {
        if (b.retire_after_epoch <= completed) {
            if (b.handle.is_valid()) device.destroy_buffer(b.handle);
            return true;
        }
        return false;
    });
    if (!pending_destroy_textures_.empty()) {
        device.wait_idle();
        for (const auto h : pending_destroy_textures_) {
            if (h.is_valid()) device.destroy_texture(h);
        }
        pending_destroy_textures_.clear();
    }
}

Result<void> RmlUiRhiRenderer::begin_frame(rhi::IRhiDevice& device,
                                           rhi::TextureHandle target,
                                           rhi::Format target_format,
                                           u32 width,
                                           u32 height) {
    if (auto init = ensure_gpu_init(device); !init) return init;
    collect_retired(device);
    active_target_ = target;
    active_format_ = target_format;
    active_width_ = (std::max)(1u, width);
    active_height_ = (std::max)(1u, height);
    scissor_enabled_ = false;
    current_transform_ = Mat4(1.0f);
    frame_draws_.clear();
    return {};
}

Result<RmlRenderStats> RmlUiRhiRenderer::end_frame(rhi::IRhiDevice& device) {
    RmlRenderStats stats{};
    if (frame_draws_.empty()) return stats;

    auto pipe_res = get_or_create_pipeline(device, active_format_);
    if (!pipe_res) return std::unexpected(pipe_res.error());

    // Upload any new/dirty textures before recording the pass.
    for (auto& [id, tex] : textures_) {
        if (!tex.dirty && tex.gpu.is_valid()) continue;
        if (tex.gpu.is_valid()) {
            device.wait_idle();
            device.destroy_texture(tex.gpu);
            tex.gpu = {};
        }
        auto gpu = device.create_texture({
            .width = tex.width,
            .height = tex.height,
            .format = rhi::Format::RGBA8_UNORM,
            .debug_name = tex.kind == TexKind::Msdf ? "rmlui_msdf_atlas" : "rmlui_tex",
        });
        if (!gpu) return std::unexpected(gpu.error());
        if (auto up = device.upload_texture(*gpu, tex.rgba); !up) {
            device.destroy_texture(*gpu);
            return std::unexpected(up.error());
        }
        tex.gpu = *gpu;
        tex.dirty = false;
    }

    const u32 slot_idx = slot_cursor_;
    slot_cursor_ = (slot_cursor_ + 1u) % kFrameSlots;
    FrameSlot& slot = slots_[slot_idx];
    if (slot.last_epoch > device.completed_submission_count()) {
        device.wait_idle();
        collect_retired(device);
    }

    struct DrawRec {
        rhi::TextureHandle tex;
        u64 ubo_offset = 0;
        u32 index_count = 0;
        u32 first_index = 0;
        i32 vertex_offset = 0;
    };

    const Mat4 ortho = make_ui_ortho(static_cast<f32>(active_width_), static_cast<f32>(active_height_));
    std::vector<Rml::Vertex> verts;
    std::vector<u32> idxs;
    std::vector<u8> ubo_bytes;
    std::vector<DrawRec> recs;
    recs.reserve(frame_draws_.size());

    for (const FrameDraw& d : frame_draws_) {
        const auto git = geometries_.find(static_cast<u64>(d.geom));
        if (git == geometries_.end()) continue;
        const CpuGeometry& g = git->second;
        if (g.vertices.empty() || g.indices.empty()) continue;

        const i32 vtx_off = static_cast<i32>(verts.size());
        const u32 idx_off = static_cast<u32>(idxs.size());
        verts.insert(verts.end(), g.vertices.begin(), g.vertices.end());
        idxs.insert(idxs.end(), g.indices.begin(), g.indices.end());

        rhi::TextureHandle gpu_tex = white_texture_;
        f32 mode = 0.0f;
        f32 px_range = 4.0f;
        f32 tw = 1.0f;
        f32 th = 1.0f;
        if (d.tex != 0) {
            if (const auto tit = textures_.find(static_cast<u64>(d.tex)); tit != textures_.end() && tit->second.gpu.is_valid()) {
                gpu_tex = tit->second.gpu;
                mode = tit->second.kind == TexKind::Msdf ? 2.0f : 1.0f;
                px_range = tit->second.px_range;
                tw = static_cast<f32>(tit->second.width);
                th = static_cast<f32>(tit->second.height);
            }
        }

        const u64 ubo_off = static_cast<u64>(recs.size()) * kUboSliceAlignment;
        ubo_bytes.resize(static_cast<usize>(ubo_off + kUboSliceAlignment), 0u);
        UiDrawConstants c{};
        const Mat4 mvp = ortho * d.transform;
        std::memcpy(c.mvp.data(), glm::value_ptr(mvp), sizeof(c.mvp));
        c.translation = {d.translation[0], d.translation[1], 0.0f, 0.0f};
        c.clip_rect = d.clip_rect;
        c.msdf_params = {mode, px_range, tw, th};
        std::memcpy(ubo_bytes.data() + ubo_off, &c, sizeof(c));

        recs.push_back({
            .tex = gpu_tex,
            .ubo_offset = ubo_off,
            .index_count = static_cast<u32>(g.indices.size()),
            .first_index = idx_off,
            .vertex_offset = vtx_off,
        });
    }

    if (recs.empty()) return stats;

    const u64 vb_bytes = static_cast<u64>(verts.size()) * sizeof(Rml::Vertex);
    const u64 ib_bytes = static_cast<u64>(idxs.size()) * sizeof(u32);
    const u64 ub_bytes = static_cast<u64>(ubo_bytes.size());

    if (auto r = ensure_slot_buffer(device, slot.vb, slot.vb_cap, vb_bytes, slot.last_epoch, true, false, false, "rmlui_vb"); !r) return std::unexpected(r.error());
    if (auto r = ensure_slot_buffer(device, slot.ib, slot.ib_cap, ib_bytes, slot.last_epoch, false, true, false, "rmlui_ib"); !r) return std::unexpected(r.error());
    if (auto r = ensure_slot_buffer(device, slot.ubo, slot.ubo_cap, ub_bytes, slot.last_epoch, false, false, true, "rmlui_ubo"); !r) return std::unexpected(r.error());

    if (auto r = device.upload_buffer(slot.vb, std::span<const u8>(reinterpret_cast<const u8*>(verts.data()), static_cast<usize>(vb_bytes))); !r) return std::unexpected(r.error());
    if (auto r = device.upload_buffer(slot.ib, std::span<const u8>(reinterpret_cast<const u8*>(idxs.data()), static_cast<usize>(ib_bytes))); !r) return std::unexpected(r.error());
    if (auto r = device.upload_buffer(slot.ubo, ubo_bytes); !r) return std::unexpected(r.error());

    cmd_list_->begin();
    cmd_list_->begin_render_pass({
        .color_targets = {active_target_},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = false}},
        .width = active_width_,
        .height = active_height_,
        .debug_name = "rmlui_overlay",
    });
    cmd_list_->set_pipeline(*pipe_res);
    cmd_list_->set_vertex_buffer(0, slot.vb, 0);
    cmd_list_->set_index_buffer(slot.ib, 0, true);
    cmd_list_->set_sampler(0, 2, sampler_);

    for (const DrawRec& r : recs) {
        cmd_list_->set_uniform_buffer(0, 0, slot.ubo, r.ubo_offset, kUboSliceAlignment);
        cmd_list_->set_texture(0, 1, r.tex);
        cmd_list_->draw_indexed({
            .index_count = r.index_count,
            .instance_count = 1,
            .first_index = r.first_index,
            .vertex_offset = r.vertex_offset,
            .first_instance = 0,
        });
    }
    cmd_list_->end_render_pass();
    cmd_list_->end();

    if (auto sub = device.submit(*cmd_list_); !sub) return std::unexpected(sub.error());
    slot.last_epoch = device.last_submission_id();

    stats.draw_calls = static_cast<u32>(recs.size());
    stats.vertices = static_cast<u32>(verts.size());
    stats.indices = static_cast<u32>(idxs.size());
    return stats;
}

void RmlUiRhiRenderer::destroy_gpu(rhi::IRhiDevice& device) {
    if (!gpu_initialized_ && textures_.empty() && pending_destroy_textures_.empty()) return;
    device.wait_idle();
    cmd_list_.reset();

    for (const auto& b : retired_buffers_) {
        if (b.handle.is_valid()) device.destroy_buffer(b.handle);
    }
    retired_buffers_.clear();
    for (const auto h : pending_destroy_textures_) {
        if (h.is_valid()) device.destroy_texture(h);
    }
    pending_destroy_textures_.clear();

    for (auto& [_, tex] : textures_) {
        if (tex.gpu.is_valid()) {
            device.destroy_texture(tex.gpu);
            tex.gpu = {};
            tex.dirty = true;
        }
    }
    for (auto& slot : slots_) {
        if (slot.vb.is_valid()) device.destroy_buffer(slot.vb);
        if (slot.ib.is_valid()) device.destroy_buffer(slot.ib);
        if (slot.ubo.is_valid()) device.destroy_buffer(slot.ubo);
        slot = {};
    }
    for (auto& [_, p] : pipelines_) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    pipelines_.clear();
    if (white_texture_.is_valid()) { device.destroy_texture(white_texture_); white_texture_ = {}; }
    if (sampler_.is_valid()) { device.destroy_sampler(sampler_); sampler_ = {}; }
    if (fs_shader_.is_valid()) { device.destroy_shader(fs_shader_); fs_shader_ = {}; }
    if (vs_shader_.is_valid()) { device.destroy_shader(vs_shader_); vs_shader_ = {}; }
    gpu_initialized_ = false;
}

} // namespace yr::ui::detail
