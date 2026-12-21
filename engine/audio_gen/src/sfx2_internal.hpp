#pragma once

// Item 219 (Phase F1): internals shared by the v2 SFX sources.

#include "yunreal/audio_gen/sfx_v2.hpp"
#include "yunreal/core/rng.hpp"

#include <vector>

namespace yr::audio_gen::detail2 {

/// One damped sinusoid amp * r^n * sin(w n) laid out for the time-vectorised kernel: eight
/// consecutive samples of the complex phasor (lanes) and the eight-sample step multiplier.
struct alignas(32) ModeRun {
    f32 zr[8];
    f32 zi[8];
    f32 wr = 0.0f, wi = 0.0f;
    u32 chunks = 0; ///< eight-sample chunks to render
};

[[nodiscard]] ModeRun make_mode_run(f64 amp, f64 hz, f64 decay, f64 sample_rate, usize max_samples, f64 floor_amp);

/// Adds chunks [begin, begin + chunks) of every run into out (8 * chunks floats, block-relative)
/// and advances each run's phasor state, so consecutive blocks continue the sound (streaming).
/// Runs must be sorted by `chunks`, longest first.
void modal_block(ModeRun* runs, usize count, u32 begin, u32 chunks, f32* out);
/// AVX2 + FMA path (sfx2_modal_avx2.cpp); false when the CPU lacks it.
[[nodiscard]] bool cpu_has_avx2_fma();
void modal_block_avx2(ModeRun* runs, usize count, u32 begin, u32 chunks, f32* out);

/// A mode bank ready to render: sorted runs, the contact-noise burst and the length.
struct ModalRender {
    std::vector<ModeRun> runs;
    std::vector<f32> noise;   ///< contact noise, added at the start
    usize frames = 0;         ///< sound length (fade over the last 5 ms)
};
[[nodiscard]] ModalRender prepare_modal(const ModalBank& bank, const ModalMaterial& material, f32 sample_rate, u64 seed);
/// Renders frames [pos, pos + n) of `r` (pos multiple of 8) into out (overwrites, n <= what is left).
void render_modal_frames(ModalRender& r, usize pos, usize n, f32* out, f32 sample_rate);

/// Mode frequencies (ratios to the fundamental), gains and decay of a material's shape formula.
struct FormulaMode {
    f32 ratio;
    f32 gain;
};
[[nodiscard]] std::vector<FormulaMode> formula_modes(const ModalMaterial& m, u32 count, f32 position, bool split, Rng* jitter);
[[nodiscard]] f32 material_decay(const ModalMaterial& m, f32 hz);

/// Layer renderers (sfx2_layers.cpp / sfx2_friction.cpp). Each adds into `out` (mono, already
/// sized to the recipe length) starting at layer.at_s.
void render_layer(const SfxLayer& layer, f32 fs, Rng& rng, u64 seed, std::vector<f32>& out);
void render_friction(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);
void render_scrape(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);
void render_flow(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);

/// Effect chain (sfx2_fx.cpp): subharmonic, saturation, 3-band compressor, early reflections.
void apply_fx(const SfxFx& fx, f32 fs, std::vector<f32>& io);

/// Strength 0..1 from an impulse in N*s (log scale 0.5 .. 60).
[[nodiscard]] f32 impulse_strength(f32 impulse);

} // namespace yr::audio_gen::detail2
