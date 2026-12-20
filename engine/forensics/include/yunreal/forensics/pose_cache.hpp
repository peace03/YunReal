#pragma once

// Item 205 (Phase D1-c): keyframe pose cache of the forensic timeline scrubber. Keyframes are taken
// at a fixed rate into a ring buffer (the last `duration_s` seconds): characters store their skinning
// palette (per joint rotation, translation, uniform scale = 32 B) plus the root transform, rigid
// bodies and debris pieces a transform track. Sampling a time is a pure function of the cache
// (nlerp / lerp between the two surrounding keyframes), so scrubbing back and forth any number of
// times yields bit-identical poses (state_hash). Nothing here runs physics: replay never simulates
// backwards.

#include "yunreal/core/types.hpp"

#include <span>
#include <vector>

namespace yr::forensics {

/// Rigid transform with uniform scale (a palette joint or a root / body pose).
struct PoseKey {
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 translation{0.0f};
    f32 scale = 1.0f;
};
static_assert(sizeof(PoseKey) == 32);

[[nodiscard]] PoseKey pose_key_from_matrix(const Mat4& m) noexcept;
[[nodiscard]] Mat4 pose_key_to_matrix(const PoseKey& k) noexcept;
/// Shortest-arc nlerp of rotation, lerp of translation and scale (t = 0 returns `a` exactly).
[[nodiscard]] PoseKey blend_pose_keys(const PoseKey& a, const PoseKey& b, f32 t) noexcept;

struct PoseCacheDesc {
    f32 record_hz = 30.0f;
    f32 duration_s = 20.0f;
};

struct PoseCacheStats {
    u32 keyframes = 0;    ///< stored (<= capacity)
    u32 capacity = 0;
    u32 tracks = 0;
    u32 joints = 0;       ///< palette joints over all tracks
    u64 bytes = 0;        ///< CPU memory of the key data
    f32 first_time = 0.0f;
    f32 last_time = 0.0f;
};

class PoseCache {
public:
    void reset(const PoseCacheDesc& desc);
    [[nodiscard]] const PoseCacheDesc& desc() const noexcept { return desc_; }

    /// Track of `id` (an entity / debris piece key) with `joints` palette joints (0 = rigid only).
    /// Created on first use; a track added after recording started holds its first key backwards.
    [[nodiscard]] u32 track(u64 id, u32 joints);
    [[nodiscard]] i32 find_track(u64 id) const noexcept;
    [[nodiscard]] u32 track_count() const noexcept { return static_cast<u32>(tracks_.size()); }
    [[nodiscard]] u64 track_id(u32 track) const noexcept { return tracks_[track].id; }
    [[nodiscard]] u32 track_joints(u32 track) const noexcept { return tracks_[track].joints; }

    /// True when `time` is due for a keyframe (first call, or >= previous key + 1 / record_hz).
    /// Starts the key: every track holds its previous values until recorded below.
    [[nodiscard]] bool begin_key(f32 time);
    void record(u32 track, const Mat4& root, std::span<const Mat4> palette = {});

    /// Pose of `track` at `time` (clamped to the recorded range). `palette_out` must have
    /// track_joints() entries (or be empty for rigid tracks). False when nothing is recorded.
    bool sample(u32 track, f32 time, Mat4& root_out, std::span<Mat4> palette_out) const;
    /// FNV-1a over every track's sampled root + palette at `time` (determinism check).
    [[nodiscard]] u64 state_hash(f32 time) const;
    [[nodiscard]] PoseCacheStats stats() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

private:
    struct Track {
        u64 id = 0;
        u32 joints = 0;
        bool fresh = true;         ///< not recorded yet
        std::vector<PoseKey> keys; ///< capacity * (1 + joints): root then palette per slot
    };
    [[nodiscard]] u32 slot_of(u32 ordinal) const noexcept { return (head_ + ordinal) % capacity_; }
    /// Ordinals (0 = oldest) of the keys around `time` and the blend weight between them.
    void locate(f32 time, u32& a, u32& b, f32& w) const noexcept;

    PoseCacheDesc desc_{};
    u32 capacity_ = 0;
    u32 head_ = 0;  ///< slot of the oldest key
    u32 count_ = 0;
    std::vector<f32> times_; ///< per slot
    std::vector<Track> tracks_;
    f32 next_time_ = 0.0f;
};

/// "Everything as VAT" comparison: bytes of vertex animation for `vertices` over `keyframes`
/// (16 B per vertex and frame: position + oct normal), vs PoseCache palettes.
[[nodiscard]] constexpr u64 vat_bytes(u64 vertices, u64 keyframes) noexcept { return vertices * keyframes * 16u; }

} // namespace yr::forensics
