// Render thread: expansion of a cue tree into voices and the per-voice DSP.
#include "mixer_state.hpp"

namespace yr::audio {

namespace {

constexpr u64 kSeedMix = 0x9E3779B97F4A7C15ull;

/// Weighted pick that skips the last `no_repeat` choices.
u32 pick_random(const CompiledCue& cue, const CompiledNode& n, dsp::FastRng& rng) {
    CompiledCue::RandomState& st = cue.random[n.random_state];
    const u32 skip = (std::min)({static_cast<u32>(n.no_repeat), n.child_count - 1u, st.count, kMaxNoRepeat});
    const auto blocked = [&](u32 k) {
        for (u32 i = 0; i < skip; ++i) {
            if (st.last[(st.count - 1 - i) % kMaxNoRepeat] == k) return true;
        }
        return false;
    };
    f32 total = 0.0f;
    for (u32 k = 0; k < n.child_count; ++k) total += blocked(k) ? 0.0f : cue.nodes[n.first_child + k].weight;
    f32 x = rng.unit() * total;
    u32 choice = n.child_count;
    for (u32 k = 0; k < n.child_count; ++k) {
        if (blocked(k)) continue;
        choice = k; // the last allowed one absorbs rounding
        x -= cue.nodes[n.first_child + k].weight;
        if (x < 0.0f) break;
    }
    st.last[st.count % kMaxNoRepeat] = static_cast<u16>(choice);
    ++st.count;
    return choice;
}

/// 4-point Hermite; `s` points at the frame before the cursor.
f32 hermite(const f32* s, u32 stride, f32 t) {
    const f32 a = s[0], b = s[stride], c = s[stride * 2], d = s[stride * 3];
    const f32 c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

} // namespace

f32 range_gain(const std::array<f32, 4>& r, f32 v) {
    f32 x = 1.0f;
    if (v < r[1]) x = r[1] > r[0] ? (v - r[0]) / (r[1] - r[0]) : 0.0f;
    if (v > r[2]) x = r[3] > r[2] ? (r[3] - v) / (r[3] - r[2]) : 0.0f;
    return std::sin(std::clamp(x, 0.0f, 1.0f) * std::numbers::pi_v<f32> * 0.5f);
}

f32 Mixer::Impl::mod_gain(const MixInstance& in, const BlendMod& m) const {
    return range_gain(m.range, m.param == kDistanceParam ? in.distance : in.param[static_cast<usize>(m.param)]);
}

Mixer::Impl::Span Mixer::Impl::spawn(u32 instance, const CompiledCue& cue, u32 node, f32 at_s, f32 gain, f32 pitch_st,
                                     const std::array<BlendMod, kMaxBlendMods>& mods, u8 mod_count, u64 seed) {
    const CompiledNode& n = cue.nodes[node];
    MixInstance& in = r->instances[instance];
    dsp::FastRng rng(seed ^ (kSeedMix * (node + 1)) ^ (static_cast<u64>(n.seed) << 32));
    gain *= n.gain * dsp::db_to_gain(n.volume_jitter_db * rng.bipolar());
    pitch_st += n.pitch_st + n.pitch_jitter_st * rng.bipolar();
    at_s += n.delay_s + n.jitter_s[0] + (n.jitter_s[1] - n.jitter_s[0]) * rng.unit();
    Span span{at_s, at_s};
    const auto child = [&](u32 k, f32 start) {
        const Span c = spawn(instance, cue, n.first_child + k, start, gain, pitch_st, mods, mod_count, seed);
        span.end = (std::max)(span.end, c.end);
        return c;
    };
    switch (n.type) {
    case CueNodeType::Layer:
        for (u32 k = 0; k < n.child_count; ++k) child(k, at_s);
        break;
    case CueNodeType::Random:
        child(pick_random(cue, n, rng), at_s);
        break;
    case CueNodeType::Switch: {
        u32 value = 0;
        for (const SwitchValue& s : r->states) {
            if (s.state == n.state) value = s.value;
        }
        for (u32 i = 0; i < in.switch_count; ++i) {
            if (in.switches[i].state == n.state) value = in.switches[i].value;
        }
        i32 chosen = -1;
        for (u32 k = 0; k < n.child_count; ++k) {
            const u32 when = cue.nodes[n.first_child + k].when;
            if (when == value && value != 0) {
                chosen = static_cast<i32>(k);
                break;
            }
            if (when == 0) chosen = static_cast<i32>(k);
        }
        if (chosen >= 0) child(static_cast<u32>(chosen), at_s);
        break;
    }
    case CueNodeType::Blend:
        for (u32 k = 0; k < n.child_count; ++k) {
            const BlendMod mod{n.param, cue.nodes[n.first_child + k].range};
            // A one-shot layer that is silent now stays silent for its whole short life.
            if (!cue.has_loop && mod_gain(in, mod) < 0.001f) continue;
            auto next = mods;
            u8 count = mod_count;
            f32 fixed = gain;
            if (count < kMaxBlendMods) next[count++] = mod;
            else fixed *= mod_gain(in, mod);
            const Span c = spawn(instance, cue, n.first_child + k, at_s, fixed, pitch_st, next, count, seed);
            span.end = (std::max)(span.end, c.end);
        }
        break;
    case CueNodeType::Sequence: {
        Span prev{at_s, at_s};
        for (u32 k = 0; k < n.child_count; ++k) {
            prev = child(k, cue.nodes[n.first_child + k].after_end ? prev.end : prev.start);
        }
        break;
    }
    case CueNodeType::Wave: {
        const auto it = std::ranges::find_if(r->voices, [](const MixVoice& v) { return !v.active; });
        if (it == r->voices.end()) {
            stats.rejected.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        MixVoice& v = *it;
        v = MixVoice{};
        v.active = true;
        v.loop = n.loop;
        v.role = n.role;
        v.band_split = n.role == CueRole::Core || n.role == CueRole::Body || n.role == CueRole::Tail;
        v.instance = instance;
        v.asset = n.asset;
        v.step = std::exp2(static_cast<f64>(pitch_st) / 12.0);
        v.delay = static_cast<u32>(at_s * r->rate + 0.5f);
        v.gain = gain;
        v.mods = mods;
        v.mod_count = mod_count;
        if (n.highpass_hz > 0.0f) {
            v.hp_on = true;
            v.hp.set(n.highpass_hz, r->rate);
        }
        if (n.lowpass_hz > 0.0f) {
            v.lp_on = true;
            v.lp.set(n.lowpass_hz * std::exp2(n.lowpass_jitter_oct * rng.bipolar()), r->rate);
        }
        if (v.band_split) v.split.set(cue.crossover_hz, r->rate);
        ++in.voices;
        span.end = at_s + static_cast<f32>(static_cast<f64>(n.asset->frames) / v.step) / r->rate;
        break;
    }
    }
    return span;
}

bool Mixer::Impl::render_voice(MixVoice& v, const MixInstance& in, bool split, f32* out, u32 channels) {
    if (v.delay >= kMixBlock) {
        v.delay -= kMixBlock;
        return true;
    }
    const u32 start = v.delay;
    v.delay = 0;
    f32 target = v.gain;
    for (u32 m = 0; m < v.mod_count; ++m) target *= mod_gain(in, v.mods[m]);
    const f64 length = static_cast<f64>(v.asset->frames);
    if (in.virtualized) { // inaudible: keep the phase only
        v.cursor += v.step * (kMixBlock - start);
        v.level = target;
        if (v.cursor < length) return true;
        v.cursor = std::fmod(v.cursor, length);
        return v.loop;
    }
    f32 level = v.level < 0.0f ? target : v.level;
    const f32 dg = (target - level) / static_cast<f32>(kMixBlock - start);
    const f32 split_target = v.band_split && split ? 1.0f : 0.0f;
    // A layer that starts together with the sub is split from its first sample.
    f32 split_mix = v.level < 0.0f ? split_target : v.split_mix;
    const f32 ds = (split_target - split_mix) / static_cast<f32>(kMixBlock - start);
    const u32 ac = v.asset->channels;
    const f32* data = v.asset->samples.data();
    bool alive = true;
    for (u32 i = start; i < kMixBlock; ++i) {
        const u32 index = static_cast<u32>(v.cursor);
        const f32 t = static_cast<f32>(v.cursor - index);
        level += dg;
        split_mix += ds;
        f32 last = 0.0f;
        for (u32 c = 0; c < channels; ++c) {
            if (c < ac) {
                f32 x = hermite(data + static_cast<usize>(index) * ac + c, ac, t);
                if (v.hp_on) x = v.hp_state[c].highpass(v.hp, x);
                if (v.band_split) x += split_mix * (v.split_state[c].highpass(v.split, x) - x);
                if (v.lp_on) x = v.lp_state[c].lowpass(v.lp, x);
                last = x * level;
            }
            out[i * channels + c] += last;
        }
        v.cursor += v.step;
        if (v.cursor >= length) {
            if (!v.loop) {
                alive = false;
                break;
            }
            v.cursor -= length;
        }
    }
    v.level = target;
    v.split_mix = split_target;
    return alive;
}

} // namespace yr::audio
