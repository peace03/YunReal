// Render thread of the bus mixer: commands, instances (stealing, virtualisation, spatialisation),
// ducking, snapshots and the bus / master strips. No allocation, lock or I/O in this file.
#include "mixer_state.hpp"

#include <tuple>

namespace yr::audio {

namespace {

constexpr f32 kInaudible = 0.001f; // -60 dB
constexpr f32 kInvBlock = 1.0f / static_cast<f32>(kMixBlock);

/// Inverse distance with a window that reaches zero at `max`, so leaving the range never clicks.
f32 attenuation(f32 distance, f32 min_d, f32 max_d) {
    if (distance <= min_d) return 1.0f;
    const f32 x = distance / max_d;
    const f32 w = (std::max)(0.0f, 1.0f - x * x * x * x);
    return min_d / distance * w * w;
}

f32 rms_db(f64 acc) {
    return dsp::gain_to_db(static_cast<f32>(std::sqrt(acc / (2.0 * kMixBlock))));
}

/// Gain ramp + low-pass of one strip over a block.
void run_strip(BusStrip& st, f32 gain, f32 lowpass_hz, f32 rate, f32* s) {
    if (st.gain < 0.0f) st.gain = gain;
    const f32 mix = lowpass_hz < 18000.0f ? 1.0f : 0.0f;
    const bool filter = mix > 0.0f || st.lp_mix > 0.0f;
    dsp::SvfCoeffs c;
    if (filter) c.set(lowpass_hz, rate);
    const f32 dg = (gain - st.gain) * kInvBlock, dm = (mix - st.lp_mix) * kInvBlock;
    for (u32 i = 0; i < kMixBlock; ++i) {
        const f32 g = st.gain + dg * static_cast<f32>(i + 1);
        const f32 m = st.lp_mix + dm * static_cast<f32>(i + 1);
        for (u32 ch = 0; ch < 2; ++ch) {
            f32& x = s[i * 2 + ch];
            if (filter) x += m * (st.lp[ch].lowpass(c, x) - x);
            x *= g;
        }
    }
    if (!filter) st.lp = {};
    st.gain = gain;
    st.lp_mix = mix;
}

} // namespace

void Mixer::Impl::fade_out(MixInstance& in) {
    if (in.state == MixInstance::State::Playing) in.state = MixInstance::State::Fading;
}

void Mixer::Impl::end_instance(MixInstance& in) {
    const u32 index = static_cast<u32>(&in - r->instances.data());
    for (MixVoice& v : r->voices) {
        if (v.active && v.instance == index) v.active = false;
    }
    (void)ended.push(in.id);
    in.cue->users.fetch_sub(1, std::memory_order_release);
    in.cue = nullptr;
    in.state = MixInstance::State::Free;
}

void Mixer::Impl::start_cue(const MixCommand& c) {
    RenderState& s = *r;
    const CompiledCue* cue = c.index < kMaxCues ? slots[c.index].load(std::memory_order_seq_cst) : nullptr;
    const auto drop = [&](std::atomic<u64>& counter) {
        counter.fetch_add(1, std::memory_order_relaxed);
        (void)ended.push(c.id);
    };
    if (cue == nullptr) return drop(stats.rejected);
    const MixData::Group& group = s.mix->groups[cue->group];
    const u64 last = s.last_play[c.index];
    if (last != 0 && s.frame + 1 - last < group.cooldown_frames) return drop(stats.cooldown);

    const f32 distance = cue->spatial ? glm::length(c.v0 - s.ear) : 0.0f;
    const f32 audible = cue->gain * c.a * (cue->spatial ? attenuation(distance, cue->min_distance, cue->max_distance) : 1.0f);
    // One pass for the group cap, one for the overall cap.
    for (const bool same_group : {true, false}) {
        u32 count = 0;
        MixInstance* victim = nullptr;
        for (MixInstance& in : s.instances) {
            if (in.state != MixInstance::State::Playing || in.virtualized) continue;
            if (same_group && in.cue->group != cue->group) continue;
            ++count;
            const auto rank = [](const MixInstance& i) { return std::tuple(i.cue->priority, i.audible, i.start_frame); };
            if (victim == nullptr || rank(in) < rank(*victim)) victim = &in;
        }
        if (count < (same_group ? group.max_voices : s.mix->max_instances)) continue;
        if (victim->cue->priority > cue->priority ||
            (victim->cue->priority == cue->priority && victim->audible > audible * 1.0001f)) {
            return drop(stats.rejected);
        }
        fade_out(*victim);
        stats.stolen.fetch_add(1, std::memory_order_relaxed);
    }
    const auto free = std::ranges::find_if(s.instances, [](const MixInstance& i) { return i.state == MixInstance::State::Free; });
    if (free == s.instances.end()) return drop(stats.rejected);

    MixInstance& in = *free;
    in = MixInstance{};
    in.state = MixInstance::State::Playing;
    in.id = c.id;
    in.cue = cue;
    cue->users.fetch_add(1, std::memory_order_relaxed);
    in.start_frame = s.frame;
    in.volume = c.a;
    in.position = c.v0;
    in.distance = distance;
    in.audible = audible;
    in.occ_log_hz = std::log(kOpenHz);
    in.switches = c.switches;
    in.switch_count = c.switch_count;
    for (usize k = 0; k < cue->params.size(); ++k) {
        const auto& p = cue->params[k];
        const f32 v = (c.param_mask >> k) & 1u ? c.params[k]
                      : p.global >= 0          ? s.rtpc[static_cast<usize>(p.global)]
                                               : p.value;
        in.param[k] = in.param_target[k] = v;
    }
    s.last_play[c.index] = s.frame + 1;
    if (cue->duck_impulse) s.impulse = true;
    spawn(static_cast<u32>(&in - s.instances.data()), *cue, 0, static_cast<f32>(c.frames) / s.rate, 1.0f,
          12.0f * std::log2(c.b), {}, 0, c.seed);
    stats.plays.fetch_add(1, std::memory_order_relaxed);
    if (in.voices == 0) end_instance(in); // e.g. a switch without a matching child
}

void Mixer::Impl::run_commands() {
    RenderState& s = *r;
    const auto find = [&](u32 id) -> MixInstance* {
        for (MixInstance& in : s.instances) {
            if (in.state != MixInstance::State::Free && in.id == id) return &in;
        }
        return nullptr;
    };
    MixCommand c;
    while (commands.pop(c)) {
        using T = MixCommand::Type;
        switch (c.type) {
        case T::Play: start_cue(c); break;
        case T::Stop: if (MixInstance* in = find(c.id)) fade_out(*in); break;
        case T::Position: if (MixInstance* in = find(c.id)) in->position = c.v0; break;
        case T::Volume: if (MixInstance* in = find(c.id)) in->volume = c.a; break;
        case T::Occlusion:
            if (MixInstance* in = find(c.id)) in->occlusion = {.gain = c.a, .lowpass_hz = c.b, .apparent_position = c.v0, .moved = c.flag};
            break;
        case T::Param:
            if (MixInstance* in = find(c.id); in != nullptr && c.index < kMaxCueParams) in->param_target[c.index] = c.a;
            break;
        case T::Rtpc:
            s.rtpc_target[c.index] = c.a;
            if (c.flag) s.rtpc[c.index] = c.a; // first value: nothing to glide from
            break;
        case T::State: s.states[c.index] = c.switches[0]; break;
        case T::Snapshot:
            s.from = s.now;
            s.snapshot = static_cast<i32>(c.index);
            s.snapshot_t = 0.0f;
            s.snapshot_step = c.a > 0.0f ? static_cast<f32>(kMixBlock) / (c.a * s.rate) : 1.0f;
            break;
        case T::BusVolume: s.user_volume[c.index] = c.a; break;
        case T::Listener:
            s.ear = c.v0;
            s.front = c.v1;
            s.up = c.v2;
            s.right = glm::cross(c.v1, c.v2);
            s.binaural = c.flag;
            break;
        case T::MusicPlay:
        case T::MusicGoto:
        case T::MusicStop: music_command(c); break;
        }
    }
    OcclusionUpdate o;
    while (occlusion.pop(o)) {
        if (MixInstance* in = find(o.id)) in->occlusion = o.spatial;
    }
}

void Mixer::Impl::render_instance(u32 index) {
    RenderState& s = *r;
    MixInstance& in = s.instances[index];
    const CompiledCue& cue = *in.cue;
    const f32 block_smooth = dsp::approach(20.0f, kMixBlock, s.rate);
    const Vec3 pos = in.occlusion.moved ? in.occlusion.apparent_position : in.position;
    const Vec3 rel = pos - s.ear;
    in.distance = cue.spatial ? glm::length(in.position - s.ear) : 0.0f;
    in.occ_gain += (in.occlusion.gain - in.occ_gain) * block_smooth;
    in.occ_log_hz += (std::log(std::clamp(in.occlusion.lowpass_hz, 20.0f, kOpenHz)) - in.occ_log_hz) * block_smooth;
    for (usize k = 0; k < cue.params.size(); ++k) {
        const auto& p = cue.params[k];
        const f32 ms = p.smoothing_ms > 0.0f ? p.smoothing_ms : s.mix->rtpc_smoothing_ms;
        const f32 target = p.global >= 0 ? s.rtpc[static_cast<usize>(p.global)] : in.param_target[k];
        in.param[k] += (target - in.param[k]) * (p.global >= 0 ? 1.0f : dsp::approach(ms, kMixBlock, s.rate));
    }
    const f32 target = cue.gain * in.volume * in.occ_gain *
                       (cue.spatial ? attenuation(in.distance, cue.min_distance, cue.max_distance) : 1.0f);
    in.audible = target;
    // Loops nobody hears only advance their phase. The gain was ramped to (almost) zero before.
    const f32 level = in.level < 0.0f ? target : in.level;
    if (cue.has_loop) {
        const bool quiet = target < (in.virtualized ? kInaudible * 1.5f : kInaudible) && level < kInaudible * 1.5f;
        if (in.virtualized && !quiet) in.restart_binaural = true;
        in.virtualized = quiet;
    }
    const bool mono = cue.spatial;
    const u32 channels = mono ? 1u : 2u;
    alignas(32) std::array<f32, kMixBlock * 2> buf;
    if (!in.virtualized) std::fill_n(buf.data(), kMixBlock * channels, 0.0f);
    for (MixVoice& v : s.voices) {
        if (!v.active || v.instance != index) continue;
        if (!render_voice(v, in, s.group_sub[cue.group], buf.data(), channels)) {
            v.active = false;
            --in.voices;
        }
    }
    const bool fading = in.state == MixInstance::State::Fading;
    const bool finished = in.voices == 0;
    if (in.virtualized) {
        in.level = 0.0f; // fades back in over one block
        if (fading || finished) end_instance(in);
        return;
    }
    const f32 occ_hz = std::exp(in.occ_log_hz);
    dsp::SvfCoeffs occ;
    const bool occluded = mono && occ_hz < 18000.0f;
    if (occluded) occ.set(occ_hz, s.rate);
    const f32 dg = (target - level) * kInvBlock;
    const f32 df = fading ? 1.0f / static_cast<f32>(s.mix->micro_fade_frames) : 0.0f;
    for (u32 i = 0; i < kMixBlock; ++i) {
        in.fade = (std::max)(0.0f, in.fade - df);
        const f32 g = (level + dg * static_cast<f32>(i + 1)) * in.fade;
        for (u32 c = 0; c < channels; ++c) {
            f32& x = buf[i * channels + c];
            if (occluded) x = in.occ_lp.lowpass(occ, x);
            x *= g;
        }
    }
    in.level = target;
    f32* out = s.bus_in[static_cast<usize>(cue.bus)][mono ? 1 : 0].data();
    if (!mono) {
        for (u32 i = 0; i < kMixBlock * 2; ++i) out[i] += buf[i];
    } else {
        const f32 len = glm::length(rel);
        const Vec3 dir = len > 1e-3f ? Vec3(glm::dot(rel, s.right), glm::dot(rel, s.up), glm::dot(rel, s.front)) / len
                                     : Vec3(0.0f, 0.0f, 1.0f);
        if (s.binaural) {
            StereoBlock ears;
            if (IBinauralRenderer* ext = binaural.load(std::memory_order_acquire)) {
                ext->process(index, in.restart_binaural, dir, buf.data(), ears.data());
            } else {
                if (in.restart_binaural) in.hrtf = HrtfKernel{};
                in.hrtf.process(buf.data(), ears.data(), kMixBlock, std::atan2(dir.x, dir.z),
                                std::asin(std::clamp(dir.y, -1.0f, 1.0f)), s.rate);
            }
            in.restart_binaural = false;
            for (u32 i = 0; i < kMixBlock * 2; ++i) out[i] += ears[i];
        } else {
            in.restart_binaural = true;
            const std::array<f32, 2> pan{std::sqrt(0.5f * (1.0f - dir.x)), std::sqrt(0.5f * (1.0f + dir.x))};
            if (in.pan[0] < 0.0f) in.pan = pan;
            for (u32 c = 0; c < 2; ++c) {
                const f32 dp = (pan[c] - in.pan[c]) * kInvBlock;
                for (u32 i = 0; i < kMixBlock; ++i) out[i * 2 + c] += buf[i] * (in.pan[c] + dp * static_cast<f32>(i + 1));
            }
            in.pan = pan;
        }
    }
    if (finished || (fading && in.fade <= 0.0f)) end_instance(in);
}

void Mixer::Impl::update_mix() {
    RenderState& s = *r;
    const MixData& m = *s.mix;
    const MixData::BusState* to = s.snapshot >= 0 && static_cast<usize>(s.snapshot) < m.snapshots.size()
                                      ? &m.snapshots[static_cast<usize>(s.snapshot)]
                                      : nullptr;
    s.snapshot_t = (std::min)(1.0f, s.snapshot_t + s.snapshot_step);
    const f32 t = s.snapshot_t * s.snapshot_t * (3.0f - 2.0f * s.snapshot_t);
    for (usize b = 0; b < kBusCount; ++b) {
        const f32 gain = m.trims.gain_db[b] + (to != nullptr ? to->gain_db[b] : 0.0f);
        const f32 hz = std::log((std::min)(m.trims.lowpass_hz[b], to != nullptr ? to->lowpass_hz[b] : kOpenHz));
        s.now.gain_db[b] = std::lerp(s.from.gain_db[b], gain, t);
        s.now.lowpass_hz[b] = std::lerp(s.from.lowpass_hz[b], hz, t); // log(Hz)
        // The trigger level includes this block's cue audio (no added detector delay for it).
        f64 acc = 0.0;
        for (const StereoBlock& path : s.bus_in[b]) {
            for (const f32 x : path) acc += static_cast<f64>(x) * x;
        }
        s.trigger_level[b] = (std::max)(s.trigger_level[b], static_cast<f32>(std::sqrt(acc * 0.5 * kInvBlock)));
    }
    s.duck_db.fill(0.0f);
    for (usize k = 0; k < m.ducks.size(); ++k) {
        const MixData::Duck& d = m.ducks[k];
        const bool loud = d.trigger == kImpulseTrigger ? s.impulse : s.trigger_level[d.trigger] > d.threshold;
        if (loud) s.duck_hold[k] = d.hold_blocks + 1;
        const bool on = s.duck_hold[k] > 0;
        if (on) --s.duck_hold[k];
        s.duck_env[k] += ((on ? 1.0f : 0.0f) - s.duck_env[k]) * (on ? d.attack : d.release);
        for (usize b = 0; b < kBusCount; ++b) { // the deepest rule wins; ducks never add up
            if ((d.targets >> b) & 1u) s.duck_db[b] = (std::min)(s.duck_db[b], d.amount_db * s.duck_env[k]);
        }
    }
    s.impulse = false;
}

void Mixer::begin_block() {
    Impl& m = *impl_;
    RenderState& s = *m.r;
    m.epoch.fetch_add(1, std::memory_order_seq_cst);
    const MixData* mix = m.mix.load(std::memory_order_seq_cst);
    if (mix != s.mix) {
        s.mix = mix;
        s.limiter.configure(mix->limiter);
    }
    m.run_commands();
    for (usize k = 0; k < kMaxRtpc; ++k) {
        s.rtpc[k] += (s.rtpc_target[k] - s.rtpc[k]) * dsp::approach(mix->rtpc_smoothing_ms, kMixBlock, s.rate);
    }
    for (auto& bus : s.bus_in) {
        for (StereoBlock& path : bus) path.fill(0.0f);
    }
    s.group_sub.fill(false);
    for (const MixVoice& v : s.voices) {
        if (v.active && v.role == CueRole::Sub && v.delay < kMixBlock && !s.instances[v.instance].virtualized) {
            s.group_sub[s.instances[v.instance].cue->group] = true;
        }
    }
    u32 instances = 0, virtual_voices = 0;
    for (u32 i = 0; i < kMaxInstances; ++i) {
        MixInstance& in = s.instances[i];
        if (in.state == MixInstance::State::Free) continue;
        m.render_instance(i);
        if (in.state == MixInstance::State::Free) continue;
        ++instances;
        if (in.virtualized) virtual_voices += in.voices;
    }
    m.render_music();
    m.update_mix();
    u32 voices = 0;
    for (const MixVoice& v : s.voices) voices += v.active ? 1u : 0u;
    m.stats.instances.store(instances, std::memory_order_relaxed);
    m.stats.voices.store(voices - virtual_voices, std::memory_order_relaxed);
    m.stats.virtual_voices.store(virtual_voices, std::memory_order_relaxed);
    s.trigger_acc.fill(0.0);
    s.reverb_send.fill(0.0f);
    s.out_acc.fill(0.0);
}

void Mixer::process_bus(Bus bus, bool spatial, f32* samples) {
    RenderState& s = *impl_->r;
    const usize b = static_cast<usize>(bus);
    const StereoBlock& cue = s.bus_in[b][spatial ? 1 : 0];
    for (u32 i = 0; i < kMixBlock * 2; ++i) {
        samples[i] += cue[i];
        s.trigger_acc[b] += static_cast<f64>(samples[i]) * samples[i];
    }
    run_strip(s.strips[b][spatial ? 1 : 0], dsp::db_to_gain(s.now.gain_db[b] + s.duck_db[b]) * s.user_volume[b],
              std::exp(s.now.lowpass_hz[b]), s.rate, samples);
    for (u32 i = 0; i < kMixBlock * 2; ++i) s.out_acc[b] += static_cast<f64>(samples[i]) * samples[i];
    if (spatial) {
        for (u32 i = 0; i < kMixBlock; ++i) s.reverb_send[i] += 0.5f * (samples[i * 2] + samples[i * 2 + 1]);
    }
}

void Mixer::finish_block(f32* samples) {
    Impl& m = *impl_;
    RenderState& s = *m.r;
    if (IReverbRenderer* reverb = m.reverb.load(std::memory_order_acquire)) reverb->process_reverb(s.reverb_send.data(), samples);
    run_strip(s.master, dsp::db_to_gain(s.now.gain_db[0] + s.duck_db[0]) * s.user_volume[0],
              std::exp(s.now.lowpass_hz[0]), s.rate, samples);
    s.limiter.process(samples, kMixBlock);
    for (u32 i = 0; i < kMixBlock * 2; ++i) s.out_acc[0] += static_cast<f64>(samples[i]) * samples[i];
    for (usize b = 0; b < kBusCount; ++b) {
        s.trigger_level[b] = static_cast<f32>(std::sqrt(s.trigger_acc[b] * 0.5 * kInvBlock));
        m.stats.duck_db[b].store(s.duck_db[b], std::memory_order_relaxed);
        m.stats.bus_db[b].store(rms_db(s.out_acc[b]), std::memory_order_relaxed);
    }
    const f32 g = s.limiter.min_gain();
    if (g < m.stats.limiter_min.load(std::memory_order_relaxed)) m.stats.limiter_min.store(g, std::memory_order_relaxed);
    s.frame += kMixBlock;
    m.epoch.fetch_add(1, std::memory_order_seq_cst);
}

void Mixer::render(f32* out, u32 frames) {
    const dsp::ScopedFlushDenormals ftz;
    Impl& m = *impl_;
    while (frames > 0) {
        if (m.fifo_left == 0) {
            begin_block();
            m.fifo.fill(0.0f);
            StereoBlock path;
            for (u32 b = 1; b < kBusCount; ++b) {
                for (const bool spatial : {false, true}) {
                    path.fill(0.0f);
                    process_bus(static_cast<Bus>(b), spatial, path.data());
                    for (u32 i = 0; i < kMixBlock * 2; ++i) m.fifo[i] += path[i];
                }
            }
            finish_block(m.fifo.data());
            m.fifo_left = kMixBlock;
        }
        const u32 n = (std::min)(frames, m.fifo_left);
        std::copy_n(m.fifo.data() + (kMixBlock - m.fifo_left) * 2, n * 2, out);
        out += n * 2;
        frames -= n;
        m.fifo_left -= n;
    }
}

} // namespace yr::audio
