// Item 225 (Phase F2.5): facial morph stage of CharacterSkinning (shaders/skin/face_morph.slang),
// between the skinning dispatch and the soft tissue embedding. Instances without face vertices
// record nothing here and the pipeline is never created.

#include "character_skinning_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cmath>

namespace yr::render {

static_assert(sizeof(CharacterFaceVertex) == 16);
static_assert(sizeof(CharacterFaceFrame) == 48);

Result<void> CharacterSkinning::Impl::ensure_face_pipeline() {
    if (face_pso.is_valid()) return {};
    auto path = locate_shader(shader_dir, "face_morph.slang");
    if (!path) return std::unexpected(path.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto c = (*compiler)->compile(
        {.source_path = utf8(*path), .entry_point = "cs_face_morph", .include_dirs = {utf8(path->parent_path())}});
    if (!c) return std::unexpected(c.error());
    auto sh = device->create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                     .entry_point = "main", .debug_name = "character_face_morph_cs"});
    if (!sh) return std::unexpected(sh.error());
    using K = rhi::BindingKind;
    auto p = device->create_compute_pipeline({.compute_shader = *sh,
                                              .bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                                                           {.binding = 1, .kind = K::StorageBufferSrv},
                                                           {.binding = 2, .kind = K::StorageBufferSrv},
                                                           {.binding = 3, .kind = K::StorageBufferUav},
                                                           {.binding = 4, .kind = K::StorageBufferUav}},
                                              .debug_name = "character_face_morph"});
    if (!p) {
        device->destroy_shader(*sh);
        return std::unexpected(p.error());
    }
    face_shader = *sh;
    face_pso = *p;
    return {};
}

Result<void> CharacterSkinning::Impl::record_face(rhi::IRhiCommandList& cmd) {
    bool bound = false;
    for (Instance& inst : instances) {
        if (!inst.alive || inst.last_skinned_frame != frame) continue; // not skinned now: keeps its state
        // Skinned without a face frame (forensic scrub): the plain skin was just rewritten.
        inst.face_applied = false;
        if (!inst.face_queued || inst.face_count == 0) continue;
        inst.face_queued = false;
        const std::array<u32, 4> counts{inst.face_count, inst.face_shading ? 1u : 0u, 0u, 0u};
        auto cb = ubo.upload(*device, bytes_of(std::span<const std::array<u32, 4>>(&counts, 1)));
        if (!cb) return std::unexpected(cb.error());
        auto fr = palettes.upload(*device, bytes_of(std::span<const CharacterFaceFrame>(inst.face_pending)));
        if (!fr) return std::unexpected(fr.error());
        if (!bound) {
            cmd.set_compute_pipeline(face_pso);
            bound = true;
        }
        cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset, cb->size);
        cmd.set_storage_buffer(0, 1, inst.face_static);
        cmd.set_storage_buffer(0, 2, fr->buffer, fr->offset, u64{inst.face_count} * sizeof(CharacterFaceFrame));
        cmd.set_storage_buffer(0, 3, inst.vertices);
        cmd.set_storage_buffer(0, 4, inst.face_shade);
        cmd.dispatch((inst.face_count + 63u) / 64u, 1, 1, "character_face_morph");
        inst.face_applied = inst.face_shading;
        ++stats.face_dispatches_last_record;
        stats.face_vertices_last_record += inst.face_count;
    }
    return {};
}

void CharacterSkinning::Impl::destroy_face() {
    if (!device) return;
    if (face_pso.is_valid()) device->destroy_compute_pipeline(face_pso);
    if (face_shader.is_valid()) device->destroy_shader(face_shader);
    face_pso = {};
    face_shader = {};
}

Result<void> CharacterSkinning::set_face_vertices(u32 instance_id, std::span<const CharacterFaceVertex> vertices) {
    Impl& s = *impl_;
    if (!s.device || instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    s.retire(inst.face_static);
    s.retire(inst.face_shade);
    inst.face_static = {};
    inst.face_shade = {};
    inst.face_count = 0;
    inst.face_queued = inst.face_shading = inst.face_applied = false;
    if (vertices.empty()) return {};
    const u32 vertex_count = s.meshes[inst.mesh].vertex_count;
    std::vector<u8> seen(vertex_count, 0);
    for (const CharacterFaceVertex& v : vertices) {
        if (v.vertex >= vertex_count || seen[v.vertex] || !std::isfinite(v.lid_u) || !std::isfinite(v.lid_v)) {
            return make_error(ErrorCode::InvalidArgument, "Face vertex out of range, repeated or not finite.");
        }
        seen[v.vertex] = 1;
    }
    if (auto r = s.ensure_face_pipeline(); !r) return r;
    auto st = s.device->create_buffer({.size_bytes = vertices.size_bytes(), .storage_buffer = true, .debug_name = "char_face_vertices"});
    if (!st) return std::unexpected(st.error());
    // Shading record per mesh vertex: occlusion 1, everything else 0 = the plain surface.
    std::vector<Vec4> neutral(usize{vertex_count} * 2u, Vec4(0.0f));
    for (usize v = 0; v < vertex_count; ++v) neutral[v * 2u].x = 1.0f;
    auto sh = s.device->create_buffer({.size_bytes = neutral.size() * sizeof(Vec4), .storage_buffer = true,
                                       .debug_name = "char_face_shade"});
    if (!sh) {
        s.device->destroy_buffer(*st);
        return std::unexpected(sh.error());
    }
    auto up = s.device->upload_buffer(*st, bytes_of(vertices));
    if (up) up = s.device->upload_buffer(*sh, bytes_of(std::span<const Vec4>(neutral)));
    if (!up) {
        s.device->destroy_buffer(*st);
        s.device->destroy_buffer(*sh);
        return std::unexpected(up.error());
    }
    inst.face_static = *st;
    inst.face_shade = *sh;
    inst.face_count = static_cast<u32>(vertices.size());
    return {};
}

Result<void> CharacterSkinning::set_face_frame(u32 instance_id, std::span<const CharacterFaceFrame> frame, bool shading) {
    Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    if (inst.face_count == 0 || frame.size() != inst.face_count) {
        return make_error(ErrorCode::InvalidArgument, "Face frame must match the instance's face vertices.");
    }
    const auto finite = [](const Vec4& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
    };
    for (const CharacterFaceFrame& f : frame) {
        if (!finite(f.offset) || !finite(f.normal) || !finite(f.shadow)) {
            return make_error(ErrorCode::InvalidArgument, "Face frame is not finite.");
        }
    }
    inst.face_pending.assign(frame.begin(), frame.end());
    inst.face_queued = true;
    inst.face_shading = shading;
    return {};
}

} // namespace yr::render
