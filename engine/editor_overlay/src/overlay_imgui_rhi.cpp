#include "overlay_imgui_rhi.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <span>
#include <string>
#include <system_error>

namespace yr::editor_overlay::detail {

namespace {

struct alignas(16) ImGuiConstants {
    std::array<f32, 16> ortho_proj{};
    std::array<f32, 4> clip_rect{0, 0, 0, 0};
    u32 texture_mode = 0;
    std::array<f32, 3> pad{0, 0, 0};
};

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::filesystem::path find_imgui_shader(const std::filesystem::path& shader_root) {
    std::error_code ec;
    if (!shader_root.empty()) {
        const auto d = shader_root / "editor" / "imgui.slang";
        if (std::filesystem::is_regular_file(d, ec) && !ec) return d.lexically_normal();
        const auto f = shader_root / "imgui.slang";
        if (std::filesystem::is_regular_file(f, ec) && !ec) return f.lexically_normal();
    }
    const std::filesystem::path rel = std::filesystem::path("shaders") / "editor" / "imgui.slang";
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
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

[[nodiscard]] ImTextureID encode_tex(rhi::TextureHandle h) noexcept {
    if (!h.is_valid()) return static_cast<ImTextureID>(0);
    return static_cast<ImTextureID>((static_cast<u64>(h.generation) << 32u) |
                                    static_cast<u64>(h.index + 1u));
}

[[nodiscard]] rhi::TextureHandle decode_tex(ImTextureID id) noexcept {
    const u64 packed = static_cast<u64>(id);
    const u32 idx = static_cast<u32>(packed & 0xFFFFFFFFull);
    if (idx == 0u) return {};
    return rhi::TextureHandle{.index = idx - 1u, .generation = static_cast<u32>(packed >> 32u)};
}

[[nodiscard]] std::array<f32, 16> make_ortho(f32 l, f32 r, f32 t, f32 b) noexcept {
    const f32 rl = (std::abs(r - l) > 1e-4f) ? (r - l) : 1.0f;
    const f32 tb = (std::abs(t - b) > 1e-4f) ? (t - b) : -1.0f;
    Mat4 m(1.0f);
    m[0] = Vec4(2.0f / rl, 0, 0, 0);
    m[1] = Vec4(0, 2.0f / tb, 0, 0);
    m[2] = Vec4(0, 0, 0.5f, 0);
    m[3] = Vec4((r + l) / -rl, (t + b) / -tb, 0.5f, 1.0f);
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

} // namespace

Result<void> OverlayImGuiRhi::initialize(rhi::IRhiDevice& device,
                                         const std::filesystem::path& shader_root) {
    if (initialized_) destroy(device);

    const auto shader_path = find_imgui_shader(shader_root);
    if (shader_path.empty()) {
        return make_error(ErrorCode::NotFound, "Could not locate shaders/editor/imgui.slang.");
    }
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());

    const std::string utf8 = path_to_utf8(shader_path);
    auto vs_c = (*compiler)->compile({.source_path = utf8, .entry_point = "vs_main", .target = asset::ShaderTarget::SpirV});
    if (!vs_c) return std::unexpected(vs_c.error());
    auto fs_c = (*compiler)->compile({.source_path = utf8, .entry_point = "fs_main", .target = asset::ShaderTarget::SpirV});
    if (!fs_c) return std::unexpected(fs_c.error());

    auto vs_r = device.create_shader({.stage = rhi::ShaderStage::Vertex, .spirv = std::move(vs_c->bytecode), .entry_point = "main", .debug_name = "overlay_imgui_vs"});
    if (!vs_r) { destroy(device); return std::unexpected(vs_r.error()); }
    vs_ = *vs_r;

    auto fs_r = device.create_shader({.stage = rhi::ShaderStage::Fragment, .spirv = std::move(fs_c->bytecode), .entry_point = "main", .debug_name = "overlay_imgui_fs"});
    if (!fs_r) { destroy(device); return std::unexpected(fs_r.error()); }
    fs_ = *fs_r;

    auto samp_r = device.create_sampler({
        .min_filter = rhi::FilterMode::Linear,
        .mag_filter = rhi::FilterMode::Linear,
        .mip_filter = rhi::FilterMode::Linear,
        .address_u = rhi::AddressMode::ClampToEdge,
        .address_v = rhi::AddressMode::ClampToEdge,
        .address_w = rhi::AddressMode::ClampToEdge,
        .debug_name = "overlay_imgui_sampler",
    });
    if (!samp_r) { destroy(device); return std::unexpected(samp_r.error()); }
    sampler_ = *samp_r;

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "yunreal_overlay_rhi";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;

    auto cmd_r = device.create_command_list();
    if (!cmd_r) { destroy(device); return std::unexpected(cmd_r.error()); }
    cmd_ = std::move(*cmd_r);

    initialized_ = true;
    return {};
}

void OverlayImGuiRhi::destroy(rhi::IRhiDevice& device) {
    device.wait_idle();
    cmd_.reset();
    for (auto& r : retired_) {
        if (r.handle.is_valid()) device.destroy_buffer(r.handle);
    }
    retired_.clear();
    for (auto& s : slots_) {
        if (s.ubo.is_valid()) device.destroy_buffer(s.ubo);
        if (s.ib.is_valid()) device.destroy_buffer(s.ib);
        if (s.vb.is_valid()) device.destroy_buffer(s.vb);
        s = FrameSlot{};
    }
    for (auto& [k, p] : pipelines_) {
        (void)k;
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    pipelines_.clear();
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
        if (const auto h = decode_tex(tex->TexID); h.is_valid()) device.destroy_texture(h);
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
    }
    if (sampler_.is_valid()) { device.destroy_sampler(sampler_); sampler_ = {}; }
    if (fs_.is_valid()) { device.destroy_shader(fs_); fs_ = {}; }
    if (vs_.is_valid()) { device.destroy_shader(vs_); vs_ = {}; }
    initialized_ = false;
}

Result<void> OverlayImGuiRhi::update_texture(rhi::IRhiDevice& device, ImTextureData& tex) {
    if (tex.Status == ImTextureStatus_WantDestroy) {
        if (tex.UnusedFrames == 0) return {}; // still referenced by this frame's draw lists
        if (const auto h = decode_tex(tex.TexID); h.is_valid()) device.destroy_texture(h);
        tex.SetTexID(ImTextureID_Invalid);
        tex.SetStatus(ImTextureStatus_Destroyed);
        return {};
    }
    if (tex.Status != ImTextureStatus_WantCreate && tex.Status != ImTextureStatus_WantUpdates) return {};
    if (tex.Format != ImTextureFormat_RGBA32) {
        return make_error(ErrorCode::UnsupportedFeature, "ImGui font texture is not RGBA32.");
    }
    if (tex.Status == ImTextureStatus_WantCreate) {
        auto created = device.create_texture({
            .width = static_cast<u32>(tex.Width),
            .height = static_cast<u32>(tex.Height),
            .format = rhi::Format::RGBA8_UNORM,
            .render_target = false,
            .debug_name = "overlay_imgui_font",
        });
        if (!created) return std::unexpected(created.error());
        tex.SetTexID(encode_tex(*created));
    }
    // The whole texture: it starts at 512x128 and only changes on frames that show a new glyph.
    const std::span<const u8> pixels(static_cast<const u8*>(tex.GetPixels()), static_cast<usize>(tex.GetSizeInBytes()));
    if (auto r = device.upload_texture(decode_tex(tex.TexID), pixels); !r) return r;
    tex.SetStatus(ImTextureStatus_OK);
    return {};
}

void OverlayImGuiRhi::collect_retired(rhi::IRhiDevice& device) {
    const u64 done = device.completed_submission_count();
    auto it = retired_.begin();
    while (it != retired_.end()) {
        if (it->retire_after <= done) {
            if (it->handle.is_valid()) device.destroy_buffer(it->handle);
            it = retired_.erase(it);
        } else {
            ++it;
        }
    }
}

Result<rhi::PipelineHandle> OverlayImGuiRhi::get_pipeline(rhi::IRhiDevice& device, rhi::Format fmt) {
    const u32 key = static_cast<u32>(fmt);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) return it->second;

    rhi::GraphicsPipelineDesc desc{};
    desc.vertex_shader = vs_;
    desc.fragment_shader = fs_;
    desc.vertex_stride_bytes = sizeof(ImDrawVert);
    desc.vertex_attributes = {
        {.semantic_name = "POSITION", .format = rhi::Format::RG32_FLOAT, .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, pos)), .buffer_slot = 0},
        {.semantic_name = "TEXCOORD", .format = rhi::Format::RG32_FLOAT, .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, uv)), .buffer_slot = 0},
        {.semantic_name = "COLOR", .format = rhi::Format::RGBA8_UNORM, .offset_bytes = static_cast<u32>(offsetof(ImDrawVert, col)), .buffer_slot = 0},
    };
    desc.bindings = {
        {.set = 0, .binding = 0, .is_texture = false, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .is_texture = false, .kind = rhi::BindingKind::Sampler},
    };
    desc.color_formats = {fmt};
    desc.depth_format = rhi::Format::Unknown;
    desc.depth_test = false;
    desc.depth_write = false;
    desc.cull_back = false;
    desc.blend_enable = true;
    desc.blend_equation = rhi::BlendEquation::Alpha;
    desc.debug_name = "overlay_imgui_pso";

    auto pipe = device.create_graphics_pipeline(desc);
    if (!pipe) return std::unexpected(pipe.error());
    pipelines_.emplace(key, *pipe);
    return *pipe;
}

Result<void> OverlayImGuiRhi::ensure_buffer(rhi::IRhiDevice& device, rhi::BufferHandle& handle,
                                            u64& cap, u64 needed, u64 last_epoch,
                                            bool vb, bool ib, bool ubo, const char* name) {
    if (handle.is_valid() && cap >= needed) return {};
    if (handle.is_valid()) {
        retired_.push_back({.handle = handle, .retire_after = last_epoch});
        handle = {};
        cap = 0;
    }
    const u64 alloc = (std::max)(ubo ? (kUboSliceAlignment * 32u) : u64{4096}, needed + needed / 2u);
    auto b = device.create_buffer({.size_bytes = alloc, .vertex_buffer = vb, .index_buffer = ib, .uniform_buffer = ubo, .debug_name = name});
    if (!b) return std::unexpected(b.error());
    handle = *b;
    cap = alloc;
    return {};
}

Result<OverlayImGuiStats> OverlayImGuiRhi::render(rhi::IRhiDevice& device,
                                                  rhi::TextureHandle target,
                                                  rhi::Format target_format,
                                                  u32 width,
                                                  u32 height,
                                                  const ImDrawData* draw_data) {
    OverlayImGuiStats stats{};
    if (initialized_ && draw_data != nullptr && draw_data->Textures != nullptr) {
        for (ImTextureData* tex : *draw_data->Textures) {
            if (auto r = update_texture(device, *tex); !r) return std::unexpected(r.error());
        }
    }
    if (!initialized_ || !cmd_ || !draw_data || draw_data->TotalVtxCount <= 0 || draw_data->TotalIdxCount <= 0) {
        return stats;
    }
    collect_retired(device);

    auto pipe = get_pipeline(device, target_format);
    if (!pipe) return std::unexpected(pipe.error());

    const u32 slot_idx = slot_cursor_;
    slot_cursor_ = (slot_cursor_ + 1u) % kFrameSlots;
    FrameSlot& slot = slots_[slot_idx];
    if (slot.last_epoch > device.completed_submission_count()) {
        device.wait_idle();
        collect_retired(device);
    }

    const f32 dx = draw_data->DisplayPos.x;
    const f32 dy = draw_data->DisplayPos.y;
    const f32 dw = draw_data->DisplaySize.x;
    const f32 dh = draw_data->DisplaySize.y;
    const f32 sx = draw_data->FramebufferScale.x;
    const f32 sy = draw_data->FramebufferScale.y;
    if (dw <= 0.0f || dh <= 0.0f) return stats;

    const auto ortho = make_ortho(dx, dx + dw, dy, dy + dh);
    std::vector<u8> vbytes(static_cast<usize>(draw_data->TotalVtxCount) * sizeof(ImDrawVert));
    std::vector<u8> ibytes(static_cast<usize>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx));
    std::vector<u8> ubytes;

    struct DrawRec {
        rhi::TextureHandle tex{};
        u64 ubo_off = 0;
        u32 idx_count = 0;
        u32 first_idx = 0;
        i32 vtx_off = 0;
    };
    std::vector<DrawRec> recs;

    u32 gvtx = 0, gidx = 0;
    for (int n = 0; n < draw_data->CmdListsCount; ++n) {
        const ImDrawList* cl = draw_data->CmdLists[n];
        if (!cl) continue;
        if (cl->VtxBuffer.Size > 0) {
            std::memcpy(vbytes.data() + static_cast<usize>(gvtx) * sizeof(ImDrawVert),
                        cl->VtxBuffer.Data, static_cast<usize>(cl->VtxBuffer.Size) * sizeof(ImDrawVert));
        }
        if (cl->IdxBuffer.Size > 0) {
            std::memcpy(ibytes.data() + static_cast<usize>(gidx) * sizeof(ImDrawIdx),
                        cl->IdxBuffer.Data, static_cast<usize>(cl->IdxBuffer.Size) * sizeof(ImDrawIdx));
        }
        for (int ci = 0; ci < cl->CmdBuffer.Size; ++ci) {
            const ImDrawCmd& pcmd = cl->CmdBuffer[ci];
            if (pcmd.UserCallback != nullptr || pcmd.ElemCount == 0u) continue;
            const f32 cminx = (std::max)(0.0f, (pcmd.ClipRect.x - dx) * sx);
            const f32 cminy = (std::max)(0.0f, (pcmd.ClipRect.y - dy) * sy);
            const f32 cmaxx = (std::min)(static_cast<f32>(width), (pcmd.ClipRect.z - dx) * sx);
            const f32 cmaxy = (std::min)(static_cast<f32>(height), (pcmd.ClipRect.w - dy) * sy);
            if (cmaxx <= cminx || cmaxy <= cminy) continue;

            const rhi::TextureHandle tex = decode_tex(pcmd.GetTexID());
            if (!tex.is_valid()) continue;

            const u64 uoff = static_cast<u64>(recs.size()) * kUboSliceAlignment;
            ubytes.resize(static_cast<usize>(uoff + kUboSliceAlignment), 0u);
            ImGuiConstants c{.ortho_proj = ortho, .clip_rect = {cminx, cminy, cmaxx, cmaxy}, .texture_mode = 0u};
            std::memcpy(ubytes.data() + uoff, &c, sizeof(c));

            recs.push_back(DrawRec{
                .tex = tex,
                .ubo_off = uoff,
                .idx_count = pcmd.ElemCount,
                .first_idx = gidx + pcmd.IdxOffset,
                .vtx_off = static_cast<i32>(gvtx + pcmd.VtxOffset),
            });
        }
        gvtx += static_cast<u32>(cl->VtxBuffer.Size);
        gidx += static_cast<u32>(cl->IdxBuffer.Size);
    }

    if (recs.empty()) return stats;
    if (auto r = ensure_buffer(device, slot.vb, slot.vb_cap, vbytes.size(), slot.last_epoch, true, false, false, "overlay_vb"); !r) return std::unexpected(r.error());
    if (auto r = ensure_buffer(device, slot.ib, slot.ib_cap, ibytes.size(), slot.last_epoch, false, true, false, "overlay_ib"); !r) return std::unexpected(r.error());
    if (auto r = ensure_buffer(device, slot.ubo, slot.ubo_cap, ubytes.size(), slot.last_epoch, false, false, true, "overlay_ubo"); !r) return std::unexpected(r.error());
    if (auto r = device.upload_buffer(slot.vb, vbytes); !r) return std::unexpected(r.error());
    if (auto r = device.upload_buffer(slot.ib, ibytes); !r) return std::unexpected(r.error());
    if (auto r = device.upload_buffer(slot.ubo, ubytes); !r) return std::unexpected(r.error());

    rhi::IRhiCommandList& cmd = *cmd_;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {target},
        .clear_colors = {{.rgba = {0, 0, 0, 0}, .should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "EditorOverlayImGui",
    });
    cmd.set_pipeline(*pipe);
    cmd.set_vertex_buffer(0, slot.vb, 0);
    cmd.set_index_buffer(slot.ib, 0, sizeof(ImDrawIdx) == 4);
    cmd.set_sampler(0, 2, sampler_);
    for (const auto& rec : recs) {
        cmd.set_uniform_buffer(0, 0, slot.ubo, rec.ubo_off, kUboSliceAlignment);
        cmd.set_texture(0, 1, rec.tex);
        cmd.draw_indexed({
            .index_count = rec.idx_count,
            .instance_count = 1u,
            .first_index = rec.first_idx,
            .vertex_offset = rec.vtx_off,
            .first_instance = 0u,
        });
    }
    cmd.end_render_pass();
    cmd.end();
    if (auto sub = device.submit(cmd); !sub) return std::unexpected(sub.error());

    slot.last_epoch = device.completed_submission_count();
    stats.vertex_count = gvtx;
    stats.index_count = gidx;
    stats.draw_calls = static_cast<u32>(recs.size());
    return stats;
}

} // namespace yr::editor_overlay::detail
