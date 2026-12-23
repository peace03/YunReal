#include "audio_internal.hpp"
#include "audio_nodes.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
// miniaudio extras (Freeverb-style verblib), compiled into this TU only.
#include <extras/nodes/ma_reverb_node/ma_reverb_node.c>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::audio {

namespace {

constexpr f32 kMaxTeleportSpeed = 100.0f;  // m/s; faster = teleport, velocity 0
constexpr f32 kOcclusionPeriod = 0.1f;     // ~10 Hz raycast per voice
constexpr f32 kOcclusionSmoothing = 0.08f; // s
constexpr f32 kZoneSmoothing = 0.25f;      // s (~95% after 0.75 s)
constexpr f32 kCombDelaySeconds = 0.031f;  // mean Freeverb comb delay
constexpr f32 kMaxEarlyDelayMs = 200.0f;

f32 max_cutoff(u32 sample_rate) {
    return (std::min)(20000.0f, 0.45f * static_cast<f32>(sample_rate));
}

f32 smoothing(f32 dt, f32 tau) {
    return 1.0f - std::exp(-dt / tau);
}

/// Freeverb feedback g = 10^(-3 D / RT60); verblib maps room -> g = room * 0.28 + 0.7.
f32 room_size_for_decay(f32 decay_s) {
    const f32 g = std::pow(10.0f, -3.0f * kCombDelaySeconds / (std::max)(decay_s, 0.05f));
    return std::clamp((g - verblib_offsetroom) / verblib_scaleroom, 0.0f, 1.0f);
}

/// 0 outside blend range, 1 inside the volume, linear across blend_distance_m.
f32 zone_weight(const ZoneInput& z, const Vec3& p) {
    f32 dist = 0.0f;
    if (z.sphere) {
        dist = (std::max)(0.0f, glm::length(p - z.center) - z.radius);
    } else {
        dist = glm::length(glm::max(glm::abs(p - z.center) - z.half_extents, Vec3(0.0f)));
    }
    if (dist <= 0.0f) return 1.0f;
    if (z.blend_distance_m <= 0.0f || dist >= z.blend_distance_m) return 0.0f;
    return 1.0f - dist / z.blend_distance_m;
}

/// Zones with any non-finite parameter are ignored, so zone_mix can never latch onto NaN.
bool zone_finite(const ZoneInput& z) {
    for (const f32 v : {z.half_extents.x, z.half_extents.y, z.half_extents.z, z.radius, z.blend_distance_m,
                        z.decay_time_s, z.early_delay_ms, z.early_gain, z.lowpass_hz, z.wet, z.center.x, z.center.y,
                        z.center.z}) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

bool apply_cutoff(ma_lpf_node& node, f32& current, f32 target, u32 channels, u32 rate) {
    if (current > 0.0f && std::abs(target / current - 1.0f) < 0.02f) {
        return false;
    }
    const ma_lpf_config cfg = ma_lpf_config_init(ma_format_f32, channels, rate, target, 2);
    // ponytail: reinit only updates biquad coefficients (state kept); not strictly synchronized
    // with the device thread, so it is throttled to >2% changes.
    ma_lpf_node_reinit(&cfg, &node);
    current = target;
    return true;
}

} // namespace

struct EnvBus {
    ma_splitter_node splitter{}; // out0 dry -> endpoint, out1 -> lpf -> reverb, out2 -> early delay,
                                 // out3 -> early reflection taps (stereo only)
    ma_lpf_node lpf{};
    ma_reverb_node reverb{};     // big (verblib buffers): EnvBus lives on the heap
    std::unique_ptr<ma_delay_node> delay;
    std::unique_ptr<EarlyReflectionNode> er;
    bool splitter_ok = false, lpf_ok = false, reverb_ok = false, er_ok = false;
    bool er_active = false;
    f32 lpf_cutoff = 0.0f;
    f32 room_size = -1.0f;
    f32 early_delay_ms = -1.0f;
};

void destroy_env_bus(EnvBus* bus) {
    if (bus == nullptr) return;
    if (bus->delay) ma_delay_node_uninit(bus->delay.get(), nullptr);
    if (bus->er_ok) er_node_uninit(bus->er.get());
    if (bus->reverb_ok) ma_reverb_node_uninit(&bus->reverb, nullptr);
    if (bus->lpf_ok) ma_lpf_node_uninit(&bus->lpf, nullptr);
    if (bus->splitter_ok) ma_splitter_node_uninit(&bus->splitter, nullptr);
    delete bus;
}

ma_node* AudioEngine::Impl::env_input() { return &bus->splitter; }

void AudioEngine::Impl::init_env_bus() {
    bus.reset();
    const u32 ch = desc.channels;
    if (ch != 1 && ch != 2) {
        return; // verblib supports mono/stereo only: keep the direct endpoint path
    }
    ma_node_graph* graph = ma_engine_get_node_graph(&engine);
    ma_node* endpoint = ma_engine_get_endpoint(&engine);
    std::unique_ptr<EnvBus, EnvBusDeleter> b(new EnvBus{});

    ma_splitter_node_config sc = ma_splitter_node_config_init(ch);
    sc.outputBusCount = ch == 2 ? 4 : 3;
    b->splitter_ok = ma_splitter_node_init(graph, &sc, nullptr, &b->splitter) == MA_SUCCESS;
    const ma_lpf_node_config lc = ma_lpf_node_config_init(ch, desc.sample_rate, max_cutoff(desc.sample_rate), 2);
    b->lpf_ok = ma_lpf_node_init(graph, &lc, nullptr, &b->lpf) == MA_SUCCESS;
    ma_reverb_node_config rc = ma_reverb_node_config_init(ch, desc.sample_rate);
    rc.dryVolume = 0.0f; // the dry signal goes through splitter out0
    b->reverb_ok = ma_reverb_node_init(graph, &rc, nullptr, &b->reverb) == MA_SUCCESS;
    if (!b->splitter_ok || !b->lpf_ok || !b->reverb_ok) {
        return;
    }
    b->lpf_cutoff = max_cutoff(desc.sample_rate);
    ma_node_attach_output_bus(&b->splitter, 0, endpoint, 0);
    ma_node_attach_output_bus(&b->splitter, 1, &b->lpf, 0);
    ma_node_attach_output_bus(&b->lpf, 0, &b->reverb, 0);
    ma_node_attach_output_bus(&b->reverb, 0, endpoint, 0);
    ma_node_set_output_bus_volume(&b->reverb, 0, 0.0f); // no zone = no reverb
    if (ch == 2) {
        b->er = std::make_unique<EarlyReflectionNode>();
        b->er_ok = er_node_init(graph, b->er.get()) == MA_SUCCESS;
        if (b->er_ok) {
            ma_node_attach_output_bus(&b->er->base, 0, endpoint, 0);
            ma_node_attach_output_bus(&b->splitter, 3, &b->er->base, 0);
            ma_node_set_state(&b->er->base, ma_node_state_stopped); // acoustics off: not processed
        } else {
            b->er.reset();
        }
    }
    bus = std::move(b);
}

void AudioEngine::Impl::route_voice(Voice& v, const VoiceDesc& d) {
    if (!d.spatial || !bus) {
        return; // non-spatial / UI: stays on the endpoint (no reverb, no occlusion)
    }
    ma_node_graph* graph = ma_engine_get_node_graph(&engine);
    ma_node* target = &bus->splitter;
    // Binaural: sound (mono, gain + doppler) -> [lpf mono] -> HRTF (stereo) -> splitter.
    const bool binaural = use_binaural(d);
    if (binaural) {
        auto node = std::unique_ptr<HrtfNode, HrtfDeleter>(new HrtfNode{});
        if (hrtf_node_init(graph, desc.sample_rate, node.get()) == MA_SUCCESS) {
            ma_node_attach_output_bus(&node->base, 0, &bus->splitter, 0);
            node->external = &steam_hrtf;
            node->slot = v.steam_slot;
            target = &node->base;
            v.hrtf = std::move(node);
        } else {
            node.release(); // init failed: nothing to uninit
        }
    }
    if (d.occlusion_enabled || acoustics_on()) {
        const f32 hz = max_cutoff(desc.sample_rate);
        const u32 ch = v.hrtf ? 1u : desc.channels;
        const ma_lpf_node_config lc = ma_lpf_node_config_init(ch, desc.sample_rate, hz, 2);
        if (ma_lpf_node_init(graph, &lc, nullptr, &v.lpf) == MA_SUCCESS) {
            v.has_lpf = true;
            v.lpf_cutoff = hz;
            ma_node_attach_output_bus(&v.lpf, 0, target, 0);
            target = &v.lpf;
        }
    }
    ma_node_attach_output_bus(&v.sound, 0, target, 0);
}

void AudioEngine::Impl::update_motion(f32 dt) {
    const auto velocity = [dt](const Vec3& now, const Vec3& last, bool has_last) {
        if (!has_last || dt <= 0.0f) return Vec3(0.0f);
        const Vec3 vel = (now - last) / dt;
        return glm::length(vel) > kMaxTeleportSpeed ? Vec3(0.0f) : vel;
    };
    const Vec3 lv = velocity(listener.position, listener_last_position, listener_has_last);
    if (dt > 0.0f || !listener_has_last) {
        listener.velocity = lv;
        ma_engine_listener_set_velocity(&engine, 0, lv.x, lv.y, lv.z);
        listener_last_position = listener.position;
        listener_has_last = true;
    }
    for (auto& vp : voices) {
        Voice& v = *vp;
        if (!v.alive || !v.spatial || v.doppler_factor <= 0.0f || (dt <= 0.0f && v.has_last_position)) {
            continue;
        }
        const Vec3 vel = velocity(v.position, v.last_position, v.has_last_position);
        ma_sound_set_velocity(&v.sound, vel.x, vel.y, vel.z);
        v.last_position = v.position;
        v.has_last_position = true;
    }
}

void AudioEngine::Impl::update_occlusion(f32 dt, bool use_query) {
    if (!occlusion_query || (acoustics_on() && !geometry.empty())) {
        return; // no query, or the ray-traced paths own filter and gain (update_acoustics)
    }
    const f32 hi = max_cutoff(desc.sample_rate);
    for (auto& vp : voices) {
        Voice& v = *vp;
        if (!v.alive || !v.has_lpf) {
            continue;
        }
        v.occlusion_timer -= dt;
        if (use_query && (!v.occlusion_sampled || v.occlusion_timer <= 0.0f)) {
            f32 occ = occlusion_query(listener.position, v.position, v.entity_id);
            occ = std::isfinite(occ) ? std::clamp(occ, 0.0f, 1.0f) : 0.0f;
            v.occlusion_target = occ;
            v.occlusion_timer = kOcclusionPeriod;
            if (!v.occlusion_sampled) {
                v.occlusion = occ; // first sample snaps (no fade-in at scene load)
                v.occlusion_sampled = true;
            }
        }
        v.occlusion += (v.occlusion_target - v.occlusion) * smoothing(dt, kOcclusionSmoothing);
        const f32 lo = std::clamp(v.occlusion_min_hz, 20.0f, hi);
        const f32 cutoff = std::exp(std::lerp(std::log(hi), std::log(lo), v.occlusion)); // log interpolation
        apply_cutoff(v.lpf, v.lpf_cutoff, cutoff, desc.channels, desc.sample_rate);
        const f32 gain = std::pow(10.0f, v.occlusion * v.occlusion_gain_db / 20.0f);
        ma_sound_set_volume(&v.sound, v.base_volume * gain);
    }
}

void AudioEngine::Impl::update_reverb(const FrameInput& in, f32 dt) {
    if (!bus) {
        return;
    }
    struct Hit {
        i32 priority;
        f32 weight;
        const ZoneInput* zone;
    };
    std::vector<Hit> hits;
    for (const ZoneInput& z : in.zones) {
        if (!zone_finite(z)) continue;
        const f32 w = zone_weight(z, listener.position);
        if (std::isfinite(w) && w > 0.0f) hits.push_back({z.priority, w, &z});
    }
    std::ranges::stable_sort(hits, [](const Hit& a, const Hit& b) { return a.priority > b.priority; });

    // Higher priority zones claim their weight first; lower ones fill what is left.
    ZoneMix target = zone_mix_valid ? zone_mix : ZoneMix{};
    target.wet = 0.0f;
    target.early_gain = 0.0f;
    f32 remaining = 1.0f, total = 0.0f, decay = 0.0f, log_lp = 0.0f, best = 0.0f, early_ms = bus->early_delay_ms;
    for (const Hit& h : hits) {
        const f32 w = h.weight * remaining;
        remaining -= w;
        total += w;
        target.wet += w * std::clamp(h.zone->wet, 0.0f, 1.0f);
        target.early_gain += w * std::clamp(h.zone->early_gain, 0.0f, 1.0f);
        decay += w * h.zone->decay_time_s;
        log_lp += w * std::log(std::clamp(h.zone->lowpass_hz, 20.0f, max_cutoff(desc.sample_rate)));
        if (w > best) {
            best = w;
            early_ms = std::clamp(h.zone->early_delay_ms, 1.0f, kMaxEarlyDelayMs);
        }
    }
    // Item 175: what the zones leave is filled by the geometry estimate (listener rays).
    const bool geo = acoustics_on() && room_valid && room.enclosure > 0.0f;
    if (geo && remaining > 0.0f) {
        const f32 w = remaining;
        target.wet += w * std::clamp(0.5f * std::pow(room.enclosure, 1.5f), 0.0f, 0.5f);
        decay += w * room.rt60_s;
        log_lp += w * std::log(std::lerp(12000.0f, 2500.0f, std::clamp(room.absorption, 0.0f, 1.0f)));
        total += w;
    }
    if (steam_reverb_on.load(std::memory_order_relaxed)) target.wet = target.early_gain = 0.0f; // replaced
    update_early_reflections();
    if (total > 0.0f) { // outside every zone: keep the tone, only fade the sends
        target.decay_s = decay / total;
        target.lowpass_hz = std::exp(log_lp / total);
    }
    const f32 a = zone_mix_valid ? smoothing(dt, kZoneSmoothing) : 1.0f;
    zone_mix.wet += (target.wet - zone_mix.wet) * a;
    zone_mix.early_gain += (target.early_gain - zone_mix.early_gain) * a;
    zone_mix.decay_s += (target.decay_s - zone_mix.decay_s) * a;
    zone_mix.lowpass_hz += (target.lowpass_hz - zone_mix.lowpass_hz) * a;
    zone_mix_valid = true;

    ma_node_set_output_bus_volume(&bus->reverb, 0, zone_mix.wet);
    apply_cutoff(bus->lpf, bus->lpf_cutoff, zone_mix.lowpass_hz, desc.channels, desc.sample_rate);
    const f32 room_sz = room_size_for_decay(zone_mix.decay_s);
    if (std::abs(room_sz - bus->room_size) > 0.005f) {
        verblib_set_room_size(&bus->reverb.reverb, room_sz); // ponytail: plain float writes, tolerated race
        bus->room_size = room_sz;
    }
    // Early reflection: one delay tap of the dominant zone (rebuilt only when that delay changes).
    if (early_ms > 0.0f && std::abs(early_ms - bus->early_delay_ms) >= 1.0f) {
        const auto frames = static_cast<ma_uint32>(early_ms * 0.001f * static_cast<f32>(desc.sample_rate));
        ma_delay_node_config dc = ma_delay_node_config_init(desc.channels, desc.sample_rate, (std::max)(frames, 1u), 0.0f);
        auto node = std::make_unique<ma_delay_node>();
        if (ma_delay_node_init(ma_engine_get_node_graph(&engine), &dc, nullptr, node.get()) == MA_SUCCESS) {
            ma_node_set_output_bus_volume(node.get(), 0, zone_mix.early_gain); // gain set before it is audible
            ma_node_attach_output_bus(node.get(), 0, ma_engine_get_endpoint(&engine), 0);
            ma_node_attach_output_bus(&bus->splitter, 2, node.get(), 0);
            if (bus->delay) ma_delay_node_uninit(bus->delay.get(), nullptr);
            bus->delay = std::move(node);
            bus->early_delay_ms = early_ms;
        }
    }
    if (bus->delay) {
        ma_node_set_output_bus_volume(bus->delay.get(), 0, zone_mix.early_gain);
    }
    stats.reverb_wet = zone_mix.wet;
    stats.reverb_decay_s = zone_mix.decay_s;
}

void AudioEngine::Impl::update_early_reflections() {
    if (!bus || !bus->er_ok) {
        return;
    }
    const bool on = acoustics_on() && room_valid && !steam_reverb_on.load(std::memory_order_relaxed);
    EarlyReflectionNode::Taps taps;
    if (on) {
        Vec3 right = glm::cross(listener.forward, listener.up);
        right = glm::length(right) > 1e-6f ? glm::normalize(right) : Vec3(1.0f, 0.0f, 0.0f);
        for (const EarlyTap& t : tracer.early_taps()) {
            if (taps.count >= EarlyReflectionNode::kMaxTaps) break;
            const f32 x = std::clamp(glm::dot(t.direction, right), -1.0f, 1.0f);
            const u32 k = taps.count++;
            taps.delay[k] = t.delay_s * static_cast<f32>(desc.sample_rate);
            taps.gain_l[k] = t.gain * std::sqrt(0.5f * (1.0f - x));
            taps.gain_r[k] = t.gain * std::sqrt(0.5f * (1.0f + x));
        }
    }
    er_node_set_taps(bus->er.get(), taps);
    stats.early_reflection_taps = taps.count;
    if (on != bus->er_active) {
        ma_node_set_state(&bus->er->base, on ? ma_node_state_started : ma_node_state_stopped);
        bus->er_active = on;
    }
}

} // namespace yr::audio
