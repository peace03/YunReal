// Item 221 (Phase F2-a): MCP facial.status / facial.play / facial.set / facial.bake_lipsync. The
// tools work on the live characters of the scene (state in runtime memory only, nothing saved into
// the scene file); a character never named by facial.play / facial.set keeps its exact old frame.

#include "runtime_character_state.hpp"

#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/facial/viseme.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace yr::runtime {

namespace facial_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct Weight {
    std::string name;
    f32 value = 0.0f;
};

struct Character {
    std::string entity;
    bool shapes_built = false;
    std::string error;
    u32 nonempty_targets = 0;
    u32 union_vertices = 0;
    f32 max_delta_mm = 0.0f;
    f32 symmetry_mm = 0.0f;
    f64 build_ms = 0.0;
    bool embedded = false;
    bool shading = false;            ///< item 225: morphed normals + eyelid shading
    bool with_soft_tissue = false;   ///< item 225: soft tissue active on top of the morph
    f32 max_normal_turn_deg = 0.0f;
    u32 applied_targets = 0;
    f32 max_offset_mm = 0.0f;
    f64 update_ms = 0.0;
    f64 update_ms_max = 0.0;
    u64 updates = 0;
    std::vector<facial::LayerInfo> layers;
    std::vector<Weight> weights; ///< channels above 0.01
};

struct Status {
    bool active = false;
    f64 facial_ms = 0.0;
    f64 load_ms = 0.0;
    std::vector<Character> list;
};

struct PlayParams {
    std::string entity;
    std::string clip;
    std::string layer = "speech";
    f32 weight = 1.0f;
    f32 fade_in_s = 0.1f;
    f32 fade_out_s = 0.15f;
    bool loop = false;
    f32 start_s = 0.0f;
    f32 speed = 1.0f;
    std::string mask = "all";
};

struct SetParams {
    std::string entity;
    std::string layer = "pose";
    std::optional<std::map<std::string, f32>> weights;
    std::optional<std::string> viseme;
    std::optional<std::string> emotion;
    f32 strength = 1.0f;
    f32 fade_in_s = 0.1f;
    std::string mask = "all";
    std::optional<std::string> stop;
    bool clear = false;
    std::optional<f32> auto_blink_s;
    std::optional<bool> shading;
    u32 blink_seed = 1;
};

struct BakeParams {
    std::string wav;
    std::string phonemes;
    std::string output_path;
    std::string name;
    f32 fps = 30.0f;
    f32 lead_s = 0.03f;
    f32 jaw_scale = 1.0f;
    f32 energy_jaw = 0.5f;
    std::string emotion = "neutral";
    f32 emotion_strength = 0.0f;
    f32 tolerance = 0.01f;
};

struct Span {
    std::string phoneme;
    std::string viseme;
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
};

struct BakeResult {
    std::string output;
    f32 duration_s = 0.0f;
    u32 tracks = 0;
    u32 keys = 0;
    u32 phonemes = 0;
    u32 pauses = 0;
    f64 align_ms = 0.0;
    f64 bake_ms = 0.0;
    std::vector<Span> spans;
};

[[nodiscard]] Result<facial::ChannelMask> mask_of(const std::string& m) {
    if (m == "all") return facial::ChannelMask::All;
    if (m == "mouth") return facial::ChannelMask::Mouth;
    if (m == "upper") return facial::ChannelMask::UpperFace;
    return make_error(ErrorCode::InvalidArgument, "mask must be all | mouth | upper.", m);
}

template <typename T>
[[nodiscard]] Result<std::string> to_json(const T& v, const char* what) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::ParseError, std::string("Failed to serialize ") + what + ".");
    return out;
}

} // namespace facial_json

namespace {

template <typename T>
[[nodiscard]] Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    const std::string text(params.empty() ? std::string_view("{}") : params);
    if (glz::read<facial_json::kLenient>(p, text)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + tool + " parameters.");
    }
    return p;
}

[[nodiscard]] bool finite_all(std::initializer_list<f32> v) {
    return std::ranges::all_of(v, [](f32 x) { return std::isfinite(x); });
}

} // namespace

void EngineRuntime::Impl::register_facial_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool(
        {.name = "facial.status",
         .description = "Item 221 facial animation status per character: procedural ARKit-52 face shapes (targets, union "
                        "vertices, build ms, symmetry), face stage / soft tissue on top, active layers and the current "
                        "non-zero weights, CPU ms per update. Characters without facial state are not listed.",
         .input_schema_json = R"({"type":"object","properties":{"entity":{"type":"string"}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<facial_json::PlayParams>(params, "facial.status");
            if (!p) return std::unexpected(p.error());
            facial_json::Status st;
#ifdef YR_RUNTIME_HAS_PHASE3
            if (characters) {
                st.active = true;
                st.facial_ms = characters->facial_ms;
                st.load_ms = characters->load_ms;
                for (const auto& [id, inst] : characters->instances) {
                    if (!inst.facial) continue;
                    const std::string name = facial_label(world.raw(), id);
                    if (!p->entity.empty() && name != p->entity) continue;
                    const auto& f = *inst.facial;
                    facial_json::Character c{.entity = name, .embedded = f.embedded, .shading = f.shading,
                                             .with_soft_tissue = inst.soft_active, .max_normal_turn_deg = f.max_normal_turn_deg,
                                             .applied_targets = f.applied_targets, .max_offset_mm = f.max_offset_m * 1000.0f,
                                             .update_ms = f.update_ms, .update_ms_max = f.update_ms_max, .updates = f.updates,
                                             .layers = f.player.layers()};
                    if (const auto it = characters->assets.find(inst.key); it != characters->assets.end()) {
                        const auto& a = it->second;
                        c.shapes_built = a.face != nullptr;
                        c.error = a.face_error;
                        c.nonempty_targets = a.face_report.nonempty_targets;
                        c.union_vertices = a.face_report.union_vertices;
                        c.max_delta_mm = a.face_report.max_delta_m * 1000.0f;
                        c.symmetry_mm = a.face_report.symmetry_error_m * 1000.0f;
                        c.build_ms = a.face_report.build_ms;
                    }
                    const auto& w = f.player.weights();
                    for (u32 i = 0; i < facial::kArkitCount; ++i) {
                        if (w[i] > 0.01f) c.weights.push_back({std::string(facial::kArkitNames[i]), w[i]});
                    }
                    st.list.push_back(std::move(c));
                }
                std::ranges::sort(st.list, {}, &facial_json::Character::entity);
            }
#endif
            return facial_json::to_json(st, "facial.status");
        });

    registry.register_tool(
        {.name = "facial.play",
         .description = "Item 221 plays a *.yfacial.json clip (ARKit-52 keyframes, e.g. from facial.bake_lipsync or the "
                        "pack:lipsync A2F bake) on a facial layer of the character(s). Layers blend by weight and fade; "
                        "mask mouth / upper limits the channels. The first call on a character builds its face shapes "
                        "(tens of ms, once). Advances with the simulation (sim.step / game loop).",
         .input_schema_json =
             R"({"type":"object","properties":{"entity":{"type":"string","description":"character name; empty = all"},"clip":{"type":"string"},"layer":{"type":"string","default":"speech"},"weight":{"type":"number","minimum":0,"maximum":1,"default":1},"fade_in_s":{"type":"number","minimum":0,"default":0.1},"fade_out_s":{"type":"number","minimum":0,"default":0.15},"loop":{"type":"boolean","default":false},"start_s":{"type":"number","minimum":0,"default":0},"speed":{"type":"number","minimum":0,"maximum":4,"default":1},"mask":{"type":"string","enum":["all","mouth","upper"],"default":"all"}},"required":["clip"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<facial_json::PlayParams>(params, "facial.play");
            if (!p) return std::unexpected(p.error());
            if (!finite_all({p->weight, p->fade_in_s, p->fade_out_s, p->start_s, p->speed})) {
                return make_error(ErrorCode::InvalidArgument, "facial.play numbers must be finite.");
            }
            auto mask = facial_json::mask_of(p->mask);
            if (!mask) return std::unexpected(mask.error());
            auto path = f2a_tool_path(p->clip);
            if (!path) return std::unexpected(path.error());
            auto clip = facial::load_clip(*path);
            if (!clip) return std::unexpected(clip.error());
            auto shared = std::make_shared<const facial::FacialClip>(std::move(*clip));
            const facial::LayerOptions o{.weight = std::clamp(p->weight, 0.0f, 1.0f), .fade_in_s = (std::max)(0.0f, p->fade_in_s),
                                         .fade_out_s = (std::max)(0.0f, p->fade_out_s), .loop = p->loop,
                                         .start_s = (std::max)(0.0f, p->start_s), .speed = std::clamp(p->speed, 0.0f, 4.0f),
                                         .mask = *mask};
#ifdef YR_RUNTIME_HAS_PHASE3
            auto n = facial_each(p->entity, true, [&](u64, CharacterRuntime::Instance&, CharacterRuntime::Facial& f) {
                f.player.play(p->layer, shared, o);
            });
            if (!n) return std::unexpected(n.error());
            return "{\"characters\":" + std::to_string(*n) + ",\"duration_s\":" + std::to_string(shared->duration_s) + "}";
#else
            (void)o;
            return make_error(ErrorCode::UnsupportedFeature, "facial needs the phase 3 subsystems.");
#endif
        });

    registry.register_tool(
        {.name = "facial.set",
         .description = "Item 221 sets a static facial pose layer from ARKit weights ({name: 0..1}), a viseme (sil PP FF "
                        "TH DD kk CH SS RR aa E I O U @) or an emotion (joy anger sadness amazement fear disgust) at "
                        "strength; stop removes a layer (fade out), clear removes the facial state of the character "
                        "(back to the exact plain skin), auto_blink_s > 0 starts deterministic blinking (0 = off). "
                        "shading (default true) turns the item 225 morphed normals and eyelid shading off for comparisons.",
         .input_schema_json =
             R"({"type":"object","properties":{"entity":{"type":"string"},"layer":{"type":"string","default":"pose"},"weights":{"type":"object","additionalProperties":{"type":"number"}},"viseme":{"type":"string"},"emotion":{"type":"string"},"strength":{"type":"number","minimum":0,"maximum":1,"default":1},"fade_in_s":{"type":"number","minimum":0,"default":0.1},"mask":{"type":"string","enum":["all","mouth","upper"],"default":"all"},"stop":{"type":"string"},"clear":{"type":"boolean","default":false},"auto_blink_s":{"type":"number","minimum":0},"blink_seed":{"type":"integer","minimum":0,"default":1},"shading":{"type":"boolean","default":true}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<facial_json::SetParams>(params, "facial.set");
            if (!p) return std::unexpected(p.error());
            auto mask = facial_json::mask_of(p->mask);
            if (!mask) return std::unexpected(mask.error());
            if (!finite_all({p->strength, p->fade_in_s, p->auto_blink_s.value_or(0.0f)})) {
                return make_error(ErrorCode::InvalidArgument, "facial.set numbers must be finite.");
            }
            std::optional<facial::ArkitWeights> pose;
            if (p->weights || p->viseme || p->emotion) {
                facial::ArkitWeights w{};
                if (p->viseme) w = facial::viseme_pose(*p->viseme);
                if (p->emotion) {
                    const auto e = facial::emotion_pose(*p->emotion);
                    for (u32 i = 0; i < facial::kArkitCount; ++i) w[i] = (std::max)(w[i], e[i]);
                }
                if (p->weights) {
                    for (const auto& [name, v] : *p->weights) {
                        const auto i = facial::arkit_index(name);
                        if (!i) return make_error(ErrorCode::InvalidArgument, "Unknown ARKit blendshape name.", name);
                        if (!std::isfinite(v)) return make_error(ErrorCode::InvalidArgument, "Weights must be finite.", name);
                        w[*i] = std::clamp(v, 0.0f, 1.0f);
                    }
                }
                const f32 s = std::clamp(p->strength, 0.0f, 1.0f);
                for (auto& x : w) x *= s;
                pose = w;
            }
#ifdef YR_RUNTIME_HAS_PHASE3
            const bool create = !p->clear;
            auto n = facial_each(p->entity, create, [&](u64, CharacterRuntime::Instance& inst, CharacterRuntime::Facial& f) {
                if (p->clear) {
                    if (f.embedded) (void)characters->skinning.set_face_vertices(inst.skin, {});
                    f.embedded = false;
                    return;
                }
                if (p->shading) f.shading = *p->shading;
                if (p->stop) f.player.stop(*p->stop);
                if (pose) f.player.set_pose(p->layer, *pose, {.fade_in_s = (std::max)(0.0f, p->fade_in_s), .mask = *mask});
                if (p->auto_blink_s) f.player.set_auto_blink(*p->auto_blink_s, p->blink_seed);
            });
            if (p->clear && characters) {
                for (auto& [id, inst] : characters->instances) {
                    if (inst.facial && !inst.facial->embedded && (p->entity.empty() || facial_label(world.raw(), id) == p->entity)) {
                        inst.facial.reset();
                    }
                }
                if (!n && n.error().code == ErrorCode::NotFound) return std::string("{\"characters\":0}");
            }
            if (!n) return std::unexpected(n.error());
            return "{\"characters\":" + std::to_string(*n) + "}";
#else
            return make_error(ErrorCode::UnsupportedFeature, "facial needs the phase 3 subsystems.");
#endif
        });

    registry.register_tool(
        {.name = "facial.bake_lipsync",
         .description = "Item 221 offline lipsync fallback (no ML): aligns the phoneme string the TTS spoke (audio.tts "
                        "returns it) to the WAV (energy / zero-crossing / voicing features, Viterbi forced alignment), "
                        "maps phonemes to visemes with dominance coarticulation and bilabial closure, scales the jaw by "
                        "the energy envelope, adds an optional emotion pose and writes a *.yfacial.json clip for "
                        "facial.play. pack:lipsync bakes the same format from NVIDIA Audio2Face-3D offline.",
         .input_schema_json =
             R"({"type":"object","properties":{"wav":{"type":"string"},"phonemes":{"type":"string"},"output_path":{"type":"string"},"name":{"type":"string"},"fps":{"type":"number","minimum":10,"maximum":120,"default":30},"lead_s":{"type":"number","minimum":0,"maximum":0.2,"default":0.03},"jaw_scale":{"type":"number","minimum":0,"maximum":2,"default":1},"energy_jaw":{"type":"number","minimum":0,"maximum":1,"default":0.5},"emotion":{"type":"string","default":"neutral"},"emotion_strength":{"type":"number","minimum":0,"maximum":1,"default":0},"tolerance":{"type":"number","minimum":0,"maximum":0.1,"default":0.01}},"required":["wav","phonemes","output_path"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse<facial_json::BakeParams>(params, "facial.bake_lipsync");
            if (!p) return std::unexpected(p.error());
            if (!finite_all({p->fps, p->lead_s, p->jaw_scale, p->energy_jaw, p->emotion_strength, p->tolerance}) || p->fps < 10.0f ||
                p->fps > 120.0f) {
                return make_error(ErrorCode::InvalidArgument, "facial.bake_lipsync numbers out of range.");
            }
            auto wav_path = f2a_tool_path(p->wav);
            if (!wav_path) return std::unexpected(wav_path.error());
            auto out_path = f2a_tool_path(p->output_path);
            if (!out_path) return std::unexpected(out_path.error());
            auto pcm = facial::read_wav_mono(*wav_path);
            if (!pcm) return std::unexpected(pcm.error());
            const facial::VisemeBakeParams bp{.fps = p->fps, .lead_s = std::clamp(p->lead_s, 0.0f, 0.2f),
                                              .jaw_scale = std::clamp(p->jaw_scale, 0.0f, 2.0f),
                                              .energy_jaw = std::clamp(p->energy_jaw, 0.0f, 1.0f), .emotion = p->emotion,
                                              .emotion_strength = std::clamp(p->emotion_strength, 0.0f, 1.0f),
                                              .tolerance = std::clamp(p->tolerance, 0.0f, 0.1f)};
            facial::VisemeBakeReport rep;
            auto clip = facial::bake_viseme_clip(p->phonemes, pcm->samples, pcm->sample_rate, bp, &rep);
            if (!clip) return std::unexpected(clip.error());
            clip->name = p->name.empty() ? out_path->stem().stem().generic_string() : p->name;
            clip->audio = wav_path->lexically_relative(out_path->parent_path()).generic_string();
            if (auto r = facial::save_clip(*clip, *out_path); !r) return std::unexpected(r.error());
            facial_json::BakeResult r{.output = out_path->generic_string(), .duration_s = clip->duration_s,
                                      .tracks = static_cast<u32>(clip->tracks.size()), .phonemes = rep.phonemes,
                                      .pauses = rep.pauses, .align_ms = rep.align_ms, .bake_ms = rep.bake_ms};
            for (const auto& t : clip->tracks) r.keys += static_cast<u32>(t.keys.size());
            for (const auto& s : rep.spans) r.spans.push_back({s.phoneme, s.viseme, s.start_s, s.end_s});
            return facial_json::to_json(r, "facial.bake_lipsync");
        });
}

} // namespace yr::runtime
