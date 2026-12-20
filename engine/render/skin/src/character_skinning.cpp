#include "yunreal/render/character_skinning.hpp"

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

namespace {

constexpr u64 kAlign = 256;              // CBV size / storage offset alignment
constexpr u64 kPageBytes = 512ull * 1024ull;
constexpr u32 kMaxJoints = 1024;
constexpr u64 kRetireFrames = 9;         // frames in flight bound (rt_gi_accel's kMaxFramesInFlight + 1)

struct RestVertexGpu {
    std::array<f32, 4> position, normal, tangent;
    std::array<u32, 4> joints;
    std::array<f32, 4> weights;
};
static_assert(sizeof(RestVertexGpu) == 80);
static_assert(sizeof(asset::Vertex) == 48);

[[nodiscard]] u64 align_up(u64 v, u64 a) { return (v + a - 1u) / a * a; }

template <class T>
[[nodiscard]] std::span<const u8> bytes_of(std::span<const T> v) {
    return {reinterpret_cast<const u8*>(v.data()), v.size_bytes()};
}

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Result<std::filesystem::path> locate_shader(const std::string& override_dir) {
    std::error_code ec;
    if (!override_dir.empty()) {
        const auto p = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(override_dir.data()),
                                                                override_dir.size())) / "character_skin.slang";
        if (std::filesystem::is_regular_file(p, ec)) return p;
        return make_error(ErrorCode::NotFound, "character_skin.slang not found in shader_dir.", override_dir);
    }
    for (auto base : {std::filesystem::current_path(ec), yr::source_path(__FILE__).parent_path()}) {
        for (int i = 0; i < 8 && !base.empty(); ++i) {
            const auto c = base / "shaders" / "skin" / "character_skin.slang";
            if (std::filesystem::is_regular_file(c, ec)) return c.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
    }
    return make_error(ErrorCode::NotFound, "Unable to locate shaders/skin/character_skin.slang.");
}

/// Frame-epoch upload ring (same rule as pbr_detail::RingBufferArena): a page is rewritten only
/// after the device completed a submission since its last use.
/// Item 207: reuse is safe with >= 2 frames in flight. upload_buffer records a GPU copy, submitted
/// on the same queue after every older frame; each frame list ends with NVRHI's barrier back to the
/// initial state (keepInitialState: Common = TOP_OF_PIPE, i.e. ALL_COMMANDS as a second scope), so
/// the copy waits for the older reads. Uniform pages are read through their CPU shadow (volatile CB).
class EpochRing {
public:
    struct Slice {
        rhi::BufferHandle buffer{};
        u64 offset = 0;
        u64 size = 0;
    };
    EpochRing(bool uniform_buffer, std::string debug_name) : uniform(uniform_buffer), name(std::move(debug_name)) {}
    bool uniform = false;
    std::string name;

    Result<Slice> upload(rhi::IRhiDevice& device, std::span<const u8> data) {
        const u64 size = align_up((std::max)(static_cast<u64>(data.size()), u64{16}), kAlign);
        const u64 epoch = device.completed_submission_count();
        Page* page = nullptr;
        for (auto& p : pages_) {
            if (p.epoch == epoch && p.cursor + size <= p.capacity) { page = &p; break; }
        }
        if (!page) {
            for (auto& p : pages_) {
                if (p.epoch < epoch && size <= p.capacity) { p.cursor = 0; p.epoch = epoch; page = &p; break; }
            }
        }
        if (!page) {
            const u64 cap = (std::max)(kPageBytes, size);
            auto b = device.create_buffer({.size_bytes = cap, .uniform_buffer = uniform, .storage_buffer = !uniform,
                                           .debug_name = name + std::to_string(pages_.size())});
            if (!b) return std::unexpected(b.error());
            pages_.push_back({*b, cap, 0, epoch});
            page = &pages_.back();
        }
        const u64 offset = page->cursor;
        if (!data.empty()) {
            if (auto r = device.upload_buffer(page->buffer, data, offset); !r) return std::unexpected(r.error());
        }
        page->cursor = offset + size;
        return Slice{page->buffer, offset, size};
    }
    void destroy(rhi::IRhiDevice& device) {
        for (auto& p : pages_) device.destroy_buffer(p.buffer);
        pages_.clear();
    }

private:
    struct Page {
        rhi::BufferHandle buffer;
        u64 capacity = 0;
        u64 cursor = 0;
        u64 epoch = 0;
    };
    std::vector<Page> pages_;
};

struct Mesh {
    rhi::BufferHandle rest, indices;
    std::vector<asset::Vertex> initial; // rest pose in vertex-buffer layout (instance init)
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 joint_count = 0;
    u32 users = 0;
};

struct Instance {
    bool alive = false;
    u32 mesh = 0;
    rhi::BufferHandle vertices, prev;
    std::vector<Mat4> pending;
    bool queued = false;
    u64 last_skinned_frame = ~0ull;
};

} // namespace

struct CharacterSkinning::Impl {
    rhi::IRhiDevice* device = nullptr;
    rhi::ShaderHandle shader;
    rhi::ComputePipelineHandle pso;
    std::vector<Mesh> meshes;
    std::vector<Instance> instances;
    EpochRing ubo{true, "char_skin_ubo_"};
    EpochRing palettes{false, "char_skin_palette_"};
    struct Retired {
        rhi::BufferHandle buffer;
        u64 ready_epoch = 0;
    };
    std::vector<Retired> retired;
    u64 frame = 0;
    CharacterSkinStats stats;

    [[nodiscard]] bool history(const Instance& inst) const noexcept {
        return inst.last_skinned_frame != ~0ull && inst.last_skinned_frame + 1u == frame;
    }
    void retire(rhi::BufferHandle b) {
        if (b.is_valid()) retired.push_back({b, device->completed_submission_count() + kRetireFrames});
    }
    void collect(bool all) {
        const u64 epoch = device->completed_submission_count();
        std::erase_if(retired, [&](const Retired& r) {
            if (!all && epoch < r.ready_epoch) return false;
            device->destroy_buffer(r.buffer);
            return true;
        });
    }
};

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
    inst.queued = true;
    return {};
}

Result<void> CharacterSkinning::record(rhi::IRhiCommandList& cmd) {
    Impl& s = *impl_;
    if (!s.device || !s.pso.is_valid()) return make_error(ErrorCode::InvalidArgument, "CharacterSkinning is not initialized.");
    s.collect(false);
    s.stats.dispatches_last_record = 0;
    s.stats.vertices_last_record = 0;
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
        cmd.set_storage_buffer(0, 1, m.rest);
        cmd.set_storage_buffer(0, 2, pal->buffer, pal->offset, u64{m.joint_count} * sizeof(Mat4));
        cmd.set_storage_buffer(0, 3, inst.vertices);
        cmd.set_storage_buffer(0, 4, inst.prev);
        cmd.dispatch((m.vertex_count + 63u) / 64u, 1, 1, "character_skin");
        inst.queued = false;
        inst.last_skinned_frame = s.frame;
        ++s.stats.dispatches_last_record;
        s.stats.vertices_last_record += m.vertex_count;
    }
    ++s.frame;
    return {};
}

CharacterSkinView CharacterSkinning::view(u32 instance_id) const noexcept {
    const Impl& s = *impl_;
    if (instance_id >= s.instances.size() || !s.instances[instance_id].alive) return {};
    const Instance& inst = s.instances[instance_id];
    const Mesh& m = s.meshes[inst.mesh];
    return {.vertex_buffer = inst.vertices,
            .index_buffer = m.indices,
            .prev_positions = inst.queued && s.history(inst) ? inst.prev : rhi::BufferHandle{},
            .vertex_count = m.vertex_count,
            .index_count = m.index_count};
}

CharacterSkinStats CharacterSkinning::stats() const noexcept { return impl_ ? impl_->stats : CharacterSkinStats{}; }

Result<std::vector<Vec3>> CharacterSkinning::read_positions(u32 instance_id) {
    Impl& s = *impl_;
    const CharacterSkinView v = view(instance_id);
    if (!s.device || !v.vertex_buffer.is_valid()) return make_error(ErrorCode::InvalidArgument, "Unknown instance.");
    const u64 bytes = u64{v.vertex_count} * sizeof(asset::Vertex);
    auto staging = s.device->create_buffer({.size_bytes = bytes, .cpu_readable = true, .debug_name = "char_skin_read"});
    if (!staging) return std::unexpected(staging.error());
    auto cmd = s.device->create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    (*cmd)->copy_buffer(v.vertex_buffer, *staging, bytes);
    (*cmd)->end();
    if (auto r = s.device->submit(**cmd); !r) return std::unexpected(r.error());
    std::vector<asset::Vertex> raw(v.vertex_count);
    auto ok = s.device->read_buffer(*staging, std::span<u8>(reinterpret_cast<u8*>(raw.data()), bytes));
    s.device->destroy_buffer(*staging);
    if (!ok) return std::unexpected(ok.error());
    if (!*ok) return make_error(ErrorCode::RhiError, "Character vertex copy did not complete.");
    std::vector<Vec3> out(raw.size());
    std::ranges::transform(raw, out.begin(), [](const asset::Vertex& x) {
        return Vec3(x.position[0], x.position[1], x.position[2]);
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
    }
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
