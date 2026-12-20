// Item 204 (Phase D1-b): soft tissue embedding of CharacterSkinning instances. The XPBD solver runs
// on the CPU (animation::SoftTissueSolver); this file uploads its node offsets and adds them to
// the embedded vertices with shaders/skin/soft_embed.slang right after the instance's skinning
// dispatch, inside the same "character_skinning" pass. Instances without an embedding (every
// D1-a character) record nothing here and the pipeline is never created.

#include "character_skinning_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cmath>

namespace yr::render {

namespace {

struct SoftEmbedGpu {
    std::array<u32, kCharacterSoftEmbedNodes> nodes;
    std::array<f32, kCharacterSoftEmbedNodes> weights;
    std::array<u32, 4> vertex;
};
static_assert(sizeof(SoftEmbedGpu) == 144);

} // namespace

Result<void> CharacterSkinning::Impl::ensure_soft_pipeline() {
    if (soft_pso.is_valid()) return {};
    auto path = locate_shader(shader_dir, "soft_embed.slang");
    if (!path) return std::unexpected(path.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto c = (*compiler)->compile(
        {.source_path = utf8(*path), .entry_point = "cs_soft_embed", .include_dirs = {utf8(path->parent_path())}});
    if (!c) return std::unexpected(c.error());
    auto sh = device->create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                     .entry_point = "main", .debug_name = "character_soft_embed_cs"});
    if (!sh) return std::unexpected(sh.error());
    using K = rhi::BindingKind;
    auto p = device->create_compute_pipeline({.compute_shader = *sh,
                                              .bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                                                           {.binding = 1, .kind = K::StorageBufferSrv},
                                                           {.binding = 2, .kind = K::StorageBufferSrv},
                                                           {.binding = 3, .kind = K::StorageBufferUav}},
                                              .debug_name = "character_soft_embed"});
    if (!p) {
        device->destroy_shader(*sh);
        return std::unexpected(p.error());
    }
    soft_shader = *sh;
    soft_pso = *p;
    return {};
}

Result<void> CharacterSkinning::Impl::record_soft(rhi::IRhiCommandList& cmd) {
    stats.soft_dispatches_last_record = 0;
    stats.soft_vertices_last_record = 0;
    bool bound = false;
    for (Instance& inst : instances) {
        if (!inst.alive || !inst.soft_queued) continue;
        inst.soft_queued = false;
        // Only on top of this record's skinning: offsets added to last frame's vertices would accumulate.
        if (inst.last_skinned_frame != frame || !inst.soft_embed.is_valid() || inst.soft_entries == 0) continue;
        const std::array<u32, 4> counts{inst.soft_entries, inst.soft_nodes, 0u, 0u};
        auto cb = ubo.upload(*device, bytes_of(std::span<const std::array<u32, 4>>(&counts, 1)));
        if (!cb) return std::unexpected(cb.error());
        auto off = palettes.upload(*device, bytes_of(std::span<const Vec4>(inst.soft_pending)));
        if (!off) return std::unexpected(off.error());
        if (!bound) {
            cmd.set_compute_pipeline(soft_pso);
            bound = true;
        }
        cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset, cb->size);
        cmd.set_storage_buffer(0, 1, inst.soft_embed);
        cmd.set_storage_buffer(0, 2, off->buffer, off->offset, u64{inst.soft_nodes} * sizeof(Vec4));
        cmd.set_storage_buffer(0, 3, inst.vertices);
        cmd.dispatch((inst.soft_entries + 63u) / 64u, 1, 1, "character_soft_embed");
        ++stats.soft_dispatches_last_record;
        stats.soft_vertices_last_record += inst.soft_entries;
    }
    return {};
}

void CharacterSkinning::Impl::destroy_soft() {
    if (!device) return;
    if (soft_pso.is_valid()) device->destroy_compute_pipeline(soft_pso);
    if (soft_shader.is_valid()) device->destroy_shader(soft_shader);
    soft_pso = {};
    soft_shader = {};
}

Result<void> CharacterSkinning::set_soft_embedding(u32 instance_id, std::span<const CharacterSoftEmbed> entries, u32 node_count) {
    Impl& s = *impl_;
    if (!s.device || instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    s.retire(inst.soft_embed);
    inst.soft_embed = {};
    inst.soft_entries = 0;
    inst.soft_nodes = 0;
    inst.soft_queued = false;
    if (entries.empty()) return {};
    const u32 vertex_count = s.meshes[inst.mesh].vertex_count;
    if (node_count == 0) return make_error(ErrorCode::InvalidArgument, "Soft embedding needs nodes.");
    std::vector<SoftEmbedGpu> gpu(entries.size());
    std::vector<u8> seen(vertex_count, 0);
    for (usize i = 0; i < entries.size(); ++i) {
        const CharacterSoftEmbed& e = entries[i];
        if (e.vertex >= vertex_count || seen[e.vertex]) {
            return make_error(ErrorCode::InvalidArgument, "Soft embedding vertex out of range or repeated.");
        }
        seen[e.vertex] = 1;
        for (u32 k = 0; k < kCharacterSoftEmbedNodes; ++k) {
            if (e.nodes[k] >= node_count || !std::isfinite(e.weights[k])) {
                return make_error(ErrorCode::InvalidArgument, "Soft embedding node out of range or weight not finite.");
            }
        }
        gpu[i] = {e.nodes, e.weights, {e.vertex, 0u, 0u, 0u}};
    }
    if (auto r = s.ensure_soft_pipeline(); !r) return r;
    auto b = s.device->create_buffer({.size_bytes = gpu.size() * sizeof(SoftEmbedGpu), .storage_buffer = true,
                                      .debug_name = "char_soft_embed"});
    if (!b) return std::unexpected(b.error());
    if (auto r = s.device->upload_buffer(*b, bytes_of(std::span<const SoftEmbedGpu>(gpu))); !r) {
        s.device->destroy_buffer(*b);
        return std::unexpected(r.error());
    }
    inst.soft_embed = *b;
    inst.soft_entries = static_cast<u32>(gpu.size());
    inst.soft_nodes = node_count;
    return {};
}

Result<void> CharacterSkinning::set_soft_offsets(u32 instance_id, std::span<const Vec4> offsets) {
    Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    if (offsets.size() != inst.soft_nodes || inst.soft_nodes == 0) {
        return make_error(ErrorCode::InvalidArgument, "Soft offsets must match the embedding's node count.");
    }
    for (const Vec4& o : offsets) {
        if (!std::isfinite(o.x) || !std::isfinite(o.y) || !std::isfinite(o.z)) {
            return make_error(ErrorCode::InvalidArgument, "Soft offsets are not finite.");
        }
    }
    inst.soft_pending.assign(offsets.begin(), offsets.end());
    inst.soft_queued = true;
    return {};
}

} // namespace yr::render
