#include "yunreal/editor/imgui_rhi_renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <span>
#include <vector>

namespace yr::editor {

namespace {

struct alignas(16) ImGuiDrawConstants {
    std::array<f32, 16> ortho_proj{};
    std::array<f32, 4> clip_rect{0.0f, 0.0f, 0.0f, 0.0f};
    u32 texture_mode = 0;
    std::array<f32, 3> pad{0.0f, 0.0f, 0.0f};
};

static_assert(sizeof(ImGuiDrawConstants) <= ImGuiRhiRenderer::kUboSliceAlignment,
              "ImGuiDrawConstants must fit within one 256-byte aligned UBO slice.");
static_assert(sizeof(ImDrawVert) == 20, "Unexpected ImDrawVert layout.");
static_assert(offsetof(ImDrawVert, pos) == 0, "Unexpected ImDrawVert::pos offset.");
static_assert(offsetof(ImDrawVert, uv) == 8, "Unexpected ImDrawVert::uv offset.");
static_assert(offsetof(ImDrawVert, col) == 16, "Unexpected ImDrawVert::col offset.");

[[nodiscard]] std::array<f32, 16> make_imgui_ortho(f32 left, f32 right, f32 top, f32 bottom) {
    const f32 rl = (std::abs(right - left) > 1e-4f) ? (right - left) : 1.0f;
    const f32 tb = (std::abs(top - bottom) > 1e-4f) ? (top - bottom) : -1.0f;

    // Column-major matrix matching NVRHI Vulkan Y-up NDC (y=top -> +1, y=bottom -> -1).
    Mat4 ortho(1.0f);
    ortho[0] = Vec4(2.0f / rl, 0.0f, 0.0f, 0.0f);
    ortho[1] = Vec4(0.0f, 2.0f / tb, 0.0f, 0.0f);
    ortho[2] = Vec4(0.0f, 0.0f, 0.5f, 0.0f);
    ortho[3] = Vec4((right + left) / -rl, (top + bottom) / -tb, 0.5f, 1.0f);

    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(ortho), sizeof(out));
    return out;
}

} // namespace

Result<void> ImGuiRhiRenderer::ensure_slot_buffer(rhi::IRhiDevice& device,
                                                  rhi::BufferHandle& handle,
                                                  u64& capacity,
                                                  u64 required_bytes,
                                                  u64 last_epoch,
                                                  bool is_vertex,
                                                  bool is_index,
                                                  bool is_uniform,
                                                  const char* debug_name) {
    if (handle.is_valid() && capacity >= required_bytes) {
        return {};
    }

    if (handle.is_valid()) {
        retired_buffers_.push_back(RetiredBuffer{
            .handle = handle,
            .retire_after_epoch = last_epoch,
        });
        handle = rhi::BufferHandle{};
        capacity = 0;
    }

    const u64 min_bytes = is_uniform ? (kUboSliceAlignment * 32u) : 4096u;
    const u64 alloc_bytes = (std::max)(min_bytes, required_bytes + required_bytes / 2u);
    auto buf_res = device.create_buffer({
        .size_bytes = alloc_bytes,
        .vertex_buffer = is_vertex,
        .index_buffer = is_index,
        .uniform_buffer = is_uniform,
        .debug_name = debug_name,
    });
    if (!buf_res) {
        return std::unexpected(buf_res.error());
    }
    handle = *buf_res;
    capacity = alloc_bytes;
    return {};
}

Result<ImGuiRenderStats> ImGuiRhiRenderer::render_frame(
    rhi::IRhiDevice& device,
    rhi::TextureHandle target,
    rhi::Format target_format,
    u32 target_width,
    u32 target_height,
    const ImDrawData* draw_data,
    const rhi::ClearColor& clear_color) {
    if (!initialized_ || !cmd_list_) {
        return make_error(ErrorCode::InvalidArgument, "ImGuiRhiRenderer is not initialized.");
    }
    if (!target.is_valid() || target_width == 0 || target_height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Invalid render target for ImGuiRhiRenderer.");
    }

    collect_retired_buffers(device);
    collect_retired_textures(device);

    auto pipe_res = get_or_create_pipeline(device, target_format);
    if (!pipe_res) {
        return std::unexpected(pipe_res.error());
    }

    const u32 slot_idx = slot_cursor_;
    slot_cursor_ = (slot_cursor_ + 1u) % kFrameSlots;
    FrameSlot& slot = slots_[slot_idx];
    if (slot.last_submit_epoch > device.completed_submission_count()) {
        device.wait_idle();
        collect_retired_buffers(device);
    }

    ImGuiRenderStats stats{.frame_slot = slot_idx};
    std::vector<DrawCommandRecord> records;
    std::vector<u8> vertex_bytes;
    std::vector<u8> index_bytes;
    std::vector<u8> ubo_bytes;

    if (draw_data && draw_data->TotalVtxCount > 0 && draw_data->TotalIdxCount > 0) {
        const f32 disp_x = draw_data->DisplayPos.x;
        const f32 disp_y = draw_data->DisplayPos.y;
        const f32 disp_w = draw_data->DisplaySize.x;
        const f32 disp_h = draw_data->DisplaySize.y;
        const f32 scale_x = draw_data->FramebufferScale.x;
        const f32 scale_y = draw_data->FramebufferScale.y;

        if (disp_w > 0.0f && disp_h > 0.0f) {
            const auto ortho = make_imgui_ortho(disp_x, disp_x + disp_w, disp_y, disp_y + disp_h);

            vertex_bytes.resize(static_cast<usize>(draw_data->TotalVtxCount) * sizeof(ImDrawVert));
            index_bytes.resize(static_cast<usize>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx));

            u32 global_vtx_offset = 0;
            u32 global_idx_offset = 0;

            for (int n = 0; n < draw_data->CmdListsCount; ++n) {
                const ImDrawList* cmd_list = draw_data->CmdLists[n];
                if (!cmd_list) {
                    continue;
                }
                if (cmd_list->VtxBuffer.Size > 0) {
                    const usize bytes =
                        static_cast<usize>(cmd_list->VtxBuffer.Size) * sizeof(ImDrawVert);
                    std::memcpy(vertex_bytes.data() +
                                    static_cast<usize>(global_vtx_offset) * sizeof(ImDrawVert),
                                cmd_list->VtxBuffer.Data,
                                bytes);
                }
                if (cmd_list->IdxBuffer.Size > 0) {
                    const usize bytes =
                        static_cast<usize>(cmd_list->IdxBuffer.Size) * sizeof(ImDrawIdx);
                    std::memcpy(index_bytes.data() +
                                    static_cast<usize>(global_idx_offset) * sizeof(ImDrawIdx),
                                cmd_list->IdxBuffer.Data,
                                bytes);
                }

                for (int cmd_i = 0; cmd_i < cmd_list->CmdBuffer.Size; ++cmd_i) {
                    const ImDrawCmd& pcmd = cmd_list->CmdBuffer[cmd_i];
                    if (pcmd.UserCallback != nullptr) {
                        // Deferred to the recording loop so callbacks run in draw order.
                        if (pcmd.UserCallback != ImDrawCallback_ResetRenderState) {
                            records.push_back(DrawCommandRecord{.callback_list = cmd_list,
                                                                .callback_cmd = &pcmd});
                        }
                        continue;
                    }
                    if (pcmd.ElemCount == 0u) {
                        continue;
                    }

                    const f32 clip_min_x = (std::max)(0.0f, (pcmd.ClipRect.x - disp_x) * scale_x);
                    const f32 clip_min_y = (std::max)(0.0f, (pcmd.ClipRect.y - disp_y) * scale_y);
                    const f32 clip_max_x = (std::min)(
                        static_cast<f32>(target_width), (pcmd.ClipRect.z - disp_x) * scale_x);
                    const f32 clip_max_y = (std::min)(
                        static_cast<f32>(target_height), (pcmd.ClipRect.w - disp_y) * scale_y);
                    if (clip_max_x <= clip_min_x || clip_max_y <= clip_min_y) {
                        continue;
                    }

                    rhi::TextureHandle tex = decode_texture_id(pcmd.GetTexID());
                    if (!tex.is_valid()) {
                        tex = font_texture_;
                    }

                    const u64 ubo_offset = static_cast<u64>(records.size()) * kUboSliceAlignment;
                    ubo_bytes.resize(static_cast<usize>(ubo_offset + kUboSliceAlignment), 0u);

                    ImGuiDrawConstants constants{};
                    constants.ortho_proj = ortho;
                    constants.clip_rect = {clip_min_x, clip_min_y, clip_max_x, clip_max_y};
                    constants.texture_mode = static_cast<u32>(resolve_texture_mode(tex));
                    std::memcpy(ubo_bytes.data() + ubo_offset, &constants, sizeof(constants));

                    records.push_back(DrawCommandRecord{
                        .texture = tex,
                        .ubo_offset_bytes = ubo_offset,
                        .index_count = pcmd.ElemCount,
                        .first_index = global_idx_offset + pcmd.IdxOffset,
                        .vertex_offset = static_cast<i32>(global_vtx_offset + pcmd.VtxOffset),
                    });
                }

                global_vtx_offset += static_cast<u32>(cmd_list->VtxBuffer.Size);
                global_idx_offset += static_cast<u32>(cmd_list->IdxBuffer.Size);
            }

            stats.vertex_count = global_vtx_offset;
            stats.index_count = global_idx_offset;
            stats.draw_calls = static_cast<u32>(std::ranges::count_if(
                records, [](const DrawCommandRecord& r) { return r.callback_cmd == nullptr; }));
        }
    }

    if (!records.empty()) {
        if (auto r = ensure_slot_buffer(device, slot.vertex_buffer, slot.vertex_capacity_bytes,
                                        vertex_bytes.size(), slot.last_submit_epoch, true, false,
                                        false, "imgui_vb");
            !r) {
            return std::unexpected(r.error());
        }
        if (auto r = ensure_slot_buffer(device, slot.index_buffer, slot.index_capacity_bytes,
                                        index_bytes.size(), slot.last_submit_epoch, false, true,
                                        false, "imgui_ib");
            !r) {
            return std::unexpected(r.error());
        }
        if (auto r = ensure_slot_buffer(device, slot.uniform_buffer, slot.uniform_capacity_bytes,
                                        ubo_bytes.size(), slot.last_submit_epoch, false, false,
                                        true, "imgui_ubo");
            !r) {
            return std::unexpected(r.error());
        }

        if (auto r = device.upload_buffer(slot.vertex_buffer, vertex_bytes); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = device.upload_buffer(slot.index_buffer, index_bytes); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = device.upload_buffer(slot.uniform_buffer, ubo_bytes); !r) {
            return std::unexpected(r.error());
        }
    }

    rhi::IRhiCommandList& cmd = *cmd_list_;
    cmd.begin();
    cmd.begin_render_pass({
        .color_targets = {target},
        .clear_colors = {clear_color},
        .width = target_width,
        .height = target_height,
        .debug_name = "ImGuiOverlay",
    });

    if (!records.empty()) {
        cmd.set_pipeline(*pipe_res);
        cmd.set_vertex_buffer(0, slot.vertex_buffer, 0);
        cmd.set_index_buffer(slot.index_buffer, 0, sizeof(ImDrawIdx) == 4);
        cmd.set_sampler(0, 2, sampler_);

        for (const auto& rec : records) {
            if (rec.callback_cmd != nullptr) {
                rec.callback_cmd->UserCallback(rec.callback_list, rec.callback_cmd);
                continue;
            }
            cmd.set_uniform_buffer(0, 0, slot.uniform_buffer, rec.ubo_offset_bytes,
                                   kUboSliceAlignment);
            cmd.set_texture(0, 1, rec.texture);
            cmd.draw_indexed({
                .index_count = rec.index_count,
                .instance_count = 1,
                .first_index = rec.first_index,
                .vertex_offset = rec.vertex_offset,
                .first_instance = 0,
            });
        }
    }

    cmd.end_render_pass();
    cmd.end();

    if (auto sub = device.submit(cmd); !sub) {
        return std::unexpected(sub.error());
    }
    slot.last_submit_epoch = device.completed_submission_count();
    return stats;
}

} // namespace yr::editor
