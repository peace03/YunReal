#pragma once

// Item 215 (Phase E5): WAV quality gate. Catches the mechanical faults that make a generated sound
// unusable before anyone listens: silence, clipping (samples at / beyond full scale and the flat
// tops a clipped waveform leaves even after it is turned down), over-level (true peak, integrated
// loudness), DC offset, single-sample clicks and, for prompts that ask for a pitched sound, a
// noise-like spectrum. A generator judges both the raw model output and the post-processed audio
// (normalisation hides silence and clipping). It cannot judge whether a sound matches its prompt.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace yr::audio_gen {

struct WavGateLimits {
    f32 silent_block_dbfs = -60.0f;  ///< a 50 ms block quieter than this (RMS) counts as silent
    f32 silent_peak_dbfs = -60.0f;   ///< the whole render under this peak is silent outright
    f32 max_silent_share = 0.85f;    ///< more silent blocks than this share fails ("mostly_silent")
    f32 max_true_peak_dbtp = -0.5f;  ///< 4x oversampled true peak above this fails ("over_level")
    f32 max_loudness_lufs = -8.0f;   ///< integrated loudness (BS.1770 K-weighted, gated) above fails
    u32 clip_fail_runs = 3;          ///< flat-top runs from this many fail ("clipped")
    u32 max_overs = 0;               ///< samples at / beyond full scale (|x| >= 0.9999) allowed
    f32 max_dc_offset = 0.05f;       ///< |mean| above this fails ("dc_offset")
    u32 max_clicks = 2;              ///< single-sample spikes allowed
    f32 max_tonal_flatness = 0.25f;  ///< energy-weighted spectral flatness limit when `tonal`
    f32 max_seam_level_db = 6.0f;    ///< `loop`: seam level step allowed even in a file with a flat level
};

struct WavGateOptions {
    WavGateLimits limits;
    bool tonal = false; ///< the prompt promised a pitched sound (beep, chime, laser...)
    bool loop = false;  ///< the file is meant to repeat: also judge the wrap from its end to its start
};

struct WavGateReport {
    bool pass = true;
    std::string verdict = "pass";      ///< pass | fail
    std::vector<std::string> failures; ///< codes: silent, mostly_silent, clipped, overs, over_level,
                                       ///< too_loud, dc_offset, clicks, noisy_tone, loop_seam, empty
    f32 duration_s = 0.0f;
    u32 sample_rate = 0;
    u32 channels = 0;
    f32 peak_dbfs = -120.0f;
    f32 true_peak_dbtp = -120.0f;
    f32 rms_dbfs = -120.0f;
    f32 loudness_lufs = -120.0f;  ///< -120 when too short / silent to meter
    f32 silent_share = 0.0f;
    u32 overs = 0;
    u32 flat_runs = 0;
    u32 clicks = 0;
    f32 dc_offset = 0.0f;
    f32 spectral_flatness = 0.0f; ///< 0 = pure tone, 1 = white noise (100 Hz - 10 kHz, energy weighted)
    /// `loop` only. Sample step across the wrap over the 99.9th percentile step inside the file.
    f32 seam_jump_ratio = 0.0f;
    /// `loop` only. 50 ms RMS level difference between the last and first window of the file.
    f32 seam_level_db = 0.0f;
};

/// Judges interleaved float PCM (values may exceed +-1, as in a float WAV).
[[nodiscard]] WavGateReport verify_pcm(const audio::PcmSnapshot& pcm, const WavGateOptions& options = {});

/// Reads a RIFF WAV (PCM 16 / 24 / 32-bit or IEEE float 32) into float PCM. Float files keep
/// samples beyond full scale.
[[nodiscard]] Result<audio::PcmSnapshot> read_wav(const std::filesystem::path& path);

/// Writes float PCM as a 32-bit IEEE float WAV (keeps over-level samples) or 16-bit PCM.
[[nodiscard]] Result<void> write_wav(const std::filesystem::path& path, const audio::PcmSnapshot& pcm,
                                     bool float32 = false);

[[nodiscard]] Result<WavGateReport> verify_wav(const std::filesystem::path& path,
                                               const WavGateOptions& options = {});

/// Post chain of the generators: DC block, trim leading / trailing silence (keeps `pad_s`), fades,
/// peak normalisation to `peak_dbfs` and a loudness ceiling of `max_lufs` (integrated).
void finish_pcm(audio::PcmSnapshot& pcm, f32 peak_dbfs = -3.0f, f32 pad_s = 0.05f, f32 max_lufs = -16.0f);

} // namespace yr::audio_gen
