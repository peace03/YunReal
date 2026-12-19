#pragma once

// Listener-centric ray-traced acoustics (item 175): a small triangle BVH built from static boxes,
// a time-accumulating listener ray tracer (room size -> Eyring RT60, enclosure, early reflection
// taps) and listener -> source sound paths (occlusion, transmission and edge diffraction).
// Public so tests and tools can check the geometry without a device; AudioEngine runs it on the
// audio thread from ECS box Colliders when AudioOptions::acoustics is on.

#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <vector>

namespace yr::audio {

inline constexpr f32 kSpeedOfSound = 343.3f;

/// Oriented box (world space). absorption: energy absorbed per bounce (0-1); transmission_db:
/// gain of sound passing through it (direct path through a wall).
struct AcousticBox {
    Vec3 center{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 half_extents{0.5f};
    f32 absorption = 0.1f;
    f32 transmission_db = -30.0f;
};

/// ECR-A01: static triangle geometry in world space (a mesh collider, a terrain heightfield).
/// Its upward-facing triangles hit from above count as ground: they reflect (early taps, volume)
/// but do not enclose the listener, so open terrain does not turn into a small room.
struct AcousticMesh {
    std::vector<Vec3> positions;
    std::vector<u32> indices; // triangle list
    f32 absorption = 0.1f;
    f32 transmission_db = -30.0f;
};

struct AcousticHit {
    f32 distance = 0.0f;
    Vec3 normal{0.0f, 1.0f, 0.0f}; // facing the ray origin
    u32 box = 0;                   // surface: boxes first, then meshes (index boxes().size() + mesh)
    bool ground = false;           // a mesh floor hit from above
};

class AcousticGeometry {
public:
    void build(const std::vector<AcousticBox>& boxes, const std::vector<AcousticMesh>& meshes = {});
    [[nodiscard]] bool empty() const noexcept { return tris_.empty(); }
    [[nodiscard]] u32 triangle_count() const noexcept { return static_cast<u32>(tris_.size()); }
    [[nodiscard]] const std::vector<AcousticBox>& boxes() const noexcept { return boxes_; }
    [[nodiscard]] bool is_box(u32 surface) const noexcept { return surface < boxes_.size(); }
    [[nodiscard]] f32 surface_absorption(u32 surface) const noexcept;
    [[nodiscard]] f32 surface_transmission_db(u32 surface) const noexcept;
    /// Highest surface under (x, z) (a ray cast down from above the geometry), nullopt when none.
    [[nodiscard]] std::optional<f32> top_height(f32 x, f32 z) const;

    /// Closest hit along origin + dir * t, 0 < t < max_distance (dir normalized).
    [[nodiscard]] std::optional<AcousticHit> raycast(const Vec3& origin, const Vec3& dir, f32 max_distance) const;
    /// True when the open segment a -> b is blocked.
    [[nodiscard]] bool occluded(const Vec3& a, const Vec3& b) const;
    /// Boxes crossed by the segment a -> b (each counted once, up to `out.size()`).
    u32 blockers(const Vec3& a, const Vec3& b, std::array<u32, 4>& out) const;
    /// The 12 edges of a box as endpoint pairs.
    [[nodiscard]] std::array<std::array<Vec3, 2>, 12> box_edges(u32 box) const;

private:
    struct Tri {
        Vec3 a, e1, e2, n;
        u32 box;
        bool floor = false; // mesh triangle within ~45 deg of horizontal
    };
    struct SurfaceMaterial {
        f32 absorption = 0.1f;
        f32 transmission_db = -30.0f;
    };
    struct Node {
        Vec3 lo, hi;
        u32 first = 0, count = 0; // leaf when count > 0, else children at first / first + 1
    };
    void split(u32 node, u32 depth);
    std::vector<AcousticBox> boxes_;
    std::vector<SurfaceMaterial> mesh_materials_;
    std::vector<Tri> tris_;
    std::vector<Node> nodes_;
};

/// Geometry-driven room estimate around the listener.
struct RoomEstimate {
    f32 rt60_s = 0.0f;
    f32 enclosure = 0.0f;  // fraction of rays hitting geometry within max range
    f32 absorption = 1.0f; // area-weighted mean (openings count as 1)
    f32 volume_m3 = 0.0f;
    f32 mean_free_path_m = 0.0f;
};

/// One early reflection tap (bus level): reflector direction relative to the listener.
struct EarlyTap {
    f32 delay_s = 0.0f;
    f32 gain = 0.0f;
    Vec3 direction{0.0f, 0.0f, -1.0f}; // world direction from listener to the reflector
};

/// Accumulates listener rays over frames (ring of the last `kHistory` rays).
class AcousticTracer {
public:
    static constexpr u32 kHistory = 256;
    static constexpr f32 kMaxRange = 80.0f;

    void reset();
    /// Casts `rays` new rays (low-discrepancy, continuing the previous sequence).
    void trace(const AcousticGeometry& geo, const Vec3& listener, u32 rays);
    [[nodiscard]] RoomEstimate room() const;
    /// Up to 6 reflectors (one per dominant normal axis), strongest first.
    [[nodiscard]] std::vector<EarlyTap> early_taps() const;
    [[nodiscard]] u32 samples() const noexcept { return count_; }

private:
    struct Sample {
        Vec3 dir{0.0f};
        f32 distance = 0.0f; // kMaxRange when open
        f32 cos_incidence = 1.0f;
        f32 absorption = 1.0f;
        Vec3 normal{0.0f};
        bool hit = false;
        bool ground = false;
    };
    std::array<Sample, kHistory> ring_{};
    u32 count_ = 0;
    u32 head_ = 0;
    u64 sequence_ = 0;
    Vec3 origin_{0.0f};
};

/// Listener -> source propagation through the geometry (box edges; ridges over mesh / terrain).
struct SoundPath {
    bool occluded = false;      // direct line blocked
    bool diffracted = false;    // a 1- or 2-edge path around the blocker was used
    Vec3 apparent_position{0.0f}; // where the voice should be placed (virtual source)
    f32 path_length_m = 0.0f;
    f32 gain = 1.0f;            // extra gain on top of distance attenuation
    f32 lowpass_hz = 20000.0f;  // band limit of the dominant path
};

/// Direct path if clear; otherwise the louder of transmission (box transmission_db, LPF) and
/// edge diffraction (Maekawa barrier attenuation at 250 Hz as gain, low-pass where it is 6 dB deeper).
[[nodiscard]] SoundPath find_sound_path(const AcousticGeometry& geo, const Vec3& listener, const Vec3& source);

/// Maekawa barrier attenuation (dB, positive) for path difference `delta_m` at `hz`.
[[nodiscard]] f32 maekawa_attenuation_db(f32 delta_m, f32 hz);

} // namespace yr::audio
