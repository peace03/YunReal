// Item 221 (Phase F2-a): facial layer mixer.

#include "yunreal/facial/facial_player.hpp"

#include <algorithm>
#include <cmath>

namespace yr::facial {

ArkitWeights channel_mask(ChannelMask m) {
    ArkitWeights w{};
    for (u32 i = 0; i < kArkitCount; ++i) {
        switch (m) {
        case ChannelMask::All: w[i] = 1.0f; break;
        case ChannelMask::Mouth: w[i] = arkit_is_mouth(i) ? 1.0f : 0.0f; break;
        case ChannelMask::UpperFace: w[i] = arkit_is_mouth(i) ? 0.0f : 1.0f; break;
        }
    }
    return w;
}

FacialPlayer::Layer* FacialPlayer::find(std::string_view name) {
    const auto it = std::ranges::find_if(layers_, [&](const Layer& l) { return l.name == name; });
    return it == layers_.end() ? nullptr : &*it;
}

void FacialPlayer::play(std::string_view layer, std::shared_ptr<const FacialClip> clip, const LayerOptions& options) {
    Layer* l = find(layer);
    if (!l) {
        layers_.push_back(Layer{.name = std::string(layer)});
        l = &layers_.back();
    } else {
        l->fade = std::min(l->fade, 1.0f); // keep the current fade level: crossfade into the new clip
    }
    l->clip = std::move(clip);
    l->sampler = ClipSampler(l->clip.get());
    l->mask = channel_mask(options.mask);
    l->opt = options;
    l->time = options.start_s;
    l->finished = false;
    l->fade_target = 1.0f;
    l->fade_rate = options.fade_in_s > 0.0f ? 1.0f / options.fade_in_s : 1e9f;
}

void FacialPlayer::set_pose(std::string_view layer, const ArkitWeights& pose, const LayerOptions& options) {
    play(layer, nullptr, options);
    Layer* l = find(layer);
    l->pose = pose;
}

void FacialPlayer::stop(std::string_view layer, f32 fade_out_s) {
    Layer* l = find(layer);
    if (!l) return;
    const f32 f = fade_out_s >= 0.0f ? fade_out_s : l->opt.fade_out_s;
    l->fade_target = 0.0f;
    l->fade_rate = f > 0.0f ? 1.0f / f : 1e9f;
}

void FacialPlayer::clear() {
    layers_.clear();
    weights_.fill(0.0f);
}

void FacialPlayer::set_auto_blink(f32 mean_interval_s, u32 seed) {
    blink_interval_ = std::max(0.0f, mean_interval_s);
    blink_rng_ = seed ? seed : 1u;
    blink_timer_ = blink_interval_;
    blink_phase_ = -1.0f;
}

void FacialPlayer::update(f32 dt) {
    dt = std::max(0.0f, dt);
    weights_.fill(0.0f);
    for (Layer& l : layers_) {
        // time (first, so a clip that ends this frame starts its fade-out this frame)
        if (l.clip) {
            l.time += dt * l.opt.speed;
            const f32 dur = l.clip->duration_s;
            if (l.opt.loop && dur > 0.0f) {
                l.time = std::fmod(l.time, dur);
            } else if (l.time >= dur) {
                l.time = dur;
                if (!l.finished) {
                    l.finished = true;
                    l.fade_target = 0.0f; // fade out after the end
                    l.fade_rate = l.opt.fade_out_s > 0.0f ? 1.0f / l.opt.fade_out_s : 1e9f;
                }
            }
            l.sampler.sample(l.time, scratch_);
        } else {
            scratch_ = l.pose;
        }
        const f32 step = l.fade_rate >= 1e9f ? 1.0f : l.fade_rate * dt; // 0 s fade: instant (also at dt 0)
        l.fade = l.fade < l.fade_target ? std::min(l.fade_target, l.fade + step) : std::max(l.fade_target, l.fade - step);
        const f32 w = l.opt.weight * l.fade;
        if (w <= 0.0f) continue;
        for (u32 i = 0; i < kArkitCount; ++i) weights_[i] += w * l.mask[i] * scratch_[i];
    }
    std::erase_if(layers_, [](const Layer& l) { return l.fade_target == 0.0f && l.fade <= 0.0f; });

    if (blink_interval_ > 0.0f) {
        if (blink_phase_ < 0.0f) {
            blink_timer_ -= dt;
            if (blink_timer_ <= 0.0f) {
                blink_phase_ = 0.0f;
                blink_rng_ = blink_rng_ * 1664525u + 1013904223u;
                const f32 r = static_cast<f32>(blink_rng_ >> 8) / static_cast<f32>(1u << 24); // 0..1
                blink_timer_ = blink_interval_ * (0.6f + 0.8f * r);
            }
        }
        if (blink_phase_ >= 0.0f) {
            constexpr f32 kBlinkS = 0.18f; // close 40 %, open 60 %
            blink_phase_ += dt;
            const f32 u = blink_phase_ / kBlinkS;
            const f32 b = u < 0.4f ? u / 0.4f : std::max(0.0f, 1.0f - (u - 0.4f) / 0.6f);
            weights_[arkit::eyeBlinkLeft] += b;
            weights_[arkit::eyeBlinkRight] += b;
            if (u >= 1.0f) blink_phase_ = -1.0f;
        }
    }
    for (f32& w : weights_) w = std::clamp(w, 0.0f, 1.0f);
}

bool FacialPlayer::playing(std::string_view layer) const {
    return std::ranges::any_of(layers_, [&](const Layer& l) { return l.name == layer; });
}

bool FacialPlayer::any_clip_playing() const {
    return std::ranges::any_of(layers_, [](const Layer& l) { return l.clip && !l.finished; });
}

std::vector<LayerInfo> FacialPlayer::layers() const {
    std::vector<LayerInfo> out;
    for (const Layer& l : layers_) {
        out.push_back({.name = l.name,
                       .clip = l.clip ? l.clip->name : std::string{},
                       .time = l.time,
                       .duration = l.clip ? l.clip->duration_s : 0.0f,
                       .fade = l.fade,
                       .finished = l.finished});
    }
    return out;
}

} // namespace yr::facial
