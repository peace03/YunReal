#include "character_skinning_internal.hpp"

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"
#include "yunreal/render/skinned_mesh_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

namespace yr::render {


CharacterSkinning::CharacterSkinning() : impl_(std::make_unique<Impl>()) {}
CharacterSkinning::~CharacterSkinning() { destroy(); }

bool CharacterSkinning::initialized() const noexcept { return impl_ && impl_->pso.is_valid(); }

Result<void> CharacterSkinning::initialize(rhi::IRhiDevice& device, const std::string& shader_dir) {
    destroy();
    auto path = locate_shader(shader_dir);
    if (!path) return std::unexpected(path.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto c = (*compiler)->compile(
        {.source_path = utf8(*path), .entry_point = "cs_skin", .include_dirs = {utf8(path->parent_path())}});
    if (!c) return std::unexpected(c.error());
    auto s = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                   .entry_point = "main", .debug_name = "character_skin_cs"});
    if (!s) return std::unexpected(s.error());
    using K = rhi::BindingKind;
    auto p = device.create_compute_pipeline({.compute_shader = *s,
                                             .bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                                                          {.binding = 1, .kind = K::StorageBufferSrv},
                                                          {.binding = 2, .kind = K::StorageBufferSrv},
                                                          {.binding = 3, .kind = K::StorageBufferUav},
                                                          {.binding = 4, .kind = K::StorageBufferUav}},
                                             .debug_name = "character_skin"});
    if (!p) {
        device.destroy_shader(*s);
        return std::unexpected(p.error());
    }
    impl_->device = &device;
    impl_->shader_dir = shader_dir;
    impl_->shader = *s;
    impl_->pso = *p;
    return {};
}

Result<u32> CharacterSkinning::add_mesh(const CharacterSkinMesh& mesh, u32 joint_count) {
    Impl& s = *impl_;
    if (!s.device) return make_error(ErrorCode::InvalidArgument, "CharacterSkinning is not initialized.");
    const usize n = mesh.positions.size();
    if (n == 0 || n > (1u << 24) || mesh.normals.size() != n || mesh.joints.size() != n || mesh.weights.size() != n ||
        (!mesh.tangents.empty() && mesh.tangents.size() != n) || (!mesh.uvs.empty() && mesh.uvs.size() != n)) {
        return make_error(ErrorCode::InvalidArgument, "Character mesh attribute counts disagree.");
    }
    if (mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument, "Character mesh index count must be a positive multiple of 3.");
    }
    if (joint_count == 0 || joint_count > kMaxJoints) {
        return make_error(ErrorCode::InvalidArgument, "Character joint count must be in [1, 1024].");
    }
    if (std::ranges::any_of(mesh.indices, [n](u32 i) { return i >= n; })) {
        return make_error(ErrorCode::InvalidArgument, "Character mesh index out of range.");
    }
    auto weights = normalize_skin_weights(mesh.weights);
    if (!weights) return std::unexpected(weights.error());
    Mesh m{.vertex_count = static_cast<u32>(n), .index_count = static_cast<u32>(mesh.indices.size()),
           .joint_count = joint_count};
    std::vector<RestVertexGpu> rest(n);
    m.initial.resize(n);
    for (usize i = 0; i < n; ++i) {
        const Vec3& p = mesh.positions[i];
        const Vec3& nr = mesh.normals[i];
        const Vec4 t = mesh.tangents.empty() ? Vec4(1.0f, 0.0f, 0.0f, 1.0f) : mesh.tangents[i];
        const Vec4& w = (*weights)[i];
        for (int k = 0; k < 4; ++k) {
            if (w[k] != 0.0f && mesh.joints[i][static_cast<usize>(k)] >= joint_count) {
                return make_error(ErrorCode::InvalidArgument, "Character vertex references a joint past joint_count.");
            }
        }
        rest[i] = {{p.x, p.y, p.z, 1.0f}, {nr.x, nr.y, nr.z, 0.0f}, {t.x, t.y, t.z, t.w}, mesh.joints[i],
                   {w.x, w.y, w.z, w.w}};
        const Vec2 uv = mesh.uvs.empty() ? Vec2(0.0f) : mesh.uvs[i];
        m.initial[i] = asset::Vertex{.position = {p.x, p.y, p.z}, .normal = {nr.x, nr.y, nr.z},
                                     .tangent = {t.x, t.y, t.z, t.w}, .uv0 = {uv.x, uv.y}};
    }
    auto rb = s.device->create_buffer({.size_bytes = rest.size() * sizeof(RestVertexGpu), .storage_buffer = true,
                                       .debug_name = "char_skin_rest"});
    if (!rb) return std::unexpected(rb.error());
    m.rest = *rb;
    auto ib = s.device->create_buffer({.size_bytes = mesh.indices.size() * sizeof(u32), .index_buffer = true,
                                       .storage_buffer = true, .accel_struct_build_input = true,
                                       .debug_name = "char_skin_indices"});
    if (!ib) {
        s.device->destroy_buffer(m.rest);
        return std::unexpected(ib.error());
    }
    m.indices = *ib;
    // Item 207: an upload failure releases both buffers (a recorded copy holds its own NVRHI reference).
    const auto release = [&] {
        s.device->destroy_buffer(m.rest);
        s.device->destroy_buffer(m.indices);
    };
    if (auto r = s.device->upload_buffer(m.rest, bytes_of(std::span<const RestVertexGpu>(rest))); !r) {
        release();
        return std::unexpected(r.error());
    }
    if (auto r = s.device->upload_buffer(m.indices, bytes_of(std::span<const u32>(mesh.indices))); !r) {
        release();
        return std::unexpected(r.error());
    }
    if (mesh.keep_rest) m.rest_cpu = std::move(rest);
    s.meshes.push_back(std::move(m));
    ++s.stats.meshes;
    return static_cast<u32>(s.meshes.size() - 1u);
}

Result<u32> CharacterSkinning::add_instance(u32 mesh_id) {
    Impl& s = *impl_;
    if (!s.device || mesh_id >= s.meshes.size()) return make_error(ErrorCode::InvalidArgument, "Unknown character mesh.");
    Mesh& m = s.meshes[mesh_id];
    Instance inst{.alive = true, .mesh = mesh_id};
    auto vb = s.device->create_buffer({.size_bytes = u64{m.vertex_count} * sizeof(asset::Vertex), .vertex_buffer = true,
                                       .storage_buffer = true, .accel_struct_build_input = true,
                                       .debug_name = "char_skin_vertices"});
    if (!vb) return std::unexpected(vb.error());
    inst.vertices = *vb;
    auto pb = s.device->create_buffer({.size_bytes = u64{m.vertex_count} * 16u, .storage_buffer = true,
                                       .debug_name = "char_skin_prev"});
    if (!pb) {
        s.device->destroy_buffer(inst.vertices);
        return std::unexpected(pb.error());
    }
    inst.prev = *pb;
    if (auto r = s.device->upload_buffer(inst.vertices, bytes_of(std::span<const asset::Vertex>(m.initial))); !r) {
        s.device->destroy_buffer(inst.vertices); // Item 207: no leak on a failed upload
        s.device->destroy_buffer(inst.prev);
        return std::unexpected(r.error());
    }
    ++m.users;
    for (u32 i = 0; i < s.instances.size(); ++i) {
        if (!s.instances[i].alive) {
            s.instances[i] = std::move(inst);
            ++s.stats.instances;
            return i;
        }
    }
    s.instances.push_back(std::move(inst));
    ++s.stats.instances;
    return static_cast<u32>(s.instances.size() - 1u);
}

void CharacterSkinning::remove_instance(u32 instance_id) {
    Impl& s = *impl_;
    if (!s.device || instance_id >= s.instances.size() || !s.instances[instance_id].alive) return;
    Instance& inst = s.instances[instance_id];
    s.retire(inst.vertices);
    s.retire(inst.prev);
    s.retire(inst.soft_embed);
    s.retire(inst.face_static);
    s.retire(inst.face_shade);
    --s.meshes[inst.mesh].users;
    inst = Instance{};
    --s.stats.instances;
}

Result<void> CharacterSkinning::set_palette(u32 instance_id, std::span<const Mat4> palette) {
    Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    if (palette.size() != s.meshes[inst.mesh].joint_count) {
        return make_error(ErrorCode::InvalidArgument, "Palette size must equal the mesh joint count.");
    }
    for (const Mat4& m : palette) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                if (!std::isfinite(m[c][r])) return make_error(ErrorCode::InvalidArgument, "Palette is not finite.");
            }
        }
    }
    inst.pending.assign(palette.begin(), palette.end());
    inst.deformed.clear();
    inst.queued = true;
    return {};
}

Result<void> CharacterSkinning::set_rest_surface(u32 instance_id, std::span<const Vec3> positions, std::span<const Vec3> normals) {
    Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive || !s.instances[instance_id].queued) {
        return make_error(ErrorCode::InvalidArgument, "set_rest_surface needs a palette queued this frame.");
    }
    Instance& inst = s.instances[instance_id];
    const std::vector<RestVertexGpu>& rest = s.meshes[inst.mesh].rest_cpu;
    if (rest.empty() || positions.size() != rest.size() || normals.size() != rest.size()) {
        return make_error(ErrorCode::InvalidArgument, "set_rest_surface needs a keep_rest mesh and matching counts.");
    }
    inst.deformed = rest;
    for (usize i = 0; i < rest.size(); ++i) {
        const Vec3 &p = positions[i], &n = normals[i];
        if (!std::isfinite(p.x + p.y + p.z + n.x + n.y + n.z)) {
            inst.deformed.clear();
            return make_error(ErrorCode::InvalidArgument, "Rest surface is not finite.");
        }
        inst.deformed[i].position = {p.x, p.y, p.z, 1.0f};
        inst.deformed[i].normal = {n.x, n.y, n.z, 0.0f};
    }
    return {};
}

Result<void> CharacterSkinning::set_deformed_vertices(u32 instance_id, std::span<const Vec3> positions,
                                                      std::span<const Vec3> normals, std::span<const Vec4> tangents) {
    Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) {
        return make_error(ErrorCode::InvalidArgument, "Unknown character skin instance.");
    }
    Instance& inst = s.instances[instance_id];
    const Mesh& m = s.meshes[inst.mesh];
    if (positions.size() != m.vertex_count || normals.size() != m.vertex_count || tangents.size() != m.vertex_count) {
        return make_error(ErrorCode::InvalidArgument, "Deformed vertex counts must equal the mesh vertex count.");
    }
    const auto finite = [](const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    inst.deformed.resize(m.vertex_count);
    for (usize i = 0; i < m.vertex_count; ++i) {
        const Vec3 &p = positions[i], &n = normals[i];
        const Vec4& t = tangents[i];
        if (!finite(p) || !finite(n) || !finite(Vec3(t))) {
            inst.deformed.clear();
            return make_error(ErrorCode::InvalidArgument, "Deformed vertices are not finite.");
        }
        inst.deformed[i] = {{p.x, p.y, p.z, 1.0f}, {n.x, n.y, n.z, 0.0f}, {t.x, t.y, t.z, t.w}, {0, 0, 0, 0}, {1.0f, 0.0f, 0.0f, 0.0f}};
    }
    inst.pending.assign(m.joint_count, Mat4(1.0f));
    inst.queued = true;
    return {};
}

Result<void> CharacterSkinning::record(rhi::IRhiCommandList& cmd) {
    Impl& s = *impl_;
    if (!s.device || !s.pso.is_valid()) return make_error(ErrorCode::InvalidArgument, "CharacterSkinning is not initialized.");
    s.collect(false);
    s.stats.dispatches_last_record = 0;
    s.stats.vertices_last_record = 0;
    s.stats.face_dispatches_last_record = 0;
    s.stats.face_vertices_last_record = 0;
    bool bound = false;
    for (Instance& inst : s.instances) {
        if (!inst.alive || !inst.queued) continue;
        const Mesh& m = s.meshes[inst.mesh];
        const std::array<u32, 4> counts{m.vertex_count, m.joint_count, s.history(inst) ? 0u : 1u, 0u};
        auto cb = s.ubo.upload(*s.device, bytes_of(std::span<const std::array<u32, 4>>(&counts, 1)));
        if (!cb) return std::unexpected(cb.error());
        auto pal = s.palettes.upload(*s.device, bytes_of(std::span<const Mat4>(inst.pending)));
        if (!pal) return std::unexpected(pal.error());
        if (!bound) {
            cmd.set_compute_pipeline(s.pso);
            bound = true;
        }
        cmd.set_uniform_buffer(0, 0, cb->buffer, cb->offset, cb->size);
        if (inst.deformed.empty()) {
            cmd.set_storage_buffer(0, 1, m.rest);
        } else {
            auto rest = s.palettes.upload(*s.device, bytes_of(std::span<const RestVertexGpu>(inst.deformed)));
            if (!rest) return std::unexpected(rest.error());
            cmd.set_storage_buffer(0, 1, rest->buffer, rest->offset, inst.deformed.size() * sizeof(RestVertexGpu));
            inst.deformed.clear();
        }
        cmd.set_storage_buffer(0, 2, pal->buffer, pal->offset, u64{m.joint_count} * sizeof(Mat4));
        cmd.set_storage_buffer(0, 3, inst.vertices);
        cmd.set_storage_buffer(0, 4, inst.prev);
        cmd.dispatch((m.vertex_count + 63u) / 64u, 1, 1, "character_skin");
        inst.queued = false;
        inst.last_skinned_frame = s.frame;
        ++s.stats.dispatches_last_record;
        s.stats.vertices_last_record += m.vertex_count;
    }
    if (auto r = s.record_face(cmd); !r) return r; // morph before the soft tissue delta
    if (auto r = s.record_soft(cmd); !r) return r;
    ++s.frame;
    return {};
}

CharacterSkinView CharacterSkinning::view(u32 instance_id) const noexcept {
    const Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) return {};
    const Instance& inst = s.instances[instance_id];
    const Mesh& m = s.meshes[inst.mesh];
    // A queued palette rewrites the skin: the record counts only when a shaded face frame follows it.
    const bool face = inst.queued ? inst.face_queued && inst.face_shading : inst.face_applied;
    return {.vertex_buffer = inst.vertices,
            .index_buffer = m.indices,
            .prev_positions = inst.queued && s.history(inst) ? inst.prev : rhi::BufferHandle{},
            .vertex_count = m.vertex_count,
            .index_count = m.index_count,
            .face_shade = face ? inst.face_shade : rhi::BufferHandle{},
            .history_positions = inst.prev};
}

CharacterSkinStats CharacterSkinning::stats() const noexcept { return impl_ ? impl_->stats : CharacterSkinStats{}; }

namespace {

Result<std::vector<asset::Vertex>> read_vertices(rhi::IRhiDevice* device, const CharacterSkinView& v) {
    if (!device || !v.vertex_buffer.is_valid()) return make_error(ErrorCode::InvalidArgument, "Unknown instance.");
    const u64 bytes = u64{v.vertex_count} * sizeof(asset::Vertex);
    auto staging = device->create_buffer({.size_bytes = bytes, .cpu_readable = true, .debug_name = "char_skin_read"});
    if (!staging) return std::unexpected(staging.error());
    auto cmd = device->create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    (*cmd)->copy_buffer(v.vertex_buffer, *staging, bytes);
    (*cmd)->end();
    if (auto r = device->submit(**cmd); !r) return std::unexpected(r.error());
    std::vector<asset::Vertex> raw(v.vertex_count);
    auto ok = device->read_buffer(*staging, std::span<u8>(reinterpret_cast<u8*>(raw.data()), bytes));
    device->destroy_buffer(*staging);
    if (!ok) return std::unexpected(ok.error());
    if (!*ok) return make_error(ErrorCode::RhiError, "Character vertex copy did not complete.");
    return raw;
}

} // namespace

Result<std::vector<Vec3>> CharacterSkinning::read_positions(u32 instance_id) {
    auto raw = read_vertices(impl_->device, view(instance_id));
    if (!raw) return std::unexpected(raw.error());
    std::vector<Vec3> out(raw->size());
    std::ranges::transform(*raw, out.begin(), [](const asset::Vertex& x) {
        return Vec3(x.position[0], x.position[1], x.position[2]);
    });
    return out;
}

Result<std::vector<std::array<Vec3, 2>>> CharacterSkinning::read_tangent_frames(u32 instance_id) {
    auto raw = read_vertices(impl_->device, view(instance_id));
    if (!raw) return std::unexpected(raw.error());
    std::vector<std::array<Vec3, 2>> out(raw->size());
    std::ranges::transform(*raw, out.begin(), [](const asset::Vertex& x) {
        return std::array<Vec3, 2>{Vec3(x.normal[0], x.normal[1], x.normal[2]), Vec3(x.tangent[0], x.tangent[1], x.tangent[2])};
    });
    return out;
}

void CharacterSkinning::destroy() {
    if (!impl_ || !impl_->device) return;
    Impl& s = *impl_;
    s.device->wait_idle();
    s.collect(true);
    for (Instance& inst : s.instances) {
        if (!inst.alive) continue;
        s.device->destroy_buffer(inst.vertices);
        s.device->destroy_buffer(inst.prev);
        for (auto b : {inst.soft_embed, inst.face_static, inst.face_shade}) {
            if (b.is_valid()) s.device->destroy_buffer(b);
        }
    }
    s.destroy_soft();
    s.destroy_face();
    for (Mesh& m : s.meshes) {
        s.device->destroy_buffer(m.rest);
        s.device->destroy_buffer(m.indices);
    }
    s.ubo.destroy(*s.device);
    s.palettes.destroy(*s.device);
    if (s.pso.is_valid()) s.device->destroy_compute_pipeline(s.pso);
    if (s.shader.is_valid()) s.device->destroy_shader(s.shader);
    *impl_ = Impl{};
}

} // namespace yr::render
