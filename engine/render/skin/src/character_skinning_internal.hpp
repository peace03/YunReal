// Item 202 / 204: CharacterSkinning internals shared by character_skinning.cpp and
// character_skinning_soft.cpp (Item 204 soft tissue embedding).
#pragma once

#include "yunreal/render/character_skinning.hpp"

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include <utility>

namespace yr::render {

namespace skin_detail {

inline constexpr u64 kAlign = 256;              // CBV size / storage offset alignment
inline constexpr u64 kPageBytes = 512ull * 1024ull;
inline constexpr u32 kMaxJoints = 1024;
inline constexpr u64 kRetireFrames = 9;         // frames in flight bound (rt_gi_accel's kMaxFramesInFlight + 1)

struct RestVertexGpu {
    std::array<f32, 4> position, normal, tangent;
    std::array<u32, 4> joints;
    std::array<f32, 4> weights;
};
static_assert(sizeof(RestVertexGpu) == 80);
static_assert(sizeof(asset::Vertex) == 48);

[[nodiscard]] inline u64 align_up(u64 v, u64 a) { return (v + a - 1u) / a * a; }

template <class T>
[[nodiscard]] std::span<const u8> bytes_of(std::span<const T> v) {
    return {reinterpret_cast<const u8*>(v.data()), v.size_bytes()};
}

[[nodiscard]] inline std::string utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] inline Result<std::filesystem::path> locate_shader(const std::string& override_dir,
                                                             const char* file = "character_skin.slang") {
    std::error_code ec;
    if (!override_dir.empty()) {
        const auto p = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(override_dir.data()),
                                                                override_dir.size())) / file;
        if (std::filesystem::is_regular_file(p, ec)) return p;
        return make_error(ErrorCode::NotFound, std::string(file) + " not found in shader_dir.", override_dir);
    }
    for (auto base : {std::filesystem::current_path(ec), yr::source_path(__FILE__).parent_path()}) {
        for (int i = 0; i < 8 && !base.empty(); ++i) {
            const auto c = base / "shaders" / "skin" / file;
            if (std::filesystem::is_regular_file(c, ec)) return c.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
    }
    return make_error(ErrorCode::NotFound, std::string("Unable to locate shaders/skin/") + file);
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
    std::vector<RestVertexGpu> rest_cpu; // Phase J-2b, only with CharacterSkinMesh::keep_rest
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
    std::vector<RestVertexGpu> deformed; ///< Phase I-1b: this frame's CPU vertices (empty: the mesh's rest)
    bool queued = false;
    u64 last_skinned_frame = ~0ull;
    // Item 204 soft tissue embedding (character_skinning_soft.cpp)
    rhi::BufferHandle soft_embed;
    u32 soft_entries = 0;
    u32 soft_nodes = 0;
    std::vector<Vec4> soft_pending;
    bool soft_queued = false;
    // Item 225 facial morph (character_skinning_face.cpp)
    rhi::BufferHandle face_static, face_shade;
    u32 face_count = 0;
    std::vector<CharacterFaceFrame> face_pending;
    bool face_queued = false;
    bool face_shading = false; ///< of the queued / last frame
    bool face_applied = false; ///< the vertices hold a shaded facial frame
};

} // namespace skin_detail

using namespace skin_detail;

struct CharacterSkinning::Impl {
    rhi::IRhiDevice* device = nullptr;
    rhi::ShaderHandle shader;
    rhi::ComputePipelineHandle pso;
    rhi::ShaderHandle soft_shader;          ///< Item 204, created on the first soft embedding
    rhi::ComputePipelineHandle soft_pso;
    rhi::ShaderHandle face_shader;          ///< Item 225, created on the first facial morph
    rhi::ComputePipelineHandle face_pso;
    std::string shader_dir;                 ///< initialize() override, reused for soft_embed.slang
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
    /// Item 204: compiles soft_embed.slang on first use (character_skinning_soft.cpp).
    [[nodiscard]] Result<void> ensure_soft_pipeline();
    /// Item 204: records the embedding dispatches of the instances skinned in this record().
    [[nodiscard]] Result<void> record_soft(rhi::IRhiCommandList& cmd);
    void destroy_soft();
    /// Item 225 facial morph (character_skinning_face.cpp).
    [[nodiscard]] Result<void> ensure_face_pipeline();
    [[nodiscard]] Result<void> record_face(rhi::IRhiCommandList& cmd);
    void destroy_face();
    void collect(bool all) {
        const u64 epoch = device->completed_submission_count();
        std::erase_if(retired, [&](const Retired& r) {
            if (!all && epoch < r.ready_epoch) return false;
            device->destroy_buffer(r.buffer);
            return true;
        });
    }
};

} // namespace yr::render
