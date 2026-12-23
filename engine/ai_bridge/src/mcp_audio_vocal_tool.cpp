// Phase G3-b: audio.generate_vocal, grunts / growls / screams / breaths from the vocal-tract model.
// Only with YR_ENABLE_AUDIO_GEN.

#include "mcp_audio_gen_internal.hpp"

#include "yunreal/audio_gen/formant.hpp"

#include <algorithm>

namespace yr::ai_bridge {

namespace audio_gen_detail {

struct VocalParams {
    std::string clip;   ///< "formant:<preset>?.." or a prompt keyword
    std::optional<ag::VocalPreset> preset;
    u64 seed = 1;
    u32 max_attempts = 3;
    std::string output_path;
};

struct VocalResponse {
    bool pass = false;
    std::string wav;
    f32 seconds = 0.0f;
    u64 seed = 0;
    u32 attempts = 0;
    ag::VocalPreset preset;
    ag::WavGateReport gate;
};

} // namespace audio_gen_detail

void register_audio_vocal_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                               std::function<std::filesystem::path()> scene_dir) {
    using namespace audio_gen_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "audio.generate_vocal",
            .description = "Phase G3-b vocal-tract synthesis (glottal source with jitter, shimmer, subharmonics and growl, breath "
                           "and hiss noise, formants scaled by tract length; no ML model, no sample). clip is a keyword or "
                           "\"formant:<preset>?seed=&pitch=&tract=<cm>&seconds=&growl=&breath=&jitter=&shimmer=&sub=\"; presets "
                           "grunt, pain, death, scream, beast_growl, beast_roar, goblin, creature_hiss, breath; or pass a whole "
                           "preset object. Judged by the WAV gate, next seed on a failure. The clip string also plays directly "
                           "in AudioSource.clip and in SoundCue waves.",
            .input_schema_json =
                R"({"type":"object","properties":{"clip":{"type":"string"},"preset":{"type":"object"},"seed":{"type":"integer","minimum":0,"default":1},"max_attempts":{"type":"integer","minimum":1,"maximum":8,"default":3},"output_path":{"type":"string"}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<VocalParams>(params_json, "audio.generate_vocal");
            if (!p) return std::unexpected(p.error());
            VocalResponse r{.seed = p->seed};
            if (p->preset) {
                r.preset = std::move(*p->preset);
            } else if (p->clip.starts_with("formant:")) {
                auto c = ag::parse_vocal_clip(p->clip);
                if (!c) return std::unexpected(c.error());
                r.preset = std::move(c->preset);
                if (p->clip.find("seed=") != std::string::npos) r.seed = c->seed;
            } else {
                auto c = ag::vocal_from_prompt(p->clip);
                if (!c) return std::unexpected(c.error());
                r.preset = std::move(*c);
            }
            audio::PcmSnapshot pcm;
            const u32 tries = std::clamp(p->max_attempts, 1u, 8u);
            for (r.attempts = 1;; ++r.attempts, ++r.seed) {
                auto out = ag::render_vocal(r.preset, 48000, r.seed);
                if (!out) return std::unexpected(out.error());
                pcm = std::move(*out);
                ag::finish_pcm(pcm);
                r.gate = ag::verify_pcm(pcm);
                r.pass = r.gate.pass;
                if (r.pass || r.attempts >= tries) break;
            }
            r.seconds = static_cast<f32>(pcm.samples.size()) / 48000.0f;
            auto wav = write_output(hooks, scene_dir(), p->output_path, pcm);
            if (!wav) return std::unexpected(wav.error());
            r.wav = *wav;
            return to_json(r);
        });
}

} // namespace yr::ai_bridge
