#pragma once

// Item 221 (Phase F2-a): keyframed ARKit weight clip (`*.yfacial.json`). Baked offline (Audio2Face-3D
// or the viseme fallback), so the runtime cost is only sampling: per channel a monotonic cursor
// (O(1) amortised while playing forward) and a linear or Catmull-Rom segment.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/facial/arkit.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::facial {

struct FacialKey {
    f32 t = 0.0f;
    f32 v = 0.0f;
};

struct FacialTrack {
    std::string channel;            ///< ARKit name
    std::vector<FacialKey> keys;    ///< strictly increasing t
};

/// Emotion label over a time range (metadata of the bake; the weights are already in the tracks).
struct FacialEmotionKey {
    f32 t = 0.0f;
    std::string emotion;            ///< neutral | joy | anger | sadness | amazement | ... (A2F names)
    f32 strength = 0.0f;
};

struct FacialClip {
    u32 version = 1;
    std::string name;
    std::string source;             ///< "a2f3d-v2.3-mark" | "viseme-fallback" | "manual"
    std::string interp = "linear";  ///< linear | cubic (Catmull-Rom)
    f32 duration_s = 0.0f;
    f32 fps = 30.0f;                ///< bake rate before key reduction
    std::string audio;              ///< WAV the clip was baked from (relative to the clip file)
    std::vector<FacialEmotionKey> emotions;
    std::vector<FacialTrack> tracks;
};

/// Validation: channel names, sorted keys, finite values, duration >= last key.
[[nodiscard]] Result<void> validate_clip(const FacialClip& clip);
[[nodiscard]] Result<FacialClip> load_clip(const std::filesystem::path& path);
[[nodiscard]] Result<FacialClip> parse_clip(std::string_view json);
[[nodiscard]] Result<std::string> clip_to_json(const FacialClip& clip);
[[nodiscard]] Result<void> save_clip(const FacialClip& clip, const std::filesystem::path& path);

/// Dense frames (rows = frames at `fps`, 52 columns) -> one track per channel that ever exceeds
/// `min_value`. Keys are reduced greedily: a key is dropped when linear interpolation between the
/// kept neighbours stays within `tolerance` of every dropped sample.
[[nodiscard]] FacialClip clip_from_frames(std::span<const ArkitWeights> frames, f32 fps, f32 tolerance = 0.01f, f32 min_value = 0.01f);

/// Channel-indexed view of a clip for sampling (track per ARKit channel or none).
class ClipSampler {
public:
    ClipSampler() = default;
    explicit ClipSampler(const FacialClip* clip);
    /// Weights at time t (clamped to the clip). Missing channels are 0.
    void sample(f32 t, ArkitWeights& out);
    [[nodiscard]] const FacialClip* clip() const noexcept { return clip_; }

private:
    const FacialClip* clip_ = nullptr;
    std::array<i32, kArkitCount> track_{};
    std::array<u32, kArkitCount> cursor_{};
    bool cubic_ = false;
};

} // namespace yr::facial
