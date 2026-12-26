#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::render {

/// Bind-space character mesh in deform-layer joint order (at most 4 influences, weights > 0).
/// Tangents / uvs are optional (empty: (1, 0, 0, 1) / (0, 0)).
struct CharacterSkinMesh {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec4> tangents;
    std::vector<Vec2> uvs;
    std::vector<std::array<u32, 4>> joints;
    std::vector<Vec4> weights;
    std::vector<u32> indices;
    bool keep_rest = false; ///< Phase J-2b: keeps a CPU copy of the rest vertices for set_rest_surface
};

/// What the renderer needs for one skinned character instance this frame.
struct CharacterSkinView {
    rhi::BufferHandle vertex_buffer{};  ///< asset::Vertex layout; vertex + storage + BLAS input
    rhi::BufferHandle index_buffer{};   ///< u32 indices, shared by the mesh's instances
    rhi::BufferHandle prev_positions{}; ///< valid only when the deformation motion vector is meaningful
    u32 vertex_count = 0;
    u32 index_count = 0;
    /// Item 225: face shading record (PbrDeformData::face_shade), valid while a facial frame with
    /// shading is on the vertices. history_positions: previous-position buffer to bind with it.
    rhi::BufferHandle face_shade{};
    rhi::BufferHandle history_positions{};
};

/// Item 204: one soft tissue embedded vertex: vertex += sum weights[k] * node_offsets[nodes[k]]
/// (unused slots weight 0).
inline constexpr u32 kCharacterSoftEmbedNodes = 16;
struct CharacterSoftEmbed {
    u32 vertex = 0;
    std::array<u32, kCharacterSoftEmbedNodes> nodes{};
    std::array<f32, kCharacterSoftEmbedNodes> weights{};
};

/// Item 225: one vertex of the facial morph (lid_u / lid_v: eyelid coordinates of gbuffer_face.slang).
struct CharacterFaceVertex {
    u32 vertex = 0;
    f32 lid_u = 0.0f;
    f32 lid_v = 0.0f;
    f32 pad = 0.0f;
};
/// Item 225: per-frame values of that vertex (model space; neutral shading: occlusion 1, rest 0).
struct CharacterFaceFrame {
    Vec4 offset{0.0f, 0.0f, 0.0f, 1.0f}; ///< xyz morph offset (LBS-rotated), w ambient occlusion
    Vec4 normal{0.0f};                   ///< xyz morphed unit normal, w roughness increase
    Vec4 shadow{0.0f};                   ///< xyz shadow caster offset, w eyelid crease mask 0..1
};

struct CharacterSkinStats {
    u32 meshes = 0;
    u32 instances = 0;
    u32 dispatches_last_record = 0;
    u64 vertices_last_record = 0;
    u32 soft_dispatches_last_record = 0; ///< Item 204 embedding dispatches
    u64 soft_vertices_last_record = 0;
    u32 face_dispatches_last_record = 0; ///< Item 225 facial morph dispatches
    u64 face_vertices_last_record = 0;
};

/// Item 202 GPU linear blend skinning in the main frame (vs SkinnedMeshRenderer, which renders
/// offscreen on its own): one compute dispatch per queued instance writes the instance's own
/// asset::Vertex buffer, so PbrDrawItem (G-Buffer, CSM) and RtDrawItem (BLAS refit) consume it
/// like any mesh. Palettes go through a frame-epoch ring (no write to a buffer a frame in flight
/// still reads). Twist joints are ordinary palette entries (character_rig deform layer).
class CharacterSkinning {
public:
    CharacterSkinning();
    ~CharacterSkinning();
    CharacterSkinning(const CharacterSkinning&) = delete;
    CharacterSkinning& operator=(const CharacterSkinning&) = delete;

    /// Compiles shaders/skin/character_skin.slang (shader_dir empty: located from the cwd up).
    /// `device` must outlive this object.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const std::string& shader_dir = {});
    [[nodiscard]] bool initialized() const noexcept;
    /// Validates and uploads the rest mesh; returns a mesh id.
    [[nodiscard]] Result<u32> add_mesh(const CharacterSkinMesh& mesh, u32 joint_count);
    /// Creates an instance (own vertex + previous-position buffers, initialised to the rest pose).
    [[nodiscard]] Result<u32> add_instance(u32 mesh_id);
    /// Destroys the instance's buffers once frames in flight no longer read them.
    void remove_instance(u32 instance_id);
    /// Queues one palette (model * inverse bind per deform joint) for the next record().
    /// Instances with no queued palette keep last frame's vertices (URO skipped frame).
    [[nodiscard]] Result<void> set_palette(u32 instance_id, std::span<const Mat4> palette);
    /// Phase J-2b: this frame's corrected bind surface (pose correctives), after set_palette: it takes the rest
    /// mesh's place in the same dispatch, weights and tangents stay. Needs CharacterSkinMesh::keep_rest.
    [[nodiscard]] Result<void> set_rest_surface(u32 instance_id, std::span<const Vec3> positions, std::span<const Vec3> normals);
    /// Phase I-1b: queues one frame of CPU-deformed vertices (a sewn garment) instead of a palette: they take
    /// the rest mesh's place in the same dispatch, so motion vectors, G-Buffer, CSM and BLAS refit work as
    /// for a skinned mesh. Counts must equal the mesh's vertex count; its uvs stay.
    [[nodiscard]] Result<void> set_deformed_vertices(u32 instance_id, std::span<const Vec3> positions,
                                                     std::span<const Vec3> normals, std::span<const Vec4> tangents);
    /// Records the queued dispatches (open command list, outside a render pass) and clears the
    /// queue. Call once per frame before the passes that read the vertex buffers; each call is
    /// one frame of history.
    [[nodiscard]] Result<void> record(rhi::IRhiCommandList& cmd);
    /// Buffers of an instance; prev_positions is set only when a palette is queued for this frame
    /// and the instance was also skinned in the previous frame.
    [[nodiscard]] CharacterSkinView view(u32 instance_id) const noexcept;
    [[nodiscard]] CharacterSkinStats stats() const noexcept;
    /// Item 204 soft tissue: per-instance embedding (each vertex at most once; node indices into the
    /// offsets passed to set_soft_offsets). Empty clears it. The embedding pipeline is created on
    /// the first call, so instances without soft tissue never create it.
    [[nodiscard]] Result<void> set_soft_embedding(u32 instance_id, std::span<const CharacterSoftEmbed> entries, u32 node_count);
    /// Queues model-space node offsets (w unused) for the next record(). Applied by a second dispatch
    /// right after this frame's skinning of the instance; requires a palette queued this frame.
    [[nodiscard]] Result<void> set_soft_offsets(u32 instance_id, std::span<const Vec4> offsets);
    /// Item 225 facial morph, applied between skinning and the soft tissue embedding. set_face_vertices
    /// fixes the vertex list (each mesh vertex at most once; empty clears the stage), set_face_frame
    /// queues the values for the next record(); it requires a palette queued this frame. With
    /// `shading` false only positions move (item 221 look), normals and shading stay those of the skin.
    [[nodiscard]] Result<void> set_face_vertices(u32 instance_id, std::span<const CharacterFaceVertex> vertices);
    [[nodiscard]] Result<void> set_face_frame(u32 instance_id, std::span<const CharacterFaceFrame> frame, bool shading);
    /// Test helper: submits a copy and reads the instance's skinned positions back.
    [[nodiscard]] Result<std::vector<Vec3>> read_positions(u32 instance_id);
    /// Test helper: skinned normals and tangents (xyz) of the instance.
    [[nodiscard]] Result<std::vector<std::array<Vec3, 2>>> read_tangent_frames(u32 instance_id);
    void destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
