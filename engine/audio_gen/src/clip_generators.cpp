// Phase G3-b: generated clips ("formant:", "sfx2:", "modal:", "sfxcore:") for AudioSource and SoundCue.

#include "yunreal/audio_gen/clip_generators.hpp"

#include "clip_params.hpp"

#include "yunreal/audio/backend.hpp"
#include "yunreal/audio_gen/formant.hpp"
#include "yunreal/audio_gen/sfx_v2.hpp"

#include <cstdlib>

namespace yr::audio_gen {

namespace {

using detail2::parse_clip;
using detail2::to_seed;

constexpr const char* kSchemes[] = {"formant", "sfx2", "modal", "sfxcore"};

/// A clip rendered up front (on the thread that starts the voice), then copied out block by block.
class RenderedVoice final : public audio::SynthVoice {
public:
    explicit RenderedVoice(std::vector<f32> samples) : samples_(std::move(samples)) {}
    u32 render(f32* mono, u32 frames) override {
        const usize n = (std::min)(static_cast<usize>(frames), samples_.size() - pos_);
        std::copy_n(samples_.data() + pos_, n, mono);
        pos_ += n;
        return static_cast<u32>(n);
    }

private:
    std::vector<f32> samples_;
    usize pos_ = 0;
};

/// "<name>[|<fallback clip>]".
[[nodiscard]] Result<audio::PcmSnapshot> load_core_texture(std::string_view text, u32 sample_rate) {
    const usize bar = text.find('|');
    const std::string name(text.substr(0, bar));
    if (name.empty() || name.find_first_of("/\\:.") != std::string::npos) {
        return make_error(ErrorCode::InvalidArgument, "sfxcore: needs a plain texture name.", name);
    }
    const std::filesystem::path path = core_texture_dir() / (name + ".wav");
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) return audio::decode_audio_file(path, sample_rate);
    if (bar == std::string_view::npos) {
        return make_error(ErrorCode::NotFound, "Core texture not generated yet (scripts/sfx_core_gen.py) and no fallback.", path.string());
    }
    const std::string_view fallback = text.substr(bar + 1);
    if (fallback.starts_with("sfxcore:")) return make_error(ErrorCode::InvalidArgument, "The fallback of sfxcore: must be synthesized.");
    return render_generated_clip(fallback, sample_rate);
}

} // namespace

std::filesystem::path core_texture_dir() {
    for (const auto& [variable, sub] : {std::pair{"YR_SFX_CORE_DIR", ""}, std::pair{"LOCALAPPDATA", "YunReal/sfx_core"}}) {
        char* value = nullptr;
        usize length = 0;
        if (_dupenv_s(&value, &length, variable) == 0 && value != nullptr) {
            const std::filesystem::path root(value);
            std::free(value);
            if (!root.empty()) return root / sub;
        }
    }
    return "sfx_core";
}

Result<audio::PcmSnapshot> render_generated_clip(std::string_view clip, u32 sample_rate) {
    if (clip.starts_with("modal:")) {
        auto impact = parse_modal_clip(clip);
        if (!impact) return std::unexpected(impact.error());
        return render_modal_impact(*impact, sample_rate);
    }
    if (clip.starts_with("formant:")) {
        auto vocal = parse_vocal_clip(clip);
        if (!vocal) return std::unexpected(vocal.error());
        return render_vocal(vocal->preset, sample_rate, vocal->seed);
    }
    if (clip.starts_with("sfx2:")) {
        u64 seed = 1;
        bool v21 = false;
        auto name = parse_clip(clip.substr(5), [&](std::string_view k, f64 v) {
            if (k == "seed") seed = to_seed(v);
            else if (k == "v21") v21 = v != 0.0;
            else return false;
            return true;
        });
        if (!name) return std::unexpected(name.error());
        const SfxPresetV2* base = find_sfx_v2_preset(*name);
        if (base == nullptr) return make_error(ErrorCode::InvalidArgument, "Unknown v2 SFX preset.", *name);
        auto preset = sfx_v2_from_prompt(base->keywords.empty() ? base->name : base->keywords.front(), seed);
        if (!preset) return std::unexpected(preset.error());
        auto pcm = render_sfx_v2(*preset, sample_rate, seed, v21);
        if (!pcm) return std::unexpected(pcm.error());
        f32 peak = 1e-6f; // the recipe's raw level is arbitrary
        for (const f32 x : pcm->samples) peak = (std::max)(peak, std::abs(x));
        for (f32& x : pcm->samples) x *= 0.5f / peak;
        return pcm;
    }
    if (clip.starts_with("sfxcore:")) return load_core_texture(clip.substr(8), sample_rate);
    return make_error(ErrorCode::InvalidArgument, "Not a generated clip (formant:, sfx2:, modal:, sfxcore:).", std::string(clip));
}

void register_clip_generators(audio::AudioEngine& engine) {
    // The embedded presets are parsed here, not on the first sound.
    (void)modal_materials();
    (void)vocal_presets();
    for (const char* scheme : kSchemes) engine.set_cue_loader(scheme, render_generated_clip);
    for (const char* scheme : {"formant", "sfx2", "sfxcore"}) {
        engine.set_clip_synthesizer(scheme, [](std::string_view clip, u32 rate) -> Result<std::unique_ptr<audio::SynthVoice>> {
            auto pcm = render_generated_clip(clip, rate);
            if (!pcm) return std::unexpected(pcm.error());
            return std::make_unique<RenderedVoice>(std::move(pcm->samples));
        });
    }
    engine.set_clip_synthesizer("modal", [](std::string_view clip, u32 rate) -> Result<std::unique_ptr<audio::SynthVoice>> {
        auto impact = parse_modal_clip(clip);
        if (!impact) return std::unexpected(impact.error());
        auto voice = ModalVoice::create(*impact, rate); // bank only; rendered per block
        if (!voice) return std::unexpected(voice.error());
        return std::unique_ptr<audio::SynthVoice>(std::move(*voice));
    });
}

void register_clip_generators(audio::Mixer& mixer) {
    for (const char* scheme : kSchemes) mixer.set_loader(scheme, render_generated_clip);
}

} // namespace yr::audio_gen
