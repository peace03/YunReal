#pragma once

// Item 175 custom miniaudio nodes:
//  - HrtfNode: mono -> binaural stereo, Brown & Duda (1998) structural model (spherical-head
//    ITD + head-shadow shelf per ear + pinna echoes for elevation). No measured HRIR data set.
//  - EarlyReflectionNode: stereo multi-tap delay fed by the world bus; taps come from the
//    listener ray tracer (one per dominant reflector), panned by reflector direction.
// Parameters are written by the update/audio thread and read by the mixing thread at block start.

#include "yunreal/audio/mixer.hpp"
#include "audio_internal.hpp"
#include "hrtf_kernel.hpp"

#include <array>
#include <atomic>

namespace yr::audio {

struct HrtfNode {
    ma_node_base base{};
    std::atomic<f32> azimuth_rad{0.0f};   // 0 front, +pi/2 right
    std::atomic<f32> elevation_rad{0.0f}; // +pi/2 up
    f32 rate = 48000.0f;
    HrtfKernel kernel; // state, mixing thread only
    // Phase G3-b: external renderer and the voice's slot in it (used for whole mixer blocks).
    const std::atomic<IBinauralRenderer*>* external = nullptr;
    u32 slot = 0;
    IBinauralRenderer* used = nullptr; // mixing thread
};

[[nodiscard]] ma_result hrtf_node_init(ma_node_graph* graph, u32 sample_rate, HrtfNode* node);
void hrtf_node_uninit(HrtfNode* node);
/// Direction of the source in listener space (right, up, forward), any length.
void hrtf_node_set_direction(HrtfNode* node, const Vec3& local_dir);

struct EarlyReflectionNode {
    static constexpr u32 kMaxTaps = 6;
    static constexpr u32 kMaxDelay = 16384; // frames (~0.34 s at 48 kHz)
    struct Taps {
        u32 count = 0;
        std::array<f32, kMaxTaps> delay{}; // frames
        std::array<f32, kMaxTaps> gain_l{};
        std::array<f32, kMaxTaps> gain_r{};
    };
    ma_node_base base{};
    std::atomic<u32> seq{0};
    Taps shared{}; // seqlock-protected
    // Mixing thread state.
    Taps current{};
    std::array<f32, kMaxDelay> line{};
    u32 pos = 0;
    f32 lp = 0.0f; // wall absorption low-pass state
};

[[nodiscard]] ma_result er_node_init(ma_node_graph* graph, EarlyReflectionNode* node);
void er_node_uninit(EarlyReflectionNode* node);
void er_node_set_taps(EarlyReflectionNode* node, const EarlyReflectionNode::Taps& taps);

} // namespace yr::audio
