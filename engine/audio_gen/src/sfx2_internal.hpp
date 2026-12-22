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

/// Item 226 (v2.1) second-order form: zr = y[0..7], zi = y[8..15], per lane
/// y[n + 16] = wr * y[n + 8] - wi * y[n] (wr = 2 r^8 cos 8w, wi = r^16). Two operations per chunk
/// instead of the phasor's four; same sorting and state rules as modal_block.
void modal2_block(ModeRun* runs, usize count, u32 chunks, f32* out);
void modal2_block_avx2(ModeRun* runs, usize count, u32 chunks, f32* out);
/// Item 226 polyphase upsampling by `factor` (2, 4 or 8): dst[n] += sum_t taps[n % factor][t] *
/// src[n / factor + t]. `count` is a multiple of 8; src needs count / factor + 16 samples.
void upsample_add(const f32* src, const f32 (*taps)[8], u32 factor, f32* dst, usize count);
void upsample_add_avx2(const f32* src, const f32 (*taps)[8], u32 factor, f32* dst, usize count);

/// A mode bank ready to render: sorted runs, the contact-noise burst and the length.
struct ModalRender {
    std::vector<ModeRun> runs;
    std::vector<f32> noise;   ///< contact noise, added at the start
    usize frames = 0;         ///< sound length (fade over the last 5 ms)
};
[[nodiscard]] ModalRender prepare_modal(const ModalBank& bank, const ModalMaterial& material, f32 sample_rate, u64 seed);
/// Renders frames [pos, pos + n) of `r` (pos multiple of 8) into out (overwrites, n <= what is left).
void render_modal_frames(ModalRender& r, usize pos, usize n, f32* out, f32 sample_rate);

/// Contact noise burst of a strike (empty when the material has none).
[[nodiscard]] std::vector<f32> contact_noise(const ModalBank& bank, const ModalMaterial& material, f32 sample_rate,
                                             u64 seed, usize frames);

/// Item 226 (v2.1) one-shot: overwrites `out` with the whole sound (bank.seconds).
void render_modal_v21(const ModalBank& bank, const ModalMaterial& material, f32 sample_rate, u64 seed,
                      std::vector<f32>& out);

/// Item 226: per-layer seed variation of the sub punch (start phase, smooth random pitch wobble).
struct LayerVar {
    f32 phase = 0.0f;
    f32 wobble_hz = 0.0f;
    f32 wobble_depth = 0.0f;
    u64 seed = 1;
};
/// Low-discrepancy (Kronecker) variation of a recipe's pitch drops, densities, band centres and onsets.
void vary_recipe_v21(SfxPresetV2& preset, u64 seed, std::vector<LayerVar>& vars);
/// All-pass phase dispersion per layer; tail layers also get random peak / notch colouring.
void colour_layer_v21(const SfxLayer& layer, f32 sample_rate, Rng& rng, std::vector<f32>& io);

/// Mode frequencies (ratios to the fundamental), gains and decay of a material's shape formula.
struct FormulaMode {
    f32 ratio;
    f32 gain;
};
[[nodiscard]] std::vector<FormulaMode> formula_modes(const ModalMaterial& m, u32 count, f32 position, bool split, Rng* jitter);
[[nodiscard]] f32 material_decay(const ModalMaterial& m, f32 hz);

/// Layer renderers (sfx2_layers.cpp / sfx2_friction.cpp). Each adds into `out` (mono, already
/// sized to the recipe length) starting at layer.at_s.
void render_layer(const SfxLayer& layer, f32 fs, Rng& rng, u64 seed, std::vector<f32>& out,
                  const LayerVar* var = nullptr);
void render_friction(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);
void render_scrape(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);
void render_flow(const SfxLayer& layer, f32 fs, Rng& rng, std::vector<f32>& out, usize start, usize count);

/// Effect chain (sfx2_fx.cpp): subharmonic, saturation, 3-band compressor, early reflections.
/// `var` (v2.1) jitters the early-reflection tap delays and polarity; null = v2.
void apply_fx(const SfxFx& fx, f32 fs, std::vector<f32>& io, Rng* var = nullptr);

/// Strength 0..1 from an impulse in N*s (log scale 0.5 .. 60).
[[nodiscard]] f32 impulse_strength(f32 impulse);

} // namespace yr::audio_gen::detail2
