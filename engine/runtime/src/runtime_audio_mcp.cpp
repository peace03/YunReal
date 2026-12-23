// Phase G3-b: MCP audio.mixer / audio.cue_play / audio.cue_render / audio.music on the live audio
// engine (engine/audio mixer.hpp). Nothing is saved into the scene.

#include "runtime_internal.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>

#if defined(YR_RUNTIME_HAS_PHASE3)
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/loudness.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/audio/procedural.hpp"
#endif
#ifdef YR_RUNTIME_HAS_AUDIO_GEN
#include "yunreal/audio_gen/clip_generators.hpp"
#endif

namespace yr::runtime {

#if defined(YR_RUNTIME_HAS_PHASE3)

namespace audio_json {

struct MixerParams {
    std::optional<bool> enable;
    std::optional<std::string> config; ///< mixer JSON file
    std::optional<std::string> snapshot;
    f32 fade_s = -1.0f;
    std::map<std::string, f32> rtpc;
    std::map<std::string, std::string> state;
    std::map<std::string, f32> bus_volume;
};

struct Status {
    bool enabled = false;
    std::string backend;
    audio::BackendStats device;
    std::vector<std::string> cues;
    audio::MixerStats mixer;
    audio::SteamAudioStats steam; ///< zeros while Steam Audio is off
};

struct BakeParams {
    std::string output_path;
    f32 probe_spacing = 3.0f;
    f32 probe_height = 1.6f;
    u32 rays = 16384;
    u32 bounces = 32;
    f32 reverb_seconds = 1.0f;
};

struct Baked {
    std::string path;
    u32 probes = 0;
    u64 bytes = 0;
    f32 seconds = 0.0f;
};

struct CueParams {
    std::string clip;
    std::vector<f32> position;
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    u64 seed = 0;
    std::map<std::string, f32> params;
    std::map<std::string, std::string> switches;
    // cue_render
    std::string output_path;
    f32 seconds = 3.0f;
    u32 count = 1;
    f32 spacing_s = 0.5f;
};

struct CuePlayed {
    u32 id = 0;
};

struct CueRendered {
    std::string wav;
    f32 seconds = 0.0f;
    f32 true_peak_dbtp = 0.0f;
    f32 lufs = 0.0f;
    audio::MixerStats mixer;
};

struct MusicParams {
    std::string load; ///< music JSON file
    std::string play;
    std::string go_to;
    bool stop = false;
    f32 fade_ms = 400.0f;
    std::map<std::string, f32> rtpc;
};

} // namespace audio_json

namespace {

template <typename T>
[[nodiscard]] Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    const std::string text(params.empty() ? std::string_view("{}") : params);
    if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(p, text); ec) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + tool + " parameters.", glz::format_error(ec, text));
    }
    return p;
}

template <typename T>
[[nodiscard]] Result<std::string> to_json(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the audio response.");
    return out;
}

[[nodiscard]] Result<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return make_error(ErrorCode::NotFound, "File not found.", detail::path_to_utf8(path));
    return std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

[[nodiscard]] Result<audio::CuePlayParams> play_params(const audio_json::CueParams& p) {
    audio::CuePlayParams out{.volume = p.volume, .pitch = p.pitch, .seed = p.seed};
    bool finite = std::isfinite(p.volume) && std::isfinite(p.pitch) && p.pitch > 0.0f;
    if (!p.position.empty()) {
        if (p.position.size() != 3) return make_error(ErrorCode::InvalidArgument, "position needs three numbers.");
        out.position = Vec3(p.position[0], p.position[1], p.position[2]);
        for (const f32 v : p.position) finite = finite && std::isfinite(v);
    }
    for (const auto& kv : p.params) {
        finite = finite && std::isfinite(kv.second);
        out.params.emplace_back(kv);
    }
    for (const auto& kv : p.switches) out.switches.emplace_back(kv);
    if (!finite) return make_error(ErrorCode::InvalidArgument, "Cue numbers must be finite and pitch > 0.");
    return out;
}

} // namespace

void EngineRuntime::Impl::register_audio_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool(
        {.name = "audio.mixer",
         .description = "Phase G3-b bus mixer (Master / BGM / SFX / Voice / Ambient; off by default). enable switches it on; "
                        "config loads a mixer JSON (bus trims, snapshots, duck rules, voice groups, limiter); snapshot "
                        "fades to explore / tension / pause; rtpc sets smoothed global parameters, state global switches "
                        "(e.g. material), bus_volume user volumes 0..1. Returns levels, ducking, voices, drops and the "
                        "device dropout count.",
         .input_schema_json =
             R"({"type":"object","properties":{"enable":{"type":"boolean"},"config":{"type":"string"},"snapshot":{"type":"string"},"fade_s":{"type":"number","minimum":0},"rtpc":{"type":"object","additionalProperties":{"type":"number"}},"state":{"type":"object","additionalProperties":{"type":"string"}},"bus_volume":{"type":"object","additionalProperties":{"type":"number"}}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<audio_json::MixerParams>(params, "audio.mixer");
            if (!p) return std::unexpected(p.error());
            if (p->enable && !*p->enable) {
                return make_error(ErrorCode::UnsupportedFeature, "The mixer stays on until the audio engine restarts.");
            }
            if (p->config) {
                auto path = f2a_tool_path(*p->config);
                if (!path) return std::unexpected(path.error());
                auto text = read_text(*path);
                if (!text) return std::unexpected(text.error());
                auto desc = audio::parse_mixer_json(*text);
                if (!desc) return std::unexpected(desc.error());
                if (auto r = audio_engine.enable_mixer(*desc); !r) return std::unexpected(r.error());
            } else if (p->enable || p->snapshot || !p->rtpc.empty() || !p->state.empty() || !p->bus_volume.empty()) {
                if (auto r = audio_engine.enable_mixer(); !r) return std::unexpected(r.error());
            }
            audio::Mixer* mixer = audio_engine.mixer();
            std::vector<std::pair<audio::Bus, f32>> volumes; // checked before anything changes
            for (const auto& [name, v] : p->bus_volume) {
                auto bus = audio::parse_bus(name);
                if (!bus) return std::unexpected(bus.error());
                volumes.emplace_back(*bus, v);
            }
            if (p->snapshot) {
                if (auto r = mixer->set_snapshot(*p->snapshot, p->fade_s); !r) return std::unexpected(r.error());
            }
            for (const auto& [bus, v] : volumes) mixer->set_bus_volume(bus, v);
            for (const auto& [name, v] : p->rtpc) mixer->set_rtpc(name, v);
            for (const auto& [name, v] : p->state) mixer->set_state(name, v);
            audio_json::Status st{.enabled = mixer != nullptr, .backend = audio_engine.backend_name(), .device = audio_engine.backend_stats()};
            if (mixer != nullptr) {
                st.cues = mixer->cue_names();
                st.mixer = mixer->stats();
            }
            st.steam = audio_engine.steam_stats();
            return to_json(st);
        });

    registry.register_tool(
        {.name = "audio.bake_reverb",
         .description = "Phase G3-b bakes the room reverb of the live scene's acoustic geometry with Steam Audio: probes on a "
                        "uniform floor grid, written to output_path. Set AudioListener.steam_reverb to that file (scene-relative) "
                        "to use it. Blocks until done; needs a build with YR_ENABLE_STEAM_AUDIO.",
         .input_schema_json =
             R"({"type":"object","properties":{"output_path":{"type":"string"},"probe_spacing":{"type":"number","minimum":0.5,"maximum":50,"default":3},"probe_height":{"type":"number","minimum":0.1,"maximum":10,"default":1.6},"rays":{"type":"integer","minimum":256,"maximum":65536,"default":16384},"bounces":{"type":"integer","minimum":1,"maximum":128,"default":32},"reverb_seconds":{"type":"number","minimum":0.2,"maximum":2,"default":1}},"required":["output_path"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<audio_json::BakeParams>(params, "audio.bake_reverb");
            if (!p) return std::unexpected(p.error());
            const auto in = [](f32 v, f32 lo, f32 hi) { return v >= lo && v <= hi; }; // false for NaN
            if (!in(p->probe_spacing, 0.5f, 50.0f) || !in(p->probe_height, 0.1f, 10.0f) || !in(p->reverb_seconds, 0.2f, 2.0f) ||
                p->rays < 256 || p->rays > 65536 || p->bounces < 1 || p->bounces > 128) {
                return make_error(ErrorCode::InvalidArgument, "audio.bake_reverb parameter out of range.");
            }
            auto out = f2a_tool_path(p->output_path);
            if (!out) return std::unexpected(out.error());
            auto baked = audio_engine.bake_reverb(world, {.probe_spacing = p->probe_spacing, .probe_height = p->probe_height,
                                                           .rays = p->rays, .bounces = p->bounces, .reverb_seconds = p->reverb_seconds});
            if (!baked) return std::unexpected(baked.error());
            std::error_code ec;
            std::filesystem::create_directories(out->parent_path(), ec);
            std::ofstream file(*out, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(baked->data.data()), static_cast<std::streamsize>(baked->data.size()));
            file.close();
            if (!file) return make_error(ErrorCode::IoError, "Failed to write the baked reverb.", detail::path_to_utf8(*out));
            return to_json(audio_json::Baked{detail::path_to_utf8(*out), baked->probes, baked->data.size(), baked->seconds});
        });

    registry.register_tool(
        {.name = "audio.cue_play",
         .description = "Phase G3-b plays a SoundCue file on the running engine: clip \"cue:<scene-relative path>.cue.json"
                        "[?param=value&switch=word]\" at position. The first use compiles the cue and turns the bus mixer on. "
                        "The same clip string works in AudioSource.clip and in scripts.",
         .input_schema_json =
             R"({"type":"object","properties":{"clip":{"type":"string"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"volume":{"type":"number","default":1},"pitch":{"type":"number","default":1},"seed":{"type":"integer","minimum":0},"params":{"type":"object","additionalProperties":{"type":"number"}},"switches":{"type":"object","additionalProperties":{"type":"string"}}},"required":["clip"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<audio_json::CueParams>(params, "audio.cue_play");
            if (!p) return std::unexpected(p.error());
            if (!p->clip.starts_with("cue:")) return make_error(ErrorCode::InvalidArgument, "clip must start with cue:", p->clip);
            auto play = play_params(*p);
            if (!play) return std::unexpected(play.error());
            if (auto r = audio_engine.preload_cue(p->clip); !r) return std::unexpected(r.error());
            auto id = audio_engine.mixer()->play_clip(p->clip, *play);
            if (!id) return std::unexpected(id.error());
            return to_json(audio_json::CuePlayed{*id});
        });

    registry.register_tool(
        {.name = "audio.cue_render",
         .description = "Phase G3-b offline preview of a SoundCue file: count plays, spacing_s apart, through a private bus "
                        "mixer with the default ducking and limiter (the running game is untouched). Returns the stereo WAV, "
                        "true peak and integrated loudness.",
         .input_schema_json =
             R"({"type":"object","properties":{"clip":{"type":"string","description":"cue file, scene-relative"},"output_path":{"type":"string"},"seconds":{"type":"number","minimum":0.1,"maximum":120,"default":3},"count":{"type":"integer","minimum":1,"maximum":256,"default":1},"spacing_s":{"type":"number","minimum":0,"default":0.5},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"volume":{"type":"number","default":1},"pitch":{"type":"number","default":1},"seed":{"type":"integer","minimum":0},"params":{"type":"object","additionalProperties":{"type":"number"}},"switches":{"type":"object","additionalProperties":{"type":"string"}}},"required":["clip","output_path"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<audio_json::CueParams>(params, "audio.cue_render");
            if (!p) return std::unexpected(p.error());
            auto play = play_params(*p);
            if (!play) return std::unexpected(play.error());
            auto out = f2a_tool_path(p->output_path);
            if (!out) return std::unexpected(out.error());
            if (out->extension() != ".wav") return make_error(ErrorCode::InvalidArgument, "output_path must end in .wav.", p->output_path);
            std::string name = p->clip.starts_with("cue:") ? p->clip.substr(4) : p->clip;
            name.resize((std::min)(name.find('?'), name.size()));
            auto path = f2a_tool_path(name);
            if (!path) return std::unexpected(path.error());
            auto desc = audio::load_cue_file(*path);
            if (!desc) return std::unexpected(desc.error());
            auto mixer = audio::Mixer::create(audio::default_mixer_desc(), 48000);
            if (!mixer) return std::unexpected(mixer.error());
            (*mixer)->set_clip_resolver([this](std::string_view clip) { return detail::resolve_scene_asset_path(active_scene_dir, clip); });
#ifdef YR_RUNTIME_HAS_AUDIO_GEN
            audio_gen::register_clip_generators(**mixer);
#endif
            if (auto r = (*mixer)->load_cue(*desc); !r) return std::unexpected(r.error());
            auto pcm = audio::render_cue(**mixer, desc->name, *play, p->seconds, p->count, p->spacing_s);
            if (!pcm) return std::unexpected(pcm.error());
            std::error_code ec;
            std::filesystem::create_directories(out->parent_path(), ec);
            if (auto w = audio::write_wav16(*out, *pcm); !w) return std::unexpected(w.error());
            return to_json(audio_json::CueRendered{.wav = detail::path_to_utf8(*out), .seconds = p->seconds,
                                                   .true_peak_dbtp = 20.0f * std::log10((std::max)(audio::true_peak(pcm->samples, pcm->channels), 1e-6f)),
                                                   .lufs = audio::integrated_lufs(pcm->samples, pcm->channels, pcm->sample_rate),
                                                   .mixer = (*mixer)->stats()});
        });

    registry.register_tool(
        {.name = "audio.music",
         .description = "Phase G3-b dynamic music: load a music JSON (sections x stems), play a track, go_to a section "
                        "(quantised to beat / bar / segment by the transition table), stop, and drive vertical stems with "
                        "rtpc (e.g. intensity 0..1).",
         .input_schema_json =
             R"({"type":"object","properties":{"load":{"type":"string"},"play":{"type":"string"},"go_to":{"type":"string"},"stop":{"type":"boolean","default":false},"fade_ms":{"type":"number","minimum":0,"default":400},"rtpc":{"type":"object","additionalProperties":{"type":"number"}}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<audio_json::MusicParams>(params, "audio.music");
            if (!p) return std::unexpected(p.error());
            if (auto r = audio_engine.enable_mixer(); !r) return std::unexpected(r.error());
            audio::Mixer& mixer = *audio_engine.mixer();
            if (!p->load.empty()) {
                auto path = f2a_tool_path(p->load);
                if (!path) return std::unexpected(path.error());
                auto text = read_text(*path);
                if (!text) return std::unexpected(text.error());
                auto desc = audio::parse_music_json(*text);
                if (!desc) return std::unexpected(desc.error());
                if (auto r = mixer.load_music(*desc); !r) return std::unexpected(r.error());
            }
            for (const auto& [name, v] : p->rtpc) mixer.set_rtpc(name, v);
            Result<void> r{};
            if (!p->play.empty()) r = mixer.play_music(p->play, p->fade_ms);
            if (r && !p->go_to.empty()) r = mixer.music_goto(p->go_to);
            if (!r) return std::unexpected(r.error());
            if (p->stop) mixer.stop_music(p->fade_ms);
            return to_json(mixer.stats());
        });
}

#else

void EngineRuntime::Impl::register_audio_tools(ai_bridge::IMcpToolRegistry&) {}

#endif

} // namespace yr::runtime
