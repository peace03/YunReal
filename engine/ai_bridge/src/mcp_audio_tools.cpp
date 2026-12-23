// Item 175: audio.list_procedural_presets, audio.add_procedural_sound, audio.configure_listener and
// audio.preview_procedural. Procedural sounds need no WAV: the clip id "proc:<preset>?k=v" is
// stored in AudioSource / AmbientLayer and the engine drives the unset parameters from the scene.

#include "mcp_asset_internal.hpp"

#include "yunreal/audio/procedural.hpp"
#include "yunreal/ecs/components.hpp"

#include <cmath>
#include <map>
#include <sstream>

namespace yr::ai_bridge {

namespace audio_tools_detail {

using namespace asset_tools_detail;

struct ParamInfoJson {
    std::string name;
    f32 default_value = 0.0f;
    f32 min_value = 0.0f;
    f32 max_value = 1.0f;
    std::string engine_binding;
};

struct PresetJson {
    std::string name;
    std::string description;
    bool stereo_bed = false;
    std::vector<ParamInfoJson> params;
};

struct ListResponse {
    std::vector<PresetJson> presets;
    std::string clip_grammar = "proc:<preset>?<param>=<value>&gain=<0-4>&seed=<n>";
};

struct AddParams {
    std::string preset;
    std::map<std::string, f32> params;
    std::string name;
    std::optional<std::array<f32, 3>> position;
    bool bed = false; // AmbientLayer (non-spatial bed) instead of a spatial AudioSource
    f32 volume = 1.0f;
    f32 max_distance = 60.0f;
    f32 gain = 1.0f;
    bool occlusion = true;
};

struct AddResponse {
    bool ok = true;
    std::string entity;
    std::string clip;
    std::string component;
    std::vector<std::string> engine_driven; // parameters left to the engine (not fixed in the clip)
};

struct ListenerParams {
    std::optional<bool> async_pipeline;
    std::optional<bool> acoustics;
    std::optional<bool> binaural;
    std::optional<u32> acoustic_rays;
    std::optional<bool> mixer;
    std::optional<bool> steam_audio;
    std::optional<std::string> steam_reverb;
};

struct ListenerResponse {
    bool ok = true;
    std::string entity;
    bool async_pipeline = false;
    bool acoustics = false;
    bool binaural = false;
    u32 acoustic_rays = 16;
    bool mixer = false;
    bool steam_audio = false;
    std::string steam_reverb;
};

struct PreviewParams {
    std::string clip;
    f32 seconds = 3.0f;
    std::vector<f32> drive;
    f32 trigger_hz = 0.0f;
    std::string output_path; // optional .wav inside the project
};

struct PreviewResponse {
    bool ok = true;
    std::string clip;
    f32 seconds = 0.0f;
    f32 rms = 0.0f;
    f32 rms_dbfs = -120.0f;
    f32 peak = 0.0f;
    f32 spectral_centroid_hz = 0.0f;
    std::string wav;
};

Result<std::string> build_clip(const AddParams& p) {
    const audio::ProceduralPresetInfo* info = audio::find_procedural_preset(p.preset);
    if (info == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "Unknown procedural preset (see audio.list_procedural_presets).",
                          p.preset);
    }
    std::ostringstream clip;
    clip << "proc:" << p.preset;
    char sep = '?';
    for (const auto& [k, v] : p.params) {
        clip << sep << k << '=' << v;
        sep = '&';
    }
    if (p.gain != 1.0f) clip << sep << "gain=" << p.gain;
    auto spec = audio::parse_procedural_clip(clip.str()); // validates names and values
    if (!spec) return std::unexpected(spec.error());
    return clip.str();
}

} // namespace audio_tools_detail

void register_audio_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks, ecs::World& world,
                          std::function<std::filesystem::path()> scene_dir) {
    using namespace audio_tools_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "audio.list_procedural_presets",
            .description = "Lists the WAV-free procedural sound presets (wind, leaves, waves, rain, waterfall, "
                           "footsteps): parameters, ranges and the engine component each one follows when not "
                           "fixed in the clip id.",
            .input_schema_json = R"({"type":"object","properties":{}})",
        },
        [](std::string_view) -> Result<std::string> {
            ListResponse resp;
            for (const auto& p : audio::procedural_presets()) {
                PresetJson pj{.name = p.name, .description = p.description, .stereo_bed = p.stereo_bed};
                for (const auto& q : p.params) {
                    pj.params.push_back({q.name, q.default_value, q.min_value, q.max_value, q.binding});
                }
                resp.presets.push_back(std::move(pj));
            }
            return to_json(resp);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.add_procedural_sound",
            .description = "Adds (or updates, by name) a procedural sound: a spatial looping AudioSource at "
                           "position, or with bed=true a non-spatial AmbientLayer. params fix preset parameters; "
                           "the others follow the scene (WindSettings, WaterSurface, SurfaceWetness, Waterfall on "
                           "the same entity, movement for footsteps).",
            .input_schema_json =
                R"({"type":"object","properties":{"preset":{"type":"string"},"params":{"type":"object","additionalProperties":{"type":"number"}},"name":{"type":"string"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"bed":{"type":"boolean"},"volume":{"type":"number","minimum":0},"max_distance":{"type":"number","exclusiveMinimum":0},"gain":{"type":"number","minimum":0,"maximum":4},"occlusion":{"type":"boolean"}},"required":["preset"]})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<AddParams>(params_json, "audio.add_procedural_sound");
            if (!p) return std::unexpected(p.error());
            if (!std::isfinite(p->volume) || p->volume < 0.0f || !std::isfinite(p->max_distance) ||
                p->max_distance <= 0.0f) {
                return make_error(ErrorCode::InvalidArgument, "volume must be >= 0 and max_distance > 0.");
            }
            auto clip = build_clip(*p);
            if (!clip) return std::unexpected(clip.error());
            const std::string name = p->name.empty() ? "proc_" + p->preset : p->name;
            flecs::entity e = world.raw().lookup(name.c_str());
            if (!e.is_valid()) e = world.create_entity(name);
            AddResponse resp{.entity = name, .clip = *clip};
            if (p->bed) {
                e.set<ecs::AmbientLayer>({.clip = *clip, .volume = p->volume});
                resp.component = "AmbientLayer";
            } else {
                const auto pos = p->position.value_or(std::array<f32, 3>{0.0f, 0.0f, 0.0f});
                ecs::Transform t = e.has<ecs::Transform>() ? e.get<ecs::Transform>() : ecs::Transform{};
                if (p->position) t.position = pos;
                e.set<ecs::Transform>(t);
                e.set<ecs::AudioSource>({.clip = *clip, .volume = p->volume, .looping = true, .play_on_start = true,
                                         .spatial = true, .max_distance = p->max_distance,
                                         .occlusion_enabled = p->occlusion});
                resp.component = "AudioSource";
            }
            const auto spec = audio::parse_procedural_clip(*clip);
            const auto* info = audio::find_procedural_preset(p->preset);
            for (usize s = 0; s < info->params.size(); ++s) {
                if (!spec->fixed[s] && !info->params[s].binding.empty()) resp.engine_driven.push_back(info->params[s].name);
            }
            auto out = to_json(resp);
            if (out && hooks.on_live_sync) hooks.on_live_sync("audio.add_procedural_sound", *out);
            return out;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.configure_listener",
            .description = "Switches the 2026 audio options on the active AudioListener: async_pipeline (audio "
                           "thread + lazy voices), acoustics (ray-traced occlusion / diffraction / early "
                           "reflections / geometric reverb over static box Colliders), binaural (HRTF headphones), "
                           "acoustic_rays (4-64), mixer (bus mixer: ducking, snapshots, SoundCue clips \"cue:<name>\", "
                           "-1 dBTP limiter; stays on until the engine restarts), steam_audio (measured HRTF for binaural voices) and "
                           "steam_reverb (\"trace\" or a file written by audio.bake_reverb; \"\" = off), both only in "
                           "YR_ENABLE_STEAM_AUDIO builds. All off by default.",
            .input_schema_json =
                R"({"type":"object","properties":{"async_pipeline":{"type":"boolean"},"acoustics":{"type":"boolean"},"binaural":{"type":"boolean"},"acoustic_rays":{"type":"integer","minimum":4,"maximum":64},"mixer":{"type":"boolean"},"steam_audio":{"type":"boolean"},"steam_reverb":{"type":"string"}}})",
        },
        [&world, hooks](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ListenerParams>(params_json.empty() ? "{}" : params_json, "audio.configure_listener");
            if (!p) return std::unexpected(p.error());
            flecs::entity target;
            world.raw().each<ecs::AudioListener>([&](flecs::entity e, const ecs::AudioListener& l) {
                if (!target.is_valid() && l.active) target = e;
            });
            if (!target.is_valid()) {
                return make_error(ErrorCode::NotFound, "No active AudioListener in the scene.");
            }
            ecs::AudioListener l = target.get<ecs::AudioListener>();
            if (p->async_pipeline) l.async_pipeline = *p->async_pipeline;
            if (p->acoustics) l.acoustics = *p->acoustics;
            if (p->binaural) l.binaural = *p->binaural;
            if (p->acoustic_rays) l.acoustic_rays = std::clamp(*p->acoustic_rays, 4u, 64u);
            if (p->mixer) l.mixer = *p->mixer;
            if (p->steam_audio) l.steam_audio = *p->steam_audio;
            if (p->steam_reverb) l.steam_reverb = *p->steam_reverb;
            target.set<ecs::AudioListener>(l);
            auto out = to_json(ListenerResponse{.entity = std::string(target.name().c_str()),
                                                .async_pipeline = l.async_pipeline,
                                                .acoustics = l.acoustics,
                                                .binaural = l.binaural,
                                                .acoustic_rays = l.acoustic_rays,
                                                .mixer = l.mixer,
                                                .steam_audio = l.steam_audio,
                                                .steam_reverb = l.steam_reverb});
            if (out && hooks.on_live_sync) hooks.on_live_sync("audio.configure_listener", *out);
            return out;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.preview_procedural",
            .description = "Renders a procedural clip offline (no device) and returns RMS, peak and spectral "
                           "centroid; output_path (.wav inside the project) also writes the audio. drive sets the "
                           "engine-driven slots, trigger_hz fires footsteps.",
            .input_schema_json =
                R"({"type":"object","properties":{"clip":{"type":"string"},"seconds":{"type":"number","exclusiveMinimum":0,"maximum":30},"drive":{"type":"array","items":{"type":"number"}},"trigger_hz":{"type":"number","minimum":0},"output_path":{"type":"string"}},"required":["clip"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<PreviewParams>(params_json, "audio.preview_procedural");
            if (!p) return std::unexpected(p.error());
            if (!std::isfinite(p->seconds) || p->seconds <= 0.0f || p->seconds > 30.0f) {
                return make_error(ErrorCode::InvalidArgument, "seconds must be in (0, 30].");
            }
            const std::string clip = p->clip.starts_with("proc:") ? p->clip : "proc:" + p->clip;
            auto pcm = audio::render_procedural(clip, p->seconds, 48000, 2, p->drive, p->trigger_hz);
            if (!pcm) return std::unexpected(pcm.error());
            const audio::PcmAnalysis a = audio::analyze_pcm(*pcm);
            PreviewResponse resp{.clip = clip, .seconds = p->seconds, .rms = a.rms,
                                 .rms_dbfs = a.rms > 1e-6f ? 20.0f * std::log10(a.rms) : -120.0f, .peak = a.peak,
                                 .spectral_centroid_hz = a.spectral_centroid_hz};
            if (!p->output_path.empty()) {
                auto path = checked_path(hooks, scene_dir(), p->output_path, {".wav"}, "output_path");
                if (!path) return std::unexpected(path.error());
                std::error_code ec;
                std::filesystem::create_directories(path->parent_path(), ec);
                if (auto w = audio::write_wav16(*path, *pcm); !w) return std::unexpected(w.error());
                resp.wav = tool_paths::to_utf8(*path);
            }
            return to_json(resp);
        });
}

} // namespace yr::ai_bridge
