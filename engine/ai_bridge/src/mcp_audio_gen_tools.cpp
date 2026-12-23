// Item 215 (Phase E5): audio.gen_status, audio.tts, audio.generate_sfx and audio.verify_wav
// (yr_audio_gen, only with YR_ENABLE_AUDIO_GEN). TTS is Kokoro-82M English on ONNX Runtime with the
// model files fetched on demand into the SHA-256 pinned model cache; SFX are procedural recipes.
// Every generated sound passes the WAV gate (raw + finished) with up to max_attempts variations.

#include "mcp_audio_gen_internal.hpp"

#include "yunreal/audio_gen/generate.hpp"
#include "yunreal/audio_gen/model_cache.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>

namespace yr::ai_bridge {

namespace audio_gen_detail {

struct KokoroStatus {
    bool present = false;
    std::string id;
    std::string license;
    std::string source;
    std::string dir;
    std::vector<std::string> voices;
};

struct StatusResponse {
    ag::OrtRuntimeInfo onnxruntime;
    std::string onnxruntime_dir;
    std::string model_cache;
    std::string audio_cache;
    KokoroStatus kokoro;
    std::vector<std::string> tts_languages{"en-us"};
    std::string korean = "unsupported: Kokoro-82M ships no Korean voice";
    std::string g2p = "misaki US lexicon (C++ rewrite), unknown words rejected, no espeak-ng fallback";
    std::vector<std::string> sfx_keywords;
    std::vector<std::string> sfx_v2_presets;   ///< item 219 ("version": 2)
    std::vector<std::string> modal_materials;  ///< item 219 (audio.modal_impact, ImpactAudio "modal:<material>")
};

struct TtsParams {
    std::string text;
    std::string voice = "af_heart";
    f32 speed = 1.0f;
    std::string output_path;
    u32 threads = 0;
    bool download = true;
    bool spell_unknown = false;
    u32 max_attempts = 3;
    bool use_cache = true;
    std::vector<std::string> inject_faults;
};

struct TtsResponse {
    std::string wav;
    bool pass = false;
    bool cache_hit = false;
    std::string voice;
    std::string phonemes;
    std::vector<ag::SpeechSpan> spans;      ///< item 225: aligned phoneme / viseme times
    bool realigned = false;                 ///< item 225: cache hit whose sidecar was rebuilt (no synthesis)
    f64 align_ms = 0.0;
    u32 tokens = 0;
    u32 chunks = 0;
    u32 dropped_symbols = 0;
    std::vector<std::string> unknown_words;
    f64 audio_s = 0.0;
    f64 g2p_ms = 0.0;
    f64 infer_ms = 0.0;
    f64 rtf = 0.0;
    f64 model_load_ms = 0.0;
    u32 threads = 0;
    std::vector<std::string> downloaded;
    std::vector<ag::GateAttempt> attempts;
};

struct SfxParams {
    std::string prompt;
    std::optional<ag::SfxRecipe> recipe;
    u32 version = 1;                        ///< item 219: 2 = v2 (modal / layered / fx chain)
    std::optional<ag::SfxPresetV2> preset;  ///< v2 explicit preset (instead of the prompt)
    bool v21 = false;                       ///< item 226: v2.1 options (version 2 only)
    u64 seed = 1;
    std::string output_path;
    u32 max_attempts = 3;
    bool use_cache = true;
    std::vector<std::string> inject_faults;
};

struct SfxResponse {
    std::string wav;
    bool pass = false;
    bool cache_hit = false;
    f32 seconds = 0.0f;
    ag::SfxRecipe recipe;
    std::vector<ag::GateAttempt> attempts;
    std::optional<u32> version;             ///< set for v2 only (v1 replies stay as before)
    std::optional<ag::SfxPresetV2> preset;
    std::optional<f64> generate_ms;
};

struct VerifyParams {
    std::string path;
    bool tonal = false;
    bool loop = false;
    std::optional<ag::WavGateLimits> limits;
};

struct TtsState {
    std::mutex mutex;
    std::map<u32, std::unique_ptr<ag::KokoroTts>> by_threads;
};

} // namespace audio_gen_detail

void register_audio_gen_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                              std::function<std::filesystem::path()> scene_dir) {
    using namespace audio_gen_detail;
    auto tts_state = std::make_shared<TtsState>();

    registry.register_tool(
        McpToolInfo{
            .name = "audio.gen_status",
            .description = "Item 215 audio generation status: ONNX Runtime (loaded by full path, version), model and "
                           "generation cache folders, whether the Kokoro-82M English TTS files are cached (Apache-2.0, "
                           "SHA-256 pinned, fetched on first audio.tts), supported languages (no Korean voice) and the "
                           "procedural SFX prompt keywords.",
            .input_schema_json = R"({"type":"object","properties":{}})",
        },
        [](std::string_view) -> Result<std::string> {
            const ag::ModelSpec spec = ag::kokoro_model_spec(ag::kokoro_known_voices());
            StatusResponse r{.onnxruntime = ag::ensure_onnxruntime(),
                             .onnxruntime_dir = tool_paths::to_utf8(ag::onnxruntime_dir()),
                             .model_cache = tool_paths::to_utf8(ag::model_cache_root()),
                             .audio_cache = tool_paths::to_utf8(ag::audio_cache_root()),
                             .kokoro = {.present = ag::model_present(spec), .id = spec.id, .license = spec.license,
                                        .source = spec.source,
                                        .dir = tool_paths::to_utf8(ag::model_cache_root() / spec.id),
                                        .voices = ag::kokoro_known_voices()}};
            for (const auto& k : ag::sfx_keywords()) r.sfx_keywords.push_back(k.keyword);
            for (const auto& p : ag::sfx_v2_presets()) r.sfx_v2_presets.push_back(p.name);
            for (const auto& m : ag::modal_materials()) r.modal_materials.push_back(m.name);
            return to_json(r);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.tts",
            .description = "Item 215 English text-to-speech (Kokoro-82M ONNX on CPU, misaki lexicon G2P). Unknown words "
                           "are rejected (no espeak-ng) unless spell_unknown; Korean text is an error (no Korean voice). "
                           "The WAV gate judges each take (silence, clipping, over-level, DC, clicks) and retries up to "
                           "max_attempts with a speed nudge. Model files download on first use when download is true. "
                           "Returns phonemes and aligned phoneme / viseme spans (cache hits too), timing (g2p / inference ms, RTF), gate attempts and the .wav path.",
            .input_schema_json =
                R"({"type":"object","properties":{"text":{"type":"string"},"voice":{"type":"string","enum":["af_heart","af_bella","am_michael","am_adam"],"default":"af_heart"},"speed":{"type":"number","minimum":0.5,"maximum":2,"default":1},"output_path":{"type":"string"},"threads":{"type":"integer","minimum":0,"maximum":64,"default":0},"download":{"type":"boolean","default":true},"spell_unknown":{"type":"boolean","default":false},"max_attempts":{"type":"integer","minimum":1,"maximum":8,"default":3},"use_cache":{"type":"boolean","default":true},"inject_faults":{"type":"array","items":{"type":"string","enum":["","silence","clip","over_level"]}}},"required":["text"]})",
        },
        [hooks, scene_dir, tts_state](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<TtsParams>(params_json, "audio.tts");
            if (!p) return std::unexpected(p.error());
            if (p->text.empty() || p->text.size() > 4000) return make_error(ErrorCode::InvalidArgument, "text must be 1..4000 bytes.");
            const ag::ModelSpec spec = ag::kokoro_model_spec({p->voice});
            if (spec.files.size() < 5) return make_error(ErrorCode::InvalidArgument, "Unknown voice (see audio.gen_status).", p->voice);
            ag::CacheReport cache;
            auto dir = ag::ensure_model(spec, p->download, &cache);
            if (!dir) return std::unexpected(dir.error());
            std::scoped_lock lock(tts_state->mutex);
            auto& slot = tts_state->by_threads[p->threads];
            if (!slot) {
                auto created = ag::KokoroTts::create({.model_dir = *dir, .threads = p->threads});
                if (!created) return std::unexpected(created.error());
                slot = std::move(*created);
            }
            ag::TtsRequest req{.text = p->text, .voice = p->voice, .speed = p->speed, .g2p = {.spell_unknown = p->spell_unknown}};
            auto gen = ag::generate_speech(*slot, req, spec.files[0].sha256,
                                           {.max_attempts = p->max_attempts, .use_cache = p->use_cache, .inject_faults = p->inject_faults});
            if (!gen) return std::unexpected(gen.error());
            TtsResponse r{.pass = gen->pass, .cache_hit = gen->cache_hit, .voice = p->voice, .phonemes = gen->tts.phonemes,
                          .spans = gen->tts.spans, .realigned = gen->realigned, .align_ms = gen->tts.align_ms,
                          .tokens = gen->tts.tokens, .chunks = gen->tts.chunks, .dropped_symbols = gen->tts.dropped_symbols,
                          .unknown_words = gen->tts.unknown_words, .audio_s = gen->tts.audio_s, .g2p_ms = gen->tts.g2p_ms,
                          .infer_ms = gen->tts.infer_ms, .rtf = gen->tts.rtf, .model_load_ms = slot->load_ms(),
                          .threads = slot->threads(), .downloaded = cache.downloaded, .attempts = gen->attempts};
            auto wav = write_output(hooks, scene_dir(), p->output_path, gen->pcm);
            if (!wav) return std::unexpected(wav.error());
            r.wav = *wav;
            return to_json(r);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.generate_sfx",
            .description = "Item 215 procedural sound effect from a prompt keyword (laser, coin, jump, power up, explosion, "
                           "hit, click, beep, alarm, whoosh, chime, footstep, wind, rain, impact; modifiers short / long / "
                           "low / high / retro) or an explicit recipe (oscillator, pitch slide, arpeggio, envelope, "
                           "filters). seed makes variations. The WAV gate judges each take and retries with the next "
                           "seed up to max_attempts. No ML model, no sample asset. Item 219: version 2 renders the v2 "
                           "presets instead (modal materials, transient / body / tail layers, saturation, 3-band "
                           "compressor, early reflections; extra keywords door creak, glass break, casing drop, hydraulic "
                           "door, gunshot, metal scrape, steam; material words metal / wood / glass / stone / concrete / "
                           "brass) or an explicit v2 preset. Item 226: v21 = true adds the v2.1 options (per-seed variation, "
                           "richer casing / chime modes, faster metal).",
            .input_schema_json =
                R"({"type":"object","properties":{"prompt":{"type":"string"},"recipe":{"type":"object"},"seed":{"type":"integer","minimum":0,"default":1},"output_path":{"type":"string"},"max_attempts":{"type":"integer","minimum":1,"maximum":8,"default":3},"use_cache":{"type":"boolean","default":true},"inject_faults":{"type":"array","items":{"type":"string","enum":["","silence","clip","over_level"]}},"version":{"type":"integer","enum":[1,2],"default":1},"preset":{"type":"object"},"v21":{"type":"boolean","default":false}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<SfxParams>(params_json, "audio.generate_sfx");
            if (!p) return std::unexpected(p.error());
            const ag::GenerateOptions opts{.max_attempts = p->max_attempts, .use_cache = p->use_cache, .sfx_v21 = p->v21, .inject_faults = p->inject_faults};
            if (p->version == 2) {
                ag::SfxPresetV2 preset;
                if (p->preset) {
                    preset = *p->preset;
                } else {
                    auto r = ag::sfx_v2_from_prompt(p->prompt, p->seed);
                    if (!r) return std::unexpected(r.error());
                    preset = std::move(*r);
                }
                const auto t0 = std::chrono::steady_clock::now();
                auto gen = ag::generate_sfx_v2(preset, p->seed, opts);
                const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
                if (!gen) return std::unexpected(gen.error());
                SfxResponse r{.pass = gen->pass, .cache_hit = gen->cache_hit,
                              .seconds = static_cast<f32>(gen->pcm.samples.size()) / static_cast<f32>((std::max)(gen->pcm.sample_rate, 1u)),
                              .recipe = {.name = preset.name, .wave = "v2"}, .attempts = gen->attempts, .version = 2u,
                              .preset = std::move(preset), .generate_ms = ms};
                auto wav = write_output(hooks, scene_dir(), p->output_path, gen->pcm);
                if (!wav) return std::unexpected(wav.error());
                r.wav = *wav;
                return to_json(r);
            }
            if (p->version != 1) return make_error(ErrorCode::InvalidArgument, "version must be 1 or 2.");
            ag::SfxRecipe recipe;
            if (p->recipe) {
                recipe = *p->recipe;
            } else {
                auto r = ag::recipe_from_prompt(p->prompt, p->seed);
                if (!r) return std::unexpected(r.error());
                recipe = *r;
            }
            auto gen = ag::generate_sfx(recipe, p->seed, opts);
            if (!gen) return std::unexpected(gen.error());
            SfxResponse r{.pass = gen->pass, .cache_hit = gen->cache_hit,
                          .seconds = static_cast<f32>(gen->pcm.samples.size()) / static_cast<f32>((std::max)(gen->pcm.sample_rate, 1u)),
                          .recipe = recipe, .attempts = gen->attempts};
            auto wav = write_output(hooks, scene_dir(), p->output_path, gen->pcm);
            if (!wav) return std::unexpected(wav.error());
            r.wav = *wav;
            return to_json(r);
        });

    register_audio_vocal_tool(registry, hooks, scene_dir); // Phase G3-b: audio.generate_vocal
    register_audio_gen_v2_tools(registry, hooks, scene_dir); // item 219: audio.modal_impact / audio.modal_fit

    registry.register_tool(
        McpToolInfo{
            .name = "audio.verify_wav",
            .description = "Item 215 WAV quality gate for any .wav in the project: silence (50 ms blocks under -60 dBFS), "
                           "clipping (full-scale samples and clipped flat tops, also after turning down), over-level "
                           "(4x oversampled true peak, BS.1770 integrated loudness), DC offset, single-sample clicks and, "
                           "with tonal, a noise-like spectrum, and with loop, the step across the end-to-start wrap. "
                           "Returns pass / fail with failure codes and the measures.",
            .input_schema_json =
                R"({"type":"object","properties":{"path":{"type":"string"},"tonal":{"type":"boolean","default":false},"loop":{"type":"boolean","default":false},"limits":{"type":"object"}},"required":["path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<VerifyParams>(params_json, "audio.verify_wav");
            if (!p) return std::unexpected(p.error());
            auto path = checked_path(hooks, scene_dir(), p->path, {".wav"}, "path");
            if (!path) return std::unexpected(path.error());
            auto r = ag::verify_wav(*path, {.limits = p->limits.value_or(ag::WavGateLimits{}), .tonal = p->tonal, .loop = p->loop});
            if (!r) return std::unexpected(r.error());
            return to_json(*r);
        });
}

} // namespace yr::ai_bridge
