// JSON and validation of the bus mix and the music tracks (game / loading thread).
#include "mixer_state.hpp"

#include "yunreal/audio/loudness.hpp"

#include <glaze/glaze.hpp>

#include <format>

namespace yr::audio {

namespace {

constexpr std::array<const char*, kBusCount> kBusNames{"master", "bgm", "sfx", "voice", "ambient"};

template <typename T>
Result<T> parse(std::string_view json, const char* what) {
    T out{};
    if (const auto ec = glz::read_json(out, json); ec) {
        return make_error(ErrorCode::ParseError, std::format("Invalid {} JSON.", what), glz::format_error(ec, json));
    }
    return out;
}

bool range_ok(const std::array<f32, 4>& r) {
    return std::ranges::all_of(r, [](f32 v) { return std::isfinite(v); }) && std::ranges::is_sorted(r);
}

Result<void> fill_buses(const std::map<std::string, BusMix>& in, MixData::BusState& out) {
    out.lowpass_hz.fill(kOpenHz);
    for (const auto& [name, mix] : in) {
        auto bus = parse_bus(name);
        if (!bus) return std::unexpected(bus.error());
        if (!std::isfinite(mix.gain_db) || mix.gain_db > 24.0f || !(mix.lowpass_hz >= 20.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Bus gain must be <= 24 dB and low-pass >= 20 Hz.", name);
        }
        out.gain_db[static_cast<usize>(*bus)] = (std::max)(mix.gain_db, -120.0f);
        out.lowpass_hz[static_cast<usize>(*bus)] = (std::min)(mix.lowpass_hz, kOpenHz);
    }
    return {};
}

} // namespace

Result<Bus> parse_bus(std::string_view name) {
    for (usize i = 0; i < kBusCount; ++i) {
        if (name == kBusNames[i]) return static_cast<Bus>(i);
    }
    return make_error(ErrorCode::InvalidArgument, "Unknown bus (master, bgm, sfx, voice, ambient).", std::string(name));
}

const char* bus_name(Bus bus) noexcept { return kBusNames[static_cast<usize>(bus)]; }

Result<MixerDesc> parse_mixer_json(std::string_view json) { return parse<MixerDesc>(json, "mixer"); }
Result<MusicDesc> parse_music_json(std::string_view json) { return parse<MusicDesc>(json, "music"); }

MixerDesc default_mixer_desc() {
    MixerDesc d;
    d.snapshots = {
        {.name = "explore", .fade_s = 1.5f, .buses = {}},
        {.name = "tension", .fade_s = 1.0f, .buses = {{"bgm", {.gain_db = 1.5f}}, {"ambient", {.gain_db = -4.0f, .lowpass_hz = 6000.0f}}}},
        {.name = "pause", .fade_s = 0.25f,
         .buses = {{"bgm", {.gain_db = -4.0f, .lowpass_hz = 900.0f}}, {"sfx", {.gain_db = -18.0f, .lowpass_hz = 900.0f}},
                   {"voice", {.gain_db = -12.0f, .lowpass_hz = 1500.0f}}, {"ambient", {.gain_db = -9.0f, .lowpass_hz = 700.0f}}}},
    };
    d.ducks = {
        {.trigger = "voice", .targets = {"bgm", "ambient", "sfx"}, .amount_db = -6.0f, .attack_ms = 10.0f, .release_ms = 400.0f},
        {.trigger = "impulse", .targets = {"bgm", "ambient", "voice"}, .amount_db = -8.0f, .attack_ms = 5.0f, .release_ms = 600.0f, .hold_ms = 180.0f},
    };
    d.groups = {
        {.name = "gunshot", .max_voices = 6, .cooldown_ms = 40.0f},
        {.name = "explosion", .max_voices = 4, .cooldown_ms = 60.0f},
        {.name = "footstep", .max_voices = 6, .cooldown_ms = 60.0f},
        {.name = "impact", .max_voices = 8, .cooldown_ms = 25.0f},
        {.name = "creature", .max_voices = 4, .cooldown_ms = 80.0f},
        {.name = "ambience", .max_voices = 8, .cooldown_ms = 0.0f},
    };
    return d;
}

Result<std::shared_ptr<const MixData>> compile_mix(const MixerDesc& d, Mixer::Impl& impl) {
    auto out = std::make_shared<MixData>();
    const f32 rate = static_cast<f32>(impl.rate);
    if (auto r = fill_buses(d.buses, out->trims); !r) return std::unexpected(r.error());
    for (const MixSnapshotDesc& s : d.snapshots) {
        MixData::BusState state;
        if (auto r = fill_buses(s.buses, state); !r) return std::unexpected(r.error());
        if (s.name.empty() || !std::isfinite(s.fade_s)) return make_error(ErrorCode::InvalidArgument, "A mix snapshot needs a name and a finite fade.");
        out->snapshots.push_back(state);
        out->snapshot_names.push_back(s.name);
        out->snapshot_fade_s.push_back(std::clamp(s.fade_s, 0.0f, 60.0f));
    }
    if (d.ducks.size() > kMaxDucks) return make_error(ErrorCode::InvalidArgument, "At most 8 duck rules.");
    for (const DuckRule& r : d.ducks) {
        MixData::Duck k;
        if (r.trigger == "impulse") {
            k.trigger = kImpulseTrigger;
        } else {
            auto bus = parse_bus(r.trigger);
            if (!bus) return std::unexpected(bus.error());
            k.trigger = static_cast<u32>(*bus);
        }
        for (const std::string& t : r.targets) {
            auto bus = parse_bus(t);
            if (!bus) return std::unexpected(bus.error());
            if (static_cast<u32>(*bus) == k.trigger) return make_error(ErrorCode::InvalidArgument, "A bus cannot duck itself.", t);
            k.targets |= 1u << static_cast<u32>(*bus);
        }
        if (!(r.amount_db <= 0.0f && r.amount_db >= -24.0f) || !(r.attack_ms > 0.0f) || !(r.release_ms > 0.0f) || !(r.hold_ms >= 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "Duck rule: amount in [-24, 0] dB, attack and release > 0 ms.", r.trigger);
        }
        k.amount_db = r.amount_db;
        k.threshold = dsp::db_to_gain(r.threshold_db);
        k.attack = dsp::approach(r.attack_ms, kMixBlock, rate);
        k.release = dsp::approach(r.release_ms, kMixBlock, rate);
        k.hold_blocks = static_cast<u32>(r.hold_ms * 0.001f * rate / static_cast<f32>(kMixBlock));
        out->ducks.push_back(k);
    }
    {
        const std::scoped_lock lock(impl.load_mutex);
        for (const VoiceGroupDesc& g : d.groups) {
            if (g.name.empty() || g.max_voices == 0 || !(g.cooldown_ms >= 0.0f)) {
                return make_error(ErrorCode::InvalidArgument, "A voice group needs a name, max_voices > 0 and a cooldown >= 0.", g.name);
            }
            const u32 slot = impl.group_slot(g.name);
            if (slot >= kMaxGroups) return make_error(ErrorCode::OutOfMemory, "At most 64 voice groups.");
            out->groups[slot] = {g.max_voices, static_cast<u32>(g.cooldown_ms * 0.001f * rate)};
        }
    }
    out->limiter = d.limiter;
    out->rtpc_smoothing_ms = std::clamp(d.rtpc_smoothing_ms, 1.0f, 500.0f);
    out->micro_fade_frames = static_cast<u32>(std::clamp(d.micro_fade_ms, 1.0f, 50.0f) * 0.001f * rate);
    out->max_instances = std::clamp(d.max_instances, 1u, Mixer::kMaxInstances - 8); // 8 spare for sounds that fade out
    return out;
}

Result<std::shared_ptr<const MusicData>> compile_music(const MusicDesc& d, Mixer::Impl& impl) {
    if (d.name.empty() || d.segments.empty() || d.stems.empty() || d.stems.size() > kMaxStems || d.segments.size() > 64 ||
        !(d.bpm >= 20.0f && d.bpm <= 400.0f) || d.beats_per_bar == 0) {
        return make_error(ErrorCode::InvalidArgument, "Music needs a name, 1-8 stems, 1-64 segments, bpm in [20, 400] and beats_per_bar > 0.", d.name);
    }
    auto out = std::make_shared<MusicData>();
    out->name = d.name;
    out->beat_frames = 60.0 * impl.rate / static_cast<f64>(d.bpm);
    out->beats_per_bar = d.beats_per_bar;
    const auto find = [&](std::string_view name) -> i32 {
        for (usize i = 0; i < d.segments.size(); ++i) {
            if (d.segments[i].name == name) return static_cast<i32>(i);
        }
        return -1;
    };
    {
        const std::scoped_lock lock(impl.load_mutex);
        for (const MusicStemDesc& s : d.stems) {
            if (!range_ok(s.range)) return make_error(ErrorCode::InvalidArgument, "Stem range must be ascending.", s.name);
            const i32 rtpc = s.param.empty() ? -1 : impl.rtpc_slot(s.param);
            if (rtpc < 0 && !s.param.empty()) return make_error(ErrorCode::OutOfMemory, "At most 64 global parameters.", s.param);
            out->stems.push_back({rtpc, dsp::db_to_gain(s.gain_db), s.range,
                                  dsp::approach((std::max)(s.fade_s, 0.0f) * 1000.0f, kMixBlock, static_cast<f32>(impl.rate))});
        }
    }
    f32 loudest = -120.0f;
    for (usize i = 0; i < d.segments.size(); ++i) {
        const MusicSegmentDesc& s = d.segments[i];
        if (s.name.empty() || s.bars == 0 || s.clips.size() > d.stems.size() || find(s.name) != static_cast<i32>(i)) {
            return make_error(ErrorCode::InvalidArgument, "A music segment needs a unique name, bars > 0 and one clip per stem.", s.name);
        }
        MusicData::Segment seg;
        seg.name = s.name;
        seg.bars = s.bars;
        seg.frames = static_cast<u64>(std::llround(out->beat_frames * d.beats_per_bar * s.bars));
        seg.next = s.next.empty() ? static_cast<i32>(i) : find(s.next);
        if (seg.next < 0) return make_error(ErrorCode::NotFound, "Unknown next segment.", s.next);
        std::vector<f32> mix(static_cast<usize>(seg.frames) * 2, 0.0f);
        for (usize k = 0; k < s.clips.size(); ++k) {
            if (s.clips[k].empty()) continue;
            auto a = impl.load_asset(s.clips[k], false, false, 0.0f);
            if (!a) return std::unexpected(a.error());
            seg.clips[k] = a->get();
            const PcmAsset& pcm = **a;
            for (usize f = 0; f < (std::min)(seg.frames, static_cast<u64>(pcm.frames)); ++f) {
                mix[f * 2] += pcm.samples[(f + 1) * pcm.channels] * out->stems[k].gain;
                mix[f * 2 + 1] += pcm.samples[(f + 1) * pcm.channels + pcm.channels - 1] * out->stems[k].gain;
            }
            out->assets.push_back(std::move(*a));
        }
        loudest = (std::max)(loudest, integrated_lufs(mix, 2, impl.rate));
        out->segments.push_back(std::move(seg));
    }
    if (d.target_lufs < 0.0f && loudest > -70.0f) out->gain = dsp::db_to_gain(std::clamp(d.target_lufs - loudest, -40.0f, 24.0f));
    const usize n = d.segments.size();
    out->transitions.resize(n * n);
    for (usize from = 0; from < n; ++from) {
        for (usize to = 0; to < n; ++to) {
            MusicTransitionDesc best;
            i32 score = -1; // exact names beat "*"
            for (const MusicTransitionDesc& t : d.transitions) {
                const bool f_ok = t.from == "*" || t.from == d.segments[from].name, t_ok = t.to == "*" || t.to == d.segments[to].name;
                const i32 sc = (t.from != "*" ? 2 : 0) + (t.to != "*" ? 1 : 0);
                if (f_ok && t_ok && sc > score) {
                    best = t;
                    score = sc;
                }
            }
            constexpr std::array<std::string_view, 4> kQuantize{"immediate", "beat", "bar", "segment"};
            const auto q = std::ranges::find(kQuantize, best.quantize);
            if (q == kQuantize.end() || !(best.fade_ms >= 0.0f)) {
                return make_error(ErrorCode::InvalidArgument, "Transition: quantize is immediate | beat | bar | segment, fade_ms >= 0.", best.quantize);
            }
            out->transitions[from * n + to] = {static_cast<u32>(q - kQuantize.begin()),
                                               static_cast<u32>(best.fade_ms * 0.001f * static_cast<f32>(impl.rate)), best.keep_position};
        }
    }
    const i32 start = d.start.empty() ? 0 : find(d.start);
    if (start < 0) return make_error(ErrorCode::NotFound, "Unknown start segment.", d.start);
    out->start = static_cast<u32>(start);
    return out;
}

} // namespace yr::audio
