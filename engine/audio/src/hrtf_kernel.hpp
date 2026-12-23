#pragma once

// Brown & Duda (1998) structural binaural model as a plain kernel: used by the per-voice miniaudio
// node (HrtfNode) and by the bus mixer (one per sound).

#include "yunreal/core/types.hpp"

#include <array>

namespace yr::audio {

struct HrtfKernel {
    std::array<f32, 64> hist{};
    std::array<f32, 64> pinna_hist{};
    u32 pos = 0;
    bool primed = false;
    std::array<f32, 5> tau{}; // pinna delays (samples)
    std::array<f32, 2> itd{}; // per-ear delay (samples)
    std::array<f32, 2> x1{}, y1{};

    /// azimuth 0 = front, +pi/2 = right; elevation +pi/2 = up. `stereo` is written, interleaved.
    void process(const f32* mono, f32* stereo, u32 frames, f32 azimuth, f32 elevation, f32 rate);
};

} // namespace yr::audio
