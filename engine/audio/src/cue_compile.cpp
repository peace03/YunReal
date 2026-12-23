// SoundCue JSON -> CompiledCue: validation, clip decoding, loudness normalisation, flattening.
// Runs on a loading thread; the render thread only ever sees the finished struct.
#include "mixer_state.hpp"

#include "yunreal/audio/backend.hpp"
#include "yunreal/audio/loudness.hpp"
#include "yunreal/audio/procedural.hpp"

#include <glaze/glaze.hpp>

#include <cstdlib>
#include <format>
#include <optional>

namespace yr::audio {

namespace {

constexpr f32 kMaxClipSeconds = 600.0f;

std::optional<CueNodeType> node_type(std::string_view s) {
    constexpr std::array<std::string_view, 6> kNames{"wave", "layer", "random", "switch", "blend", "sequence"};
    const auto it = std::ranges::find(kNames, s);
    if (it == kNames.end()) return std::nullopt;
    return static_cast<CueNodeType>(it - kNames.begin());
}

std::optional<CueRole> node_role(std::string_view s) {
    constexpr std::array<std::string_view, 5> kNames{"sub", "transient", "core", "body", "tail"};
    const auto it = std::ranges::find(kNames, s);
    if (it == kNames.end()) return std::nullopt;
    return static_cast<CueRole>(it - kNames.begin());
}

std::unexpected<Error> bad(const std::string& cue, std::string message) {
    return make_error(ErrorCode::InvalidArgument, "SoundCue '" + cue + "': " + std::move(message));
}

/// "tone:<hz>[?s=<seconds>]": a sine with 2 ms edges.
Result<PcmSnapshot> render_tone(std::string_view clip, u32 rate) {
    const std::string text(clip.substr(5));
    const f32 hz = std::strtof(text.c_str(), nullptr);
    const usize q = text.find("s=");
    const f32 seconds = q == std::string::npos ? 1.0f : std::strtof(text.c_str() + q + 2, nullptr);
    if (!(hz > 0.0f && hz < 0.5f * static_cast<f32>(rate)) || !(seconds > 0.0f && seconds <= kMaxClipSeconds)) {
        return make_error(ErrorCode::InvalidArgument, "Expected tone:<hz>?s=<seconds>.", std::string(clip));
    }
    PcmSnapshot out{.sample_rate = rate, .channels = 1, .samples = {}};
    const usize n = static_cast<usize>(seconds * static_cast<f32>(rate));
    out.samples.resize(n);
    const f32 edge = 0.002f * static_cast<f32>(rate);
    for (usize i = 0; i < n; ++i) {
        const f32 e = (std::min)(1.0f, static_cast<f32>((std::min)(i, n - 1 - i)) / edge);
        out.samples[i] = 0.5f * e * static_cast<f32>(std::sin(2.0 * std::numbers::pi * hz * static_cast<f64>(i) / rate));
    }
    return out;
}

} // namespace

u32 cue_hash(std::string_view value) noexcept {
    if (value.empty()) return 0;
    u32 h = 2166136261u;
    for (const char c : value) h = (h ^ static_cast<u8>(c)) * 16777619u;
    return h != 0 ? h : 1;
}

Result<CueDesc> parse_cue_json(std::string_view json) {
    CueDesc out;
    if (const auto ec = glz::read_json(out, json); ec) {
        return make_error(ErrorCode::ParseError, "Invalid SoundCue JSON.", glz::format_error(ec, json));
    }
    return out;
}

Result<std::shared_ptr<const PcmAsset>> Mixer::Impl::load_asset(const std::string& clip, bool mono, bool loop, f32 lufs,
                                                                  const std::array<f32, 3>& envelope_ms) {
    CuePcmLoader loader;
    std::function<std::filesystem::path(std::string_view)> resolve;
    {
        const std::scoped_lock lock(load_mutex);
        // One letter before the colon is a Windows drive, not a scheme.
        if (const usize colon = clip.find(':'); colon != std::string::npos && colon > 1) {
            if (const auto it = loaders.find(clip.substr(0, colon)); it != loaders.end()) loader = it->second;
        }
        resolve = resolver;
    }
    std::filesystem::path path;
    long long stamp = 0; // an edited file is decoded again
    if (!loader && !clip.starts_with("tone:") && !clip.starts_with("proc:")) {
        path = std::filesystem::path(std::u8string(clip.begin(), clip.end()));
        if (!path.is_absolute() && resolve) {
            if (auto found = resolve(clip); !found.empty()) path = std::move(found);
        }
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(path, ec);
        if (!ec) stamp = static_cast<long long>(time.time_since_epoch().count());
    }
    const std::string key = std::format("{}|{}|{}|{}|{}|{}|{}|{}", clip, mono ? 1 : 0, loop ? 1 : 0, lufs, stamp, envelope_ms[0], envelope_ms[1], envelope_ms[2]);
    {
        const std::scoped_lock lock(load_mutex);
        if (const auto it = asset_cache.find(key); it != asset_cache.end()) {
            if (auto hit = it->second.lock()) return hit;
        }
        std::erase_if(asset_cache, [](const auto& kv) { return kv.second.expired(); });
    }
    Result<PcmSnapshot> pcm = make_error(ErrorCode::NotFound, "Clip not found.", clip);
    if (loader) {
        pcm = loader(clip, rate);
    } else if (clip.starts_with("tone:")) {
        pcm = render_tone(clip, rate);
    } else if (clip.starts_with("proc:")) {
        auto spec = parse_procedural_clip(clip);
        if (!spec) return std::unexpected(spec.error());
        pcm = render_procedural(clip, spec->length_s > 0.0f ? spec->length_s : 8.0f, rate, mono ? 1u : 2u);
    } else {
        pcm = decode_audio_file(path, rate);
    }
    if (!pcm) return std::unexpected(pcm.error());
    const u32 src_ch = pcm->channels;
    usize frames = src_ch > 0 ? pcm->samples.size() / src_ch : 0;
    if (pcm->sample_rate != rate || frames < 8 || frames > static_cast<usize>(kMaxClipSeconds) * rate) {
        return make_error(ErrorCode::InvalidArgument, "A cue clip must be 8 frames to 600 s long at the mixer rate.", clip);
    }
    auto out = std::make_shared<PcmAsset>();
    const u32 ch = mono || src_ch == 1 ? 1u : 2u;
    std::vector<f32> data(frames * ch);
    for (usize f = 0; f < frames; ++f) {
        if (ch == 2) {
            data[f * 2] = pcm->samples[f * src_ch];
            data[f * 2 + 1] = pcm->samples[f * src_ch + 1];
        } else {
            f32 acc = 0.0f;
            for (u32 c = 0; c < src_ch; ++c) acc += pcm->samples[f * src_ch + c];
            data[f] = acc / static_cast<f32>(src_ch);
        }
    }
    if (std::ranges::any_of(data, [](f32 v) { return !std::isfinite(v); })) {
        return make_error(ErrorCode::InvalidArgument, "Clip has non-finite samples.", clip);
    }
    if (envelope_ms[2] > 0.0f) {
        const f32 to_frames = 0.001f * static_cast<f32>(rate);
        const f32 attack = envelope_ms[0] * to_frames, hold = attack + envelope_ms[1] * to_frames, decay = envelope_ms[2] * to_frames;
        frames = std::clamp<usize>(static_cast<usize>(hold + decay), 8, frames);
        data.resize(frames * ch);
        for (usize f = 0; f < frames; ++f) {
            const f32 t = static_cast<f32>(f);
            const f32 g = t < attack ? t / attack : t < hold ? 1.0f : std::pow(10.0f, -3.0f * (t - hold) / decay);
            for (u32 c = 0; c < ch; ++c) data[f * ch + c] *= g;
        }
    }
    if (loop) { // 5 ms of the end is folded into the start: the wrap has no step
        const usize fade = (std::min)(static_cast<usize>(rate) / 200, frames / 4);
        const usize kept = frames - fade;
        for (usize f = 0; f < fade; ++f) {
            const f32 t = (static_cast<f32>(f) + 0.5f) / static_cast<f32>(fade);
            for (u32 c = 0; c < ch; ++c) data[f * ch + c] = data[f * ch + c] * t + data[(kept + f) * ch + c] * (1.0f - t);
        }
        frames = kept;
        data.resize(frames * ch);
    }
    // A mono clip of a 2D cue plays on both speakers: +3 LU. (Spatial ones are panned at equal power.)
    out->lufs = integrated_lufs(data, ch, rate) + (ch == 1 && !mono ? 3.01f : 0.0f);
    if (lufs < 0.0f && out->lufs > -70.0f) {
        const f32 gain = dsp::db_to_gain(std::clamp(lufs - out->lufs, -40.0f, 30.0f));
        for (f32& v : data) v *= gain;
        out->lufs += dsp::gain_to_db(gain);
    }
    out->channels = ch;
    out->frames = static_cast<u32>(frames);
    out->loop = loop;
    // One guard frame before and four after for the interpolator.
    out->samples.assign((frames + 5) * ch, 0.0f);
    std::ranges::copy(data, out->samples.begin() + ch);
    if (loop) {
        for (u32 c = 0; c < ch; ++c) {
            out->samples[c] = data[(frames - 1) * ch + c];
            for (usize g = 0; g < 4; ++g) out->samples[(frames + 1 + g) * ch + c] = data[g * ch + c];
        }
    }
    const std::scoped_lock lock(load_mutex);
    asset_cache[key] = out;
    return out;
}

Result<std::shared_ptr<CompiledCue>> Mixer::compile_cue(const CueDesc& d) {
    Impl& m = *impl_;
    if (d.name.empty() || d.name.find_first_of("?&=") != std::string::npos) return bad(d.name, "needs a name without ? & =.");
    auto bus = parse_bus(d.bus);
    if (!bus) return std::unexpected(bus.error());
    if (*bus == Bus::Master) return bad(d.name, "plays on bgm, sfx, voice or ambient.");
    if (!(d.min_distance > 0.0f) || !(d.max_distance > d.min_distance) || !std::isfinite(d.max_distance) || !(d.volume_db <= 24.0f)) {
        return bad(d.name, "needs 0 < min_distance < max_distance and volume_db <= 24.");
    }
    if (d.params.size() > kMaxCueParams) return bad(d.name, "has more than 8 parameters.");
    auto cue = std::make_shared<CompiledCue>();
    cue->name = d.name;
    cue->bus = *bus;
    cue->priority = d.priority;
    cue->gain = dsp::db_to_gain(d.volume_db);
    cue->spatial = d.spatial;
    cue->duck_impulse = d.duck_impulse;
    cue->min_distance = d.min_distance;
    cue->max_distance = d.max_distance;
    cue->crossover_hz = std::clamp(d.crossover_hz, 80.0f, 120.0f);
    {
        const std::scoped_lock lock(m.load_mutex);
        cue->group = m.group_slot(d.group.empty() ? "cue:" + d.name : d.group);
        if (cue->group >= kMaxGroups) return bad(d.name, "is over the limit of 64 voice groups; share a group.");
        for (const CueParamDesc& p : d.params) {
            const i32 global = p.global ? m.rtpc_slot(p.name) : -1;
            if (p.name.empty() || p.name == "distance" || !std::isfinite(p.value) || (p.global && global < 0)) {
                return bad(d.name, "has an invalid parameter '" + p.name + "'.");
            }
            cue->params.push_back({p.name, p.value, p.smoothing_ms, global});
        }
    }
    // Breadth first, so the children of a node are contiguous.
    struct Item {
        const CueNodeDesc* desc;
        const CueNodeDesc* parent;
        u32 depth;
    };
    std::vector<Item> items{{&d.root, nullptr, 0}};
    for (usize i = 0; i < items.size(); ++i) {
        const CueNodeDesc& n = *items[i].desc;
        const CueNodeDesc* parent = items[i].parent;
        const auto type = node_type(n.type);
        const auto role = node_role(n.role);
        if (!type || !role) return bad(d.name, "unknown node type '" + n.type + "' or role '" + n.role + "'.");
        if (items[i].depth > kMaxCueDepth) return bad(d.name, "is nested deeper than 12 levels.");
        CompiledNode c;
        c.type = *type;
        c.role = *role;
        c.loop = n.loop;
        c.after_end = n.after_end;
        c.seed = n.seed;
        c.weight = n.weight;
        c.gain = dsp::db_to_gain(n.volume_db);
        c.volume_jitter_db = n.volume_jitter_db;
        c.pitch_st = n.pitch_st;
        c.pitch_jitter_st = n.pitch_jitter_st;
        c.delay_s = n.delay_ms * 0.001f;
        c.jitter_s = {n.jitter_ms[0] * 0.001f, n.jitter_ms[1] * 0.001f};
        c.when = cue_hash(n.when);
        c.range = n.range;
        for (const f32 v : {n.volume_db, n.volume_jitter_db, n.pitch_st, n.pitch_jitter_st, n.delay_ms, n.jitter_ms[0], n.jitter_ms[1],
                            n.lowpass_hz, n.lowpass_jitter_oct, n.highpass_hz, n.lufs, n.envelope_ms[0], n.envelope_ms[1], n.envelope_ms[2], n.weight, n.range[0], n.range[1], n.range[2], n.range[3]}) {
            if (!std::isfinite(v)) return bad(d.name, "has a non-finite value.");
        }
        if (n.delay_ms < 0.0f || n.jitter_ms[0] < 0.0f || n.jitter_ms[1] < n.jitter_ms[0] || std::abs(n.pitch_st) > 48.0f ||
            std::abs(n.pitch_jitter_st) > 24.0f || n.volume_db > 24.0f || !std::ranges::is_sorted(n.range)) {
            return bad(d.name, "has a negative delay, an unsorted range, or pitch / volume out of bounds.");
        }
        if (parent != nullptr && parent->type == "random" && !(n.weight > 0.0f)) return bad(d.name, "needs weights > 0 under random.");
        if (*type == CueNodeType::Wave) {
            if (n.clip.empty() || !n.children.empty()) return bad(d.name, "a wave node has a clip and no children.");
            const std::array<f32, 3>& env = n.envelope_ms;
            if (std::ranges::any_of(env, [](f32 v) { return v < 0.0f || v > 60000.0f; }) || (env[2] > 0.0f && n.loop)) {
                return bad(d.name, "needs envelope_ms in 0 - 60000 and no loop with it.");
            }
            auto asset = m.load_asset(n.clip, d.spatial, n.loop, n.lufs, env);
            if (!asset) return std::unexpected(asset.error());
            c.asset = asset->get();
            cue->assets.push_back(std::move(*asset));
            cue->has_loop = cue->has_loop || n.loop;
            c.lowpass_hz = n.lowpass_hz;
            c.lowpass_jitter_oct = n.lowpass_jitter_oct;
            c.highpass_hz = n.highpass_hz;
        } else {
            if (n.children.empty()) return bad(d.name, "a " + n.type + " node needs children.");
            if (n.lowpass_hz != 0.0f || n.highpass_hz != 0.0f || n.lufs != 0.0f || n.envelope_ms[2] != 0.0f || n.loop) {
                return bad(d.name, "filters, lufs, envelopes and loop belong to wave nodes.");
            }
            if (*type == CueNodeType::Random) {
                c.no_repeat = static_cast<u8>((std::min)(n.no_repeat, kMaxNoRepeat));
                c.random_state = static_cast<u16>(cue->random.size());
                cue->random.emplace_back();
            } else if (*type == CueNodeType::Switch) {
                if (n.param.empty()) return bad(d.name, "a switch node needs param (the state name).");
                c.state = cue_hash(n.param);
            } else if (*type == CueNodeType::Blend) {
                const auto it = std::ranges::find(cue->params, n.param, &CompiledCue::Param::name);
                if (n.param != "distance" && it == cue->params.end()) return bad(d.name, "blend uses the undeclared parameter '" + n.param + "'.");
                c.param = n.param == "distance" ? kDistanceParam : static_cast<i8>(it - cue->params.begin());
            }
            c.first_child = static_cast<u16>(items.size());
            c.child_count = static_cast<u16>(n.children.size());
            if (items.size() + n.children.size() > kMaxCueNodes) return bad(d.name, "has more than 128 nodes.");
            for (const CueNodeDesc& child : n.children) items.push_back({&child, &n, items[i].depth + 1});
        }
        cue->nodes.push_back(c);
    }
    return cue;
}

} // namespace yr::audio
