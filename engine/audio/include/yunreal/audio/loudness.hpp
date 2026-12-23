#pragma once

// ITU-R BS.1770-4 measures shared by the mixer (loudness normalisation, limiter tests) and the WAV gate.

#include "yunreal/core/types.hpp"

#include <span>

namespace yr::audio {

/// Integrated loudness (K-weighting, 400 ms blocks with 75% overlap, -70 LUFS and -10 LU gates) of
/// interleaved PCM (first two channels). Sounds under 400 ms count as one block. -120 = silent.
[[nodiscard]] f32 integrated_lufs(std::span<const f32> samples, u32 channels, u32 sample_rate);

/// Linear true peak over all channels, `oversample` (2-16) times windowed-sinc oversampling. The
/// default follows BS.1770-4 Annex 2; tests use 16 to check the limiter against a finer meter.
[[nodiscard]] f32 true_peak(std::span<const f32> samples, u32 channels, u32 oversample = 4, u32 taps = 12);

} // namespace yr::audio
