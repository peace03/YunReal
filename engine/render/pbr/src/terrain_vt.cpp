// ECR-G02 terrain SVT feedback: a 1/8-resolution compute pass turns the depth buffer into the
// virtual-texture page ids the visible terrain needs, copies them into a ring of cpu_readable
// staging buffers and reads completed slots back a few frames later without waiting.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>

namespace yr::render {

Result<void> PbrPipeline::Impl::init_terrain_vt(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                                const std::filesystem::path& shader_dir) {
    auto& t = terrain;
    auto cs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "terrain_vt_feedback.slang", "cs_main",
                                             rhi::ShaderStage::Compute, "pbr_terrain_vt_feedback_cs", desc.reversed_z);
    if (!cs) return std::unexpected(cs.error());
    t.vt_feedback_cs = *cs;
    auto pso = device.create_compute_pipeline({
        .compute_shader = t.vt_feedback_cs,
        .bindings = {{.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                     {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                     {.set = 0, .binding = 2, .kind = rhi::BindingKind::StorageBufferUav}},
        .debug_name = "pbr_terrain_vt_feedback_pso",
    });
    if (!pso) return std::unexpected(pso.error());
    t.vt_feedback_pso = *pso;
    t.vt_seen.assign(static_cast<usize>(terrain_vt::kMaxMips) << 16u, 0u);
    return {};
}

namespace {

void destroy_feedback_buffers(rhi::IRhiDevice& device, pbr_detail::TerrainPassState& t) {
    for (rhi::BufferHandle* b : {&t.vt_feedback_buf, &t.vt_staging[0], &t.vt_staging[1], &t.vt_staging[2]}) {
        if (b->is_valid()) device.destroy_buffer(*b);
        *b = {};
    }
    t.vt_slot_seq = {};
    t.vt_feedback_count = 0;
}

} // namespace

void PbrPipeline::Impl::destroy_terrain_vt(rhi::IRhiDevice& device) {
    auto& t = terrain;
    destroy_feedback_buffers(device, t);
    if (t.vt_feedback_pso.is_valid()) device.destroy_compute_pipeline(t.vt_feedback_pso);
    if (t.vt_feedback_cs.is_valid()) device.destroy_shader(t.vt_feedback_cs);
    t.vt_feedback_pso = {};
    t.vt_feedback_cs = {};
}

Result<void> PbrPipeline::Impl::render_terrain_vt_feedback(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                           const PbrCameraData& camera, rhi::TextureHandle depth) {
    auto& t = terrain;
    if (!t.data || !pbr_detail::terrain_vt_enabled(*t.data) || !t.vt_feedback_pso.is_valid() || !depth.is_valid()) {
        return {};
    }
    const u32 width = std::max(camera.width, 1u);
    const u32 height = std::max(camera.height, 1u);
    const u32 gw = (width + terrain_vt::kFeedbackDownscale - 1u) / terrain_vt::kFeedbackDownscale;
    const u32 gh = (height + terrain_vt::kFeedbackDownscale - 1u) / terrain_vt::kFeedbackDownscale;
    if (gw * gh != t.vt_feedback_count) {
        // Resize: in-flight copies keep their buffers alive through the recorded commands.
        destroy_feedback_buffers(device, t);
        const u64 bytes = static_cast<u64>(gw) * gh * sizeof(u32);
        auto fb = device.create_buffer({.size_bytes = bytes, .storage_buffer = true,
                                        .debug_name = "pbr_terrain_vt_feedback"});
        if (!fb) return std::unexpected(fb.error());
        t.vt_feedback_buf = *fb;
        for (auto& s : t.vt_staging) {
            auto b = device.create_buffer({.size_bytes = bytes, .cpu_readable = true,
                                           .debug_name = "pbr_terrain_vt_feedback_readback"});
            if (!b) return std::unexpected(b.error());
            s = *b;
        }
        t.vt_feedback_count = gw * gh;
    }
    // Free ring slot (all busy = the GPU is 3 frames behind: skip this frame's feedback).
    const auto free_slot = std::find(t.vt_slot_seq.begin(), t.vt_slot_seq.end(), 0u);
    if (free_slot == t.vt_slot_seq.end()) {
        return {};
    }
    const PbrTerrainData& d = *t.data;
    const f32 ex = std::max(static_cast<f32>(d.width - 1u) * d.sample_spacing_m, 1e-3f);
    const f32 ez = std::max(static_cast<f32>(d.depth - 1u) * d.sample_spacing_m, 1e-3f);
    // Rotate the sampled pixel inside each 8 x 8 block so small features are seen over frames.
    const u32 frame = t.vt_frame++;
    const u32 k = (frame * 37u) % 64u;
    const u32 holes = std::min(d.hole_count, PbrTerrainData::kMaxHoles);
    pbr_detail::VtFeedbackConstantsGpu c{
        .inv_view_proj = camera.inv_view_proj,
        .origin_inv_extent = {d.origin[0], d.origin[2], 1.0f / ex, 1.0f / ez},
        .vt_params = {static_cast<f32>(d.vt_pages), static_cast<f32>(d.vt_mip_count), desc.reversed_z ? 1.0f : 0.0f,
                      static_cast<f32>(holes)},
        .dims = {width, height, gw, gh},
        .sample_offset = {k % 8u, k / 8u, pbr_detail::terrain_vt_tint_floor_mip(d), frame & 1u},
    };
    std::copy_n(d.holes.begin(), holes, c.holes.begin());
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    cmd_list.set_compute_pipeline(t.vt_feedback_pso);
    cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
    cmd_list.set_texture(0, 1, depth);
    cmd_list.set_storage_buffer(0, 2, t.vt_feedback_buf, 0, static_cast<u64>(t.vt_feedback_count) * sizeof(u32));
    cmd_list.dispatch((gw + 7u) / 8u, (gh + 7u) / 8u, 1u, "terrain_vt_feedback");
    const usize slot = static_cast<usize>(free_slot - t.vt_slot_seq.begin());
    cmd_list.copy_buffer(t.vt_feedback_buf, t.vt_staging[slot], static_cast<u64>(t.vt_feedback_count) * sizeof(u32));
    *free_slot = t.vt_next_seq++;
    t.vt_slot_recorded_at[slot] = device.last_submission_id();
    t.vt_slot_age[slot] = 0;
    return {};
}

std::vector<u32> PbrPipeline::take_terrain_vt_feedback(rhi::IRhiDevice& device) {
    std::vector<u32> out;
    if (!impl_) return out;
    auto& t = impl_->terrain;
    t.vt_ids.resize(t.vt_feedback_count);
    // A slot whose list never reaches the GPU would block the ring forever: drop it once it
    // stayed unreadable far longer than frames in flight allow.
    for (usize i = 0; i < t.vt_slot_seq.size(); ++i) {
        if (t.vt_slot_seq[i] != 0u && ++t.vt_slot_age[i] > pbr_detail::TerrainPassState::kVtMaxSlotAge) {
            t.vt_slot_seq[i] = 0;
        }
    }
    // Oldest slot first; stop at the first one not submitted yet or still in flight (later ones
    // are newer).
    for (;;) {
        u64 best = 0;
        usize slot = 0;
        for (usize i = 0; i < t.vt_slot_seq.size(); ++i) {
            if (t.vt_slot_seq[i] != 0u && (best == 0u || t.vt_slot_seq[i] < best)) {
                best = t.vt_slot_seq[i];
                slot = i;
            }
        }
        if (best == 0u) break;
        // Nothing submitted since recording: the copy is still in an open command list and a read
        // would return the slot's previous contents.
        if (device.last_submission_id() <= t.vt_slot_recorded_at[slot]) break;
        auto ready = device.read_buffer(t.vt_staging[slot], std::span<u8>(reinterpret_cast<u8*>(t.vt_ids.data()),
                                                                          t.vt_ids.size() * sizeof(u32)));
        if (!ready || !*ready) break;
        t.vt_slot_seq[slot] = 0;
        for (const u32 id : t.vt_ids) {
            if (id == terrain_vt::kNoPage || id >= t.vt_seen.size() || t.vt_seen[id] != 0u) continue;
            t.vt_seen[id] = 1u;
            out.push_back(id);
        }
    }
    for (const u32 id : out) t.vt_seen[id] = 0u;
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace yr::render
