#pragma once

// Item 219 (Phase F1): procedural SFX v2. Physically based modal synthesis (material mode tables:
// frequency ratio, decay rate, gain; a Hertz-contact exciter), three-layer recipes (transient
// 0-15 ms, body 15-300 ms, tail 300 ms+), a nonlinear / dynamics / early-reflection effect chain,
// stick-slip friction with a waveguide tube, rough-surface scraping and Strouhal flow noise.
// Materials and recipes are small JSON presets (engine/audio_gen/presets, embedded at build time,
// overridable at run time). v1 (sfx.hpp) stays the default; v2 is opt-in (GenerateOptions::
// sfx_version = 2, MCP "version": 2, ImpactAudio clip "modal:<material>"). No ML model, no sample.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

/// One mode of a material table: frequency ratio to the fundamental, decay rate (1/s, amplitude
/// e^-decay*t) at the reference size, and relative gain at a typical strike.
struct ModalMode {
    f32 ratio = 1.0f;
    f32 decay = 1.0f;
    f32 gain = 1.0f;
};

/// Material preset (JSON). Without a `table` the modes come from the shape formula; the
/// Analysis-by-Synthesis fit (audio.modal_fit) writes a table from a dense reference render.
struct ModalMaterial {
    std::string name;
    std::string description;
    std::string shape = "plate";     ///< bar | plate | ring | casing | slab (formula family)
    f32 base_hz = 400.0f;            ///< fundamental at size_m == ref_size_m
    f32 ref_size_m = 0.3f;
    f32 ref_mass_kg = 1.0f;          ///< mass of the reference object (size ~ cbrt(mass / ref))
    f32 size_exponent = 1.0f;        ///< f ~ (ref_size / size)^exponent
    f32 aspect = 1.37f;              ///< plate / slab: side ratio; wood: grain stiffness ratio
    f32 loss_factor = 1e-3f;         ///< eta: decay = pi * f * eta (internal friction)
    f32 decay_floor = 2.0f;          ///< 1/s support / radiation floor
    f32 air_decay = 0.0f;            ///< 1/s added per (f / 10 kHz)^2
    f32 split = 0.0f;                ///< degenerate-pair splitting (ring / casing beating)
    f32 freq_jitter = 0.01f;         ///< per-seed mistuning (fraction)
    f32 gain_tilt = 0.5f;            ///< gains ~ ratio^-tilt
    f32 max_hz = 16000.0f;
    u32 default_modes = 48;
    f32 contact_ms = 0.3f;           ///< Hertz contact time at 1 m/s (scales v^-1/5)
    f32 contact_noise = 0.15f;       ///< broadband contact click level
    f32 noise_hp_hz = 2000.0f;
    f32 max_seconds = 1.5f;          ///< one-shot length cap (runtime cost bound)
    std::vector<ModalMode> table;    ///< optional explicit modes (AbS fit), strongest first
};

/// Physical impact parameters, continuous (from physics::ContactImpact + body mass / size).
struct ModalImpact {
    std::string material = "metal";
    f32 impulse = 5.0f;        ///< N*s
    f32 speed = 2.0f;          ///< approach speed along the normal, m/s
    f32 mass = 0.0f;           ///< kg (heavier: lower, duller contact); 0 = from size / reference
    f32 size = 0.0f;           ///< m, 0 = from mass and the material reference
    f32 position = 0.31f;      ///< strike position 0..1 along the object (mode shape gains)
    f32 strength = -1.0f;      ///< 0..1 override; < 0 = from impulse (log scale, 0.5 .. 60 N*s)
    u32 modes = 0;             ///< 0 = material default (clamped 8 .. 128)
    u64 seed = 1;
    bool v21 = false;          ///< item 226: multirate + masked-mode culling; sparse tables get richer
};

/// One layer of a v2 recipe. `type` selects the generator; unused fields are ignored.
struct SfxLayer {
    std::string type;            ///< transient | modal | sub | noise | tone | grains | friction | scrape | flow
    std::string role = "body";   ///< transient | body | tail (metrics and documentation)
    f32 at_s = 0.0f;             ///< start offset
    f32 length_s = 0.0f;         ///< 0 = from the envelope
    f32 level = 1.0f;
    f32 attack_ms = 0.5f;
    f32 hold_ms = 0.0f;
    f32 decay_ms = 120.0f;       ///< to -60 dB
    f32 hz = 0.0f;               ///< pitch / filter centre at the start
    f32 end_hz = 0.0f;           ///< ... at the end of sweep_ms (0 = constant)
    f32 sweep_ms = 0.0f;
    f32 q = 0.7f;
    f32 lp_hz = 0.0f;            ///< 0 = off
    f32 lp_end_hz = 0.0f;
    f32 hp_hz = 0.0f;
    std::vector<std::array<f32, 3>> formants; ///< {hz, q, gain} band-pass resonators (noise / tone)
    // modal
    std::string material;
    f32 size = 0.0f;
    f32 speed = 3.0f;
    f32 strength = 0.8f;         ///< modal strike 0..1; flow: low rumble level
    f32 position = 0.31f;
    u32 modes = 0;
    u32 strikes = 1;             ///< bounces (casing drop): interval shrinks by restitution
    f32 interval_ms = 120.0f;
    f32 restitution = 0.55f;
    // tone
    std::string wave = "saw";    ///< sine | saw | square | triangle
    f32 duty = 0.5f;
    std::vector<f32> steps;      ///< arpeggio pitch ratios, one per step_ms
    f32 step_ms = 0.0f;
    f32 vibrato_hz = 0.0f;
    f32 vibrato_depth = 0.0f;
    u32 unison = 1;
    f32 detune = 0.0f;           ///< unison spread (fraction)
    f32 repeat_hz = 0.0f;        ///< restarts the sweep (alarm)
    // grains (Poisson tail)
    f32 rate_hz = 40.0f;
    f32 rate_decay_s = 0.4f;
    f32 min_hz = 800.0f;
    f32 max_hz = 6000.0f;
    f32 grain_ms = 8.0f;
    std::string grain = "ping";  ///< ping | modal | noise | drop
    // friction / scrape / flow
    f32 velocity = 0.2f;         ///< sliding speed (m/s) or flow speed (m/s) at the start
    f32 end_velocity = 0.2f;
    f32 mu_static = 0.6f;
    f32 mu_dynamic = 0.3f;
    f32 stribeck = 0.01f;        ///< m/s
    f32 normal = 30.0f;          ///< N
    f32 stiffness = 4.0e4f;      ///< N/m contact spring
    f32 tube_hz = 0.0f;          ///< waveguide resonance (0 = none)
    f32 tube_feedback = 0.9f;
    std::vector<f32> diameters_mm; ///< flow: obstacle / nozzle sizes (Strouhal tones)
    f32 strouhal = 0.2f;
    f32 turbulence = 0.3f;
    f32 law = 8.0f;              ///< flow level ~ U^law (jet noise 8, edge tones ~6)
};

struct SfxFx {
    f32 drive = 0.0f;            ///< tanh soft clip drive (0 = off)
    f32 bias = 0.0f;             ///< asymmetry (even harmonics)
    f32 subharmonic = 0.0f;      ///< octave-down level (0 = off)
    f32 sub_lp_hz = 140.0f;
    bool compress = false;       ///< 3-band compressor
    f32 comp_threshold_db = -18.0f;
    f32 comp_ratio = 3.0f;
    f32 xover_low_hz = 220.0f;
    f32 xover_high_hz = 2800.0f;
    f32 room_wet = 0.0f;         ///< early reflections (0 = off)
    std::array<f32, 3> room{7.0f, 3.2f, 9.0f}; ///< shoebox metres
    f32 room_absorption = 0.35f;
};

struct SfxPresetV2 {
    std::string name;
    std::string description;
    std::vector<std::string> keywords;
    std::string v1;              ///< closest v1 recipe (comparison), "" = none
    bool tonal = false;
    f32 seconds = 1.0f;
    f32 jitter = 0.08f;          ///< per-seed parameter variation
    std::vector<SfxLayer> layers;
    SfxFx fx;
};

// ---- presets -------------------------------------------------------------------------------

[[nodiscard]] const std::vector<ModalMaterial>& modal_materials();
[[nodiscard]] const ModalMaterial* find_modal_material(std::string_view name);
[[nodiscard]] const std::vector<SfxPresetV2>& sfx_v2_presets();
[[nodiscard]] const SfxPresetV2* find_sfx_v2_preset(std::string_view name);
/// Adds / replaces presets from JSON text (a ModalMaterial or an SfxPresetV2 object, told apart by
/// the "layers" key). Not thread-safe against concurrent renders: load at start-up.
[[nodiscard]] Result<std::string> load_sfx_v2_preset_json(std::string_view json);
/// Loads every *.json under `dir` (materials/ and sfx/ subfolders included).
[[nodiscard]] Result<u32> load_sfx_v2_preset_dir(const std::filesystem::path& dir);
[[nodiscard]] std::string modal_material_to_json(const ModalMaterial& m);

/// v2 recipe for a prompt (keyword table of the v2 presets + v1 modifiers short / long / low /
/// high / big / small / metal / wood / glass ...). `seed` jitters the recipe (0 = none).
[[nodiscard]] Result<SfxPresetV2> sfx_v2_from_prompt(std::string_view prompt, u64 seed);

// ---- rendering -------------------------------------------------------------------------------

/// Renders a v2 recipe (mono). Raw output: no normalisation (see finish_pcm).
[[nodiscard]] Result<audio::PcmSnapshot> render_sfx_v2(const SfxPresetV2& preset, u32 sample_rate = 48000, u64 seed = 1,
                                                     bool v21 = false); ///< v21: item 226 per-seed variation

/// Mode bank of one impact (frequencies Hz, decay 1/s, amplitudes) after the exciter filter.
struct ModalBank {
    std::vector<f32> hz;
    std::vector<f32> decay;
    std::vector<f32> amp;
    f32 seconds = 0.0f;     ///< render length (cap or -70 dB)
    f32 contact_s = 0.0f;   ///< Hertz contact time
    f32 strength = 0.0f;
    bool v21 = false;       ///< one-shot renders through the v2.1 path
};
[[nodiscard]] Result<ModalBank> build_modal_bank(const ModalImpact& impact, f32 sample_rate);
/// Whole one-shot impact (mode bank + contact noise), mono. Adds into `out` from `offset`.
void render_modal_bank(const ModalBank& bank, const ModalMaterial& material, f32 sample_rate, u64 seed,
                       std::vector<f32>& out, usize offset = 0);
[[nodiscard]] Result<audio::PcmSnapshot> render_modal_impact(const ModalImpact& impact, u32 sample_rate = 48000);
/// True when the modal kernel runs its AVX2 + FMA path (CPUID); results then differ from the
/// portable path in the last bits (deterministic per machine).
[[nodiscard]] bool modal_kernel_uses_avx2();

/// Streaming modal impact for the real-time path (an audio::SynthVoice): create() builds the mode
/// bank (the per-event cost); render() continues the phasors block by block on the mixing thread
/// (kModalVoiceBlock frames per kernel call, no allocation after create()).
inline constexpr usize kModalVoiceBlock = 256;
class ModalVoice final : public audio::SynthVoice {
public:
    [[nodiscard]] static Result<std::unique_ptr<ModalVoice>> create(const ModalImpact& impact, u32 sample_rate = 48000);
    ~ModalVoice() override;
    ModalVoice(const ModalVoice&) = delete;
    ModalVoice& operator=(const ModalVoice&) = delete;
    u32 render(f32* mono, u32 frames) override;
    [[nodiscard]] usize total_frames() const;

private:
    ModalVoice();
    struct State;
    std::unique_ptr<State> s_;
};

/// "modal:<material>[?impulse=..&speed=..&mass=..&size=..&strength=..&position=..&modes=..&seed=..&v21=1]".
[[nodiscard]] Result<ModalImpact> parse_modal_clip(std::string_view clip);

// ---- Analysis-by-Synthesis -------------------------------------------------------------------

/// Dense physical reference of a material (the shape formula with `reference_modes` modes,
/// degenerate splitting and mode-shape gains), rendered at `sample_rate`.
[[nodiscard]] Result<audio::PcmSnapshot> render_modal_reference(const ModalMaterial& material, u32 reference_modes,
                                                                u32 sample_rate = 48000, f32 seconds = 2.0f);
/// Peak picking (zero-padded FFT of the first frames, parabolic interpolation) and per-peak decay
/// fit over the STFT. Returns up to `max_modes` modes in Hz / (1/s) / linear amplitude, strongest
/// (energy = amp^2 / decay) first.
struct FittedMode {
    f32 hz = 0.0f;
    f32 decay = 0.0f;
    f32 amp = 0.0f;
};
[[nodiscard]] std::vector<FittedMode> analyze_modes(const audio::PcmSnapshot& pcm, u32 max_modes);
/// Fits a material table from a render of `material` (Analysis-by-Synthesis): returns a copy with
/// `table` filled (ratios to the lowest fitted mode).
[[nodiscard]] Result<ModalMaterial> fit_modal_material(const ModalMaterial& material, const audio::PcmSnapshot& reference,
                                                       u32 max_modes);

} // namespace yr::audio_gen
