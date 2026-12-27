// Item 221 (Phase F2-a): shared state of the procedural face shape builder (face_landmarks.cpp,
// face_shapes.cpp). Coordinates are local to the head: x = character's left, y = up, z = forward,
// origin = head joint.
#pragma once

#include "yunreal/facial/face_shapes.hpp"

#include <array>
#include <functional>
#include <span>
#include <vector>

namespace yr::facial::detail {

struct Polyline {
    std::vector<Vec2> pts;           ///< (x, y) sorted by x
    [[nodiscard]] f32 at(f32 x) const;
};

struct Opening {
    std::vector<u32> interior;        ///< back-facing vertices of the cavity
    std::vector<u32> rim;             ///< front-facing vertices adjacent to the cavity
    std::vector<u32> rim_upper;
    std::vector<u32> rim_lower;
    Vec3 center{0.0f};
    f32 half_width = 0.0f;
    Polyline upper;                   ///< rim height by x (upper margin / upper lip)
    Polyline lower;
    Vec3 corner_left{0.0f};           ///< mouth only
    Vec3 corner_right{0.0f};
};

struct FaceFrame {
    Vec3 origin{0.0f};
    Vec3 left{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    Vec3 fwd{0.0f, 0.0f, 1.0f};
    [[nodiscard]] Vec3 to_local(const Vec3& p) const;
    [[nodiscard]] Vec3 dir_to_world(const Vec3& d) const;
};

struct FaceModel {
    FaceFrame frame;
    std::vector<Vec3> local;          ///< every mesh vertex in head-local coordinates
    std::vector<Vec3> local_normal;
    std::vector<f32> head;            ///< head weight
    std::vector<u8> in_head;
    std::vector<u8> interior;         ///< member of any opening's cavity
    Opening mouth;
    Opening eye[2];                   ///< 0 = left (+x), 1 = right
    Vec3 nose_tip{0.0f};
    Vec3 chin{0.0f};
    Vec3 pivot{0.0f};
    f32 head_height = 0.0f;
    f32 scale = 1.0f;                 ///< head_height / 0.25 m
};

/// Finds the head frame, openings and landmarks. Fails when the mesh has no recognisable mouth /
/// eye cavities in front of the head joint.
[[nodiscard]] Result<FaceModel> analyse_face(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                             std::span<const f32> head_weight, const FaceBuildParams& params);

/// Phase J-4 (face_refine.cpp): splits the edges longer than `limit(midpoint)` until none is left (at most `passes`
/// rounds). New vertices lie on a curved patch through both ends; vertices at one place stay at one place.
struct RefinedMesh {
    std::vector<Vec3> positions, normals;
    std::vector<u32> indices;
    std::vector<std::array<u32, 2>> parents;
};
[[nodiscard]] RefinedMesh refine_mesh(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                      const std::function<f32(const Vec3&)>& limit, u32 passes);

/// Phase J-4b (face_fairing.cpp): removes shape shorter than `length` (per vertex, 0 = the vertex stays). `same` = the
/// first vertex at the place of each (seams move as one).
struct FairingReport {
    u32 vertices = 0, iterations = 0;
    f32 max_move = 0.0f;
};
FairingReport fair_mesh(std::span<Vec3> positions, std::span<const u32> indices, std::span<const f32> length, std::span<const u32> same,
                        u32 max_iterations = 500);

} // namespace yr::facial::detail
