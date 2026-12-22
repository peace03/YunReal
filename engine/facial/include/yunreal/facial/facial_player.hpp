#pragma once

// Item 221 (Phase F2-a): lightweight facial player. Named layers (clip or static pose) are summed
// with per-layer weight, fade and channel mask, then clamped to [0, 1]; an optional procedural
// blink layer runs on top. Typical use: "emotion" (static pose, upper face + smile/frown),
// "speech" (baked lipsync clip, mouth mask), "blink".

#include "yunreal/core/types.hpp"
#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/facial_clip.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::facial {

enum class ChannelMask : u8 { All, Mouth, UpperFace };

[[nodiscard]] ArkitWeights channel_mask(ChannelMask m);

struct LayerOptions {
    f32 weight = 1.0f;
    f32 fade_in_s = 0.1f;
    f32 fade_out_s = 0.15f;
    bool loop = false;
    f32 start_s = 0.0f;
    f32 speed = 1.0f;
    ChannelMask mask = ChannelMask::All;
};

struct LayerInfo {
    std::string name;
    std::string clip;      ///< clip name, "" for a pose
    f32 time = 0.0f;
    f32 duration = 0.0f;
    f32 fade = 0.0f;       ///< current fade factor 0..1
    bool finished = false;
};

class FacialPlayer {
public:
    /// Replaces / starts a clip layer.
    void play(std::string_view layer, std::shared_ptr<const FacialClip> clip, const LayerOptions& options = {});
    /// Replaces / starts a static pose layer (e.g. emotion).
    void set_pose(std::string_view layer, const ArkitWeights& pose, const LayerOptions& options = {});
    /// Fades a layer out (0 = immediately) and removes it.
    void stop(std::string_view layer, f32 fade_out_s = -1.0f);
    void clear();
    /// Procedural blink: interval jittered by a seeded LCG (deterministic), 0 disables.
    void set_auto_blink(f32 mean_interval_s, u32 seed = 1);

    /// Advances layers and recomputes weights(). Finished non-looping clips hold their last frame
    /// until faded out.
    void update(f32 dt);

    [[nodiscard]] const ArkitWeights& weights() const noexcept { return weights_; }
    [[nodiscard]] bool playing(std::string_view layer) const;
    /// True while any clip layer has not reached its end.
    [[nodiscard]] bool any_clip_playing() const;
    [[nodiscard]] std::vector<LayerInfo> layers() const;
    [[nodiscard]] bool active() const noexcept { return !layers_.empty() || blink_interval_ > 0.0f; }

private:
    struct Layer {
        std::string name;
        std::shared_ptr<const FacialClip> clip;
        ClipSampler sampler;
        ArkitWeights pose{};
        ArkitWeights mask{};
        LayerOptions opt;
        f32 time = 0.0f;
        f32 fade = 0.0f;
        f32 fade_target = 1.0f;
        f32 fade_rate = 0.0f;
        bool finished = false;
    };
    Layer* find(std::string_view name);
    std::vector<Layer> layers_;
    ArkitWeights weights_{};
    ArkitWeights scratch_{};
    f32 blink_interval_ = 0.0f;
    f32 blink_timer_ = 0.0f;
    f32 blink_phase_ = -1.0f;
    u32 blink_rng_ = 1;
};

} // namespace yr::facial
