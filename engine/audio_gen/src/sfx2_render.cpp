// Item 219 (Phase F1): v2 recipe renderer: every layer (normalised to its own peak = level) is
// mixed into one mono buffer of `seconds`, then the effect chain runs (sub, saturation, 3-band
// compressor, early reflections). Raw output; the generator's finish_pcm normalises it.

#include "sfx2_dsp.hpp"
#include "sfx2_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio_gen {

Result<audio::PcmSnapshot> render_sfx_v2(const SfxPresetV2& p, u32 sample_rate, u64 seed, bool v21) {
    static constexpr std::string_view kTypes[] = {"transient", "modal", "sub", "noise", "tone", "grains", "friction", "scrape", "flow"};
    if (!(p.seconds > 0.0f) || p.seconds > 30.0f || p.layers.empty()) {
        return make_error(ErrorCode::InvalidArgument, "v2 SFX preset needs layers and 0 < seconds <= 30.", p.name);
    }
    if (sample_rate < 8000 || sample_rate > 192000) return make_error(ErrorCode::InvalidArgument, "Sample rate out of range.");
    for (const SfxLayer& l : p.layers) {
        if (std::ranges::find(kTypes, std::string_view(l.type)) == std::end(kTypes)) {
            return make_error(ErrorCode::InvalidArgument, "Unknown v2 layer type.", l.type);
        }
        if (!std::isfinite(l.level) || !std::isfinite(l.at_s) || !std::isfinite(l.hz) || !std::isfinite(l.decay_ms)) {
            return make_error(ErrorCode::InvalidArgument, "v2 layer values must be finite.", l.type);
        }
        if ((l.type == "modal" || l.type == "friction" || l.type == "scrape" || (l.type == "grains" && l.grain == "modal")) &&
            !l.material.empty() && find_modal_material(l.material) == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "Unknown modal material.", l.material);
        }
    }
    const f32 fs = static_cast<f32>(sample_rate);
    std::vector<f32> out(static_cast<usize>(p.seconds * fs), 0.0f);
    SfxPresetV2 varied;
    std::vector<detail2::LayerVar> vars;
    if (v21) {
        varied = p;
        detail2::vary_recipe_v21(varied, seed, vars);
    }
    const SfxPresetV2& recipe = v21 ? varied : p;
    for (usize i = 0; i < recipe.layers.size(); ++i) {
        Rng rng((seed == 0 ? 1 : seed) * 0xA24BAED4963EE407ull + i * 0x9FB21C651E98DF25ull + 1);
        if (!v21) {
            detail2::render_layer(recipe.layers[i], fs, rng, seed * 31u + i, out);
            continue;
        }
        std::vector<f32> layer(out.size(), 0.0f);
        detail2::render_layer(recipe.layers[i], fs, rng, seed * 31u + i, layer, &vars[i]);
        Rng colour(vars[i].seed ^ 0xC0105ull);
        detail2::colour_layer_v21(recipe.layers[i], fs, colour, layer);
        for (usize k = 0; k < out.size(); ++k) out[k] += layer[k];
    }
    Rng reflections((seed == 0 ? 1 : seed) * 0xBF58476D1CE4E5B9ull + 0x226u);
    detail2::apply_fx(p.fx, fs, out, v21 ? &reflections : nullptr);
    // Raised-cosine tail fade (up to 60 ms): presets whose ring outlasts `seconds` end smoothly instead
    // of in the 3 ms post-chain fade (a -40 dB tone cut in 3 ms smears broadband energy).
    const usize fade = (std::min)(out.size() / 4, static_cast<usize>(0.06f * fs));
    for (usize i = 0; i < fade; ++i) {
        const f32 t = static_cast<f32>(i + 1) / static_cast<f32>(fade);
        out[out.size() - 1 - i] *= 0.5f - 0.5f * std::cos(dsp2::kPi * t);
    }
    return audio::PcmSnapshot{.sample_rate = sample_rate, .channels = 1, .samples = std::move(out)};
}

} // namespace yr::audio_gen
