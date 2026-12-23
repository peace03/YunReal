// Game thread side of the bus mixer: loading, publishing by pointer swap, commands.
#include "mixer_state.hpp"

#include "yunreal/audio/backend.hpp"

#include <charconv>
#include <format>
#include <utility>

namespace yr::audio {

Mixer::Mixer() : impl_(std::make_unique<Impl>()) {}
Mixer::~Mixer() = default;

Result<std::unique_ptr<Mixer>> Mixer::create(const MixerDesc& desc, u32 sample_rate) {
    if (sample_rate < 8000 || sample_rate > 192000) return make_error(ErrorCode::InvalidArgument, "Mixer rate must be 8-192 kHz.");
    std::unique_ptr<Mixer> out(new Mixer());
    Impl& m = *out->impl_;
    m.rate = sample_rate;
    m.r->rate = static_cast<f32>(sample_rate);
    m.r->now.lowpass_hz.fill(std::log(kOpenHz));
    m.r->limiter.init(m.r->rate);
    m.cues.resize(kMaxCues);
    if (auto r = out->configure(desc); !r) return std::unexpected(r.error());
    return out;
}

// ---- tables -----------------------------------------------------------------------------------------

i32 Mixer::Impl::rtpc_slot(std::string_view name) {
    if (const auto it = rtpc_slots.find(name); it != rtpc_slots.end()) return static_cast<i32>(it->second);
    if (rtpc_slots.size() >= kMaxRtpc) return -1;
    const u32 slot = static_cast<u32>(rtpc_slots.size());
    rtpc_slots.emplace(std::string(name), slot);
    return static_cast<i32>(slot);
}

u32 Mixer::Impl::group_slot(const std::string& name) {
    if (const auto it = group_slots.find(name); it != group_slots.end()) return it->second;
    if (group_slots.size() >= kMaxGroups) return kMaxGroups;
    const u32 slot = static_cast<u32>(group_slots.size());
    group_slots.emplace(name, slot);
    return slot;
}

bool Mixer::Impl::post(const MixCommand& c) {
    if (commands.push(c)) return true;
    ++ring_drops;
    return false;
}

void Mixer::Impl::collect() {
    // A swapped-out object can still be read by the block that was running at the swap (odd epoch).
    const u64 now = epoch.load(std::memory_order_seq_cst);
    const auto passed = [now](u64 at) { return (at & 1u) == 0 || now > at; };
    std::erase_if(old_cues, [&](const auto& o) { return passed(o.epoch) && o.data->users.load(std::memory_order_acquire) == 0; });
    std::erase_if(old_mix, [&](const auto& o) { return passed(o.epoch); });
    std::erase_if(old_tracks, [](const auto& t) { return t->users.load(std::memory_order_acquire) == 0; });
}

// ---- loading ----------------------------------------------------------------------------------------

void Mixer::set_clip_resolver(std::function<std::filesystem::path(std::string_view)> resolver) {
    const std::scoped_lock lock(impl_->load_mutex);
    impl_->resolver = std::move(resolver);
}

void Mixer::set_loader(std::string scheme, CuePcmLoader loader) {
    const std::scoped_lock lock(impl_->load_mutex);
    impl_->loaders[std::move(scheme)] = std::move(loader);
}

Result<void> Mixer::publish_cue(std::shared_ptr<CompiledCue> cue) {
    Impl& m = *impl_;
    if (!cue) return make_error(ErrorCode::InvalidArgument, "publish_cue: null cue.");
    u32 slot = 0;
    {
        const std::scoped_lock lock(m.load_mutex);
        if (const auto it = m.cue_slots.find(cue->name); it != m.cue_slots.end()) {
            slot = it->second;
        } else {
            slot = static_cast<u32>(m.cue_slots.size());
            if (slot >= kMaxCues) return make_error(ErrorCode::OutOfMemory, "At most 256 cues.", cue->name);
            m.cue_slots.emplace(cue->name, slot);
        }
    }
    cue->slot = slot;
    if (m.cues[slot]) cue->version = m.cues[slot]->version + 1;
    m.slots[slot].store(cue.get(), std::memory_order_seq_cst);
    if (m.cues[slot]) m.old_cues.push_back({std::move(m.cues[slot]), m.epoch.load(std::memory_order_seq_cst)});
    m.cues[slot] = std::move(cue);
    m.collect();
    return {};
}

Result<void> Mixer::load_cue(const CueDesc& desc) {
    auto cue = compile_cue(desc);
    if (!cue) return std::unexpected(cue.error());
    return publish_cue(std::move(*cue));
}

Result<void> Mixer::load_cue_json(std::string_view json) {
    auto desc = parse_cue_json(json);
    if (!desc) return std::unexpected(desc.error());
    return load_cue(*desc);
}

bool Mixer::has_cue(std::string_view name) const {
    const std::scoped_lock lock(impl_->load_mutex);
    return impl_->cue_slots.contains(name);
}

std::vector<std::string> Mixer::cue_names() const {
    const std::scoped_lock lock(impl_->load_mutex);
    std::vector<std::string> out;
    for (const auto& [name, slot] : impl_->cue_slots) out.push_back(name);
    return out;
}

Result<void> Mixer::configure(const MixerDesc& desc) {
    Impl& m = *impl_;
    auto data = compile_mix(desc, m);
    if (!data) return std::unexpected(data.error());
    m.mix.store(data->get(), std::memory_order_seq_cst);
    if (m.mix_data) m.old_mix.push_back({std::move(m.mix_data), m.epoch.load(std::memory_order_seq_cst)});
    m.mix_data = std::move(*data);
    if (!m.snapshot_name.empty()) { // same name, maybe another index
        const std::string name = std::exchange(m.snapshot_name, {});
        (void)set_snapshot(name);
    }
    return {};
}

// ---- sounds -----------------------------------------------------------------------------------------

Result<CueInstanceId> Mixer::play(std::string_view name, const CuePlayParams& p) {
    Impl& m = *impl_;
    u32 slot = 0;
    {
        const std::scoped_lock lock(m.load_mutex);
        const auto it = m.cue_slots.find(name);
        if (it == m.cue_slots.end()) return make_error(ErrorCode::NotFound, "Unknown SoundCue.", std::string(name));
        slot = it->second;
    }
    const f32 sum = p.position.x + p.position.y + p.position.z;
    if (!std::isfinite(sum) || !std::isfinite(p.volume) || p.volume < 0.0f || !(p.pitch > 0.01f && p.pitch < 100.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Cue position / volume / pitch out of range.", std::string(name));
    }
    const CompiledCue& cue = *m.cues[slot];
    MixCommand c;
    c.type = MixCommand::Type::Play;
    c.index = slot;
    c.id = m.next_id++;
    if (m.next_id == 0) m.next_id = 1;
    c.seed = p.seed != 0 ? p.seed : m.next_seed++;
    c.frames = p.delay_frames;
    c.v0 = p.position;
    c.a = p.volume;
    c.b = p.pitch;
    for (const auto& [key, value] : p.params) {
        const auto it = std::ranges::find(cue.params, key, &CompiledCue::Param::name);
        if (it == cue.params.end() || !std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument, "Unknown or non-finite cue parameter.", std::string(name) + "." + key);
        }
        const usize k = static_cast<usize>(it - cue.params.begin());
        c.params[k] = value;
        c.param_mask |= 1u << k;
    }
    if (p.switches.size() > kSwitchSlots) return make_error(ErrorCode::InvalidArgument, "At most 4 switches per sound.", std::string(name));
    for (const auto& [key, value] : p.switches) c.switches[c.switch_count++] = {cue_hash(key), cue_hash(value)};
    if (!m.post(c)) return make_error(ErrorCode::OutOfMemory, "Mixer command ring is full.");
    m.live[c.id] = {p.position, &cue, slot, cue.spatial};
    return c.id;
}

Result<CueInstanceId> Mixer::play_clip(std::string_view clip, CuePlayParams p) {
    if (clip.starts_with("cue:")) clip.remove_prefix(4);
    const usize q = clip.find('?');
    const std::string_view name = clip.substr(0, q);
    std::string_view rest = q == std::string_view::npos ? std::string_view{} : clip.substr(q + 1);
    while (!rest.empty()) {
        const usize amp = rest.find('&');
        const std::string_view pair = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        const usize eq = pair.find('=');
        if (eq == std::string_view::npos || eq == 0) return make_error(ErrorCode::ParseError, "Expected cue:<name>?key=value&..", std::string(clip));
        const std::string key(pair.substr(0, eq));
        const std::string_view text = pair.substr(eq + 1);
        f32 number = 0.0f;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), number);
        const bool numeric = ec == std::errc{} && end == text.data() + text.size();
        if (!numeric) p.switches.emplace_back(key, std::string(text));
        else if (key == "volume") p.volume *= number;
        else if (key == "pitch") p.pitch *= number;
        else if (key == "seed") p.seed = static_cast<u64>((std::max)(number, 0.0f));
        else p.params.emplace_back(key, number);
    }
    return play(name, p);
}

void Mixer::stop(CueInstanceId id) {
    MixCommand c;
    c.type = MixCommand::Type::Stop;
    c.id = id;
    if (id != 0) (void)impl_->post(c);
}

void Mixer::set_position(CueInstanceId id, const Vec3& p) {
    const auto it = impl_->live.find(id);
    if (it == impl_->live.end() || !std::isfinite(p.x + p.y + p.z) || it->second.position == p) return;
    it->second.position = p;
    MixCommand c;
    c.type = MixCommand::Type::Position;
    c.id = id;
    c.v0 = p;
    (void)impl_->post(c);
}

void Mixer::set_volume(CueInstanceId id, f32 volume) {
    if (!std::isfinite(volume) || volume < 0.0f) return;
    MixCommand c;
    c.type = MixCommand::Type::Volume;
    c.id = id;
    c.a = volume;
    (void)impl_->post(c);
}

void Mixer::set_param(CueInstanceId id, std::string_view name, f32 value) {
    const auto it = impl_->live.find(id);
    if (it == impl_->live.end() || !std::isfinite(value)) return;
    const auto& params = impl_->cues[it->second.slot]->params;
    const auto p = std::ranges::find(params, name, &CompiledCue::Param::name);
    if (p == params.end()) return;
    MixCommand c;
    c.type = MixCommand::Type::Param;
    c.id = id;
    c.index = static_cast<u32>(p - params.begin());
    c.a = value;
    (void)impl_->post(c);
}

bool Mixer::playing(CueInstanceId id) const { return impl_->live.contains(id); }

void Mixer::probes(std::vector<Probe>& out) const {
    for (const auto& [id, l] : impl_->live) {
        if (l.spatial) out.push_back({id, l.position});
    }
}

void Mixer::set_occlusion(CueInstanceId id, const CueSpatial& s) {
    MixCommand c;
    c.type = MixCommand::Type::Occlusion;
    c.id = id;
    c.a = s.gain;
    c.b = s.lowpass_hz;
    c.v0 = s.apparent_position;
    c.flag = s.moved;
    (void)impl_->post(c);
}

void Mixer::push_occlusion(CueInstanceId id, const CueSpatial& spatial) {
    (void)impl_->occlusion.push({id, spatial}); // full: the next query replaces it
}

// ---- mix --------------------------------------------------------------------------------------------

void Mixer::set_rtpc(std::string_view name, f32 value) {
    if (!std::isfinite(value) || name.empty()) return;
    MixCommand c;
    c.type = MixCommand::Type::Rtpc;
    {
        const std::scoped_lock lock(impl_->load_mutex);
        const i32 slot = impl_->rtpc_slot(name);
        if (slot < 0) return;
        c.index = static_cast<u32>(slot);
    }
    c.flag = !std::exchange(impl_->rtpc_seen[c.index], true); // the first value snaps
    c.a = value;
    (void)impl_->post(c);
}

void Mixer::set_state(std::string_view name, std::string_view value) {
    Impl& m = *impl_;
    const u32 h = cue_hash(name);
    if (h == 0) return;
    // The slot follows from the name: the render thread keeps kMaxStates of them.
    static_assert(kMaxStates == 16);
    MixCommand c;
    c.type = MixCommand::Type::State;
    const std::scoped_lock lock(m.load_mutex);
    const auto [it, fresh] = m.state_slots.try_emplace(h, static_cast<u32>(m.state_slots.size()));
    if (it->second >= kMaxStates) return;
    c.index = it->second;
    c.switches[0] = {h, cue_hash(value)};
    (void)m.post(c);
}

Result<void> Mixer::set_snapshot(std::string_view name, f32 fade_s) {
    Impl& m = *impl_;
    if (name == m.snapshot_name) return {};
    const auto& names = m.mix_data->snapshot_names;
    const auto it = std::ranges::find(names, name);
    if (it == names.end()) return make_error(ErrorCode::NotFound, "Unknown mix snapshot.", std::string(name));
    MixCommand c;
    c.type = MixCommand::Type::Snapshot;
    c.index = static_cast<u32>(it - names.begin());
    c.a = fade_s >= 0.0f ? fade_s : m.mix_data->snapshot_fade_s[c.index];
    if (!m.post(c)) return make_error(ErrorCode::OutOfMemory, "Mixer command ring is full.");
    m.snapshot_name = std::string(name);
    return {};
}

void Mixer::set_bus_volume(Bus bus, f32 linear) {
    if (!std::isfinite(linear)) return;
    MixCommand c;
    c.type = MixCommand::Type::BusVolume;
    c.index = static_cast<u32>(bus);
    c.a = std::clamp(linear, 0.0f, 4.0f);
    (void)impl_->post(c);
}

void Mixer::set_listener(const Vec3& position, const Vec3& forward, const Vec3& up, bool binaural) {
    const f32 lf = glm::length(forward), lu = glm::length(up);
    if (!(lf > 1e-6f) || !(lu > 1e-6f) || !std::isfinite(lf + lu + position.x + position.y + position.z)) return;
    const Vec3 f = forward / lf;
    Vec3 u = up - f * glm::dot(up, f);
    const f32 l = glm::length(u);
    if (!(l > 1e-6f)) return;
    MixCommand c;
    c.type = MixCommand::Type::Listener;
    c.v0 = position;
    c.v1 = f;
    c.v2 = u / l;
    c.flag = binaural;
    (void)impl_->post(c);
}

void Mixer::set_binaural_renderer(IBinauralRenderer* renderer) { impl_->binaural.store(renderer, std::memory_order_release); }
void Mixer::set_reverb_renderer(IReverbRenderer* renderer) { impl_->reverb.store(renderer, std::memory_order_release); }

// ---- music ------------------------------------------------------------------------------------------

Result<void> Mixer::load_music(const MusicDesc& desc) {
    auto data = compile_music(desc, *impl_);
    if (!data) return std::unexpected(data.error());
    auto& entry = impl_->tracks[desc.name];
    if (entry) impl_->old_tracks.push_back(std::move(entry)); // a running track plays on
    entry = std::move(*data);
    return {};
}

Result<void> Mixer::play_music(std::string_view name, f32 fade_ms) {
    Impl& m = *impl_;
    const auto it = m.tracks.find(name);
    if (it == m.tracks.end()) return make_error(ErrorCode::NotFound, "Unknown music track.", std::string(name));
    MixCommand c;
    c.type = MixCommand::Type::MusicPlay;
    c.music = it->second.get();
    c.frames = static_cast<u32>(std::clamp(fade_ms, 0.0f, 60000.0f) * 0.001f * static_cast<f32>(m.rate));
    c.music->users.fetch_add(1, std::memory_order_relaxed); // released by the render thread
    if (!m.post(c)) {
        c.music->users.fetch_sub(1, std::memory_order_relaxed);
        return make_error(ErrorCode::OutOfMemory, "Mixer command ring is full.");
    }
    m.track = it->second;
    return {};
}

Result<void> Mixer::music_goto(std::string_view segment) {
    Impl& m = *impl_;
    if (!m.track) return make_error(ErrorCode::NotFound, "No music is playing.");
    const auto it = std::ranges::find(m.track->segments, segment, &MusicData::Segment::name);
    if (it == m.track->segments.end()) return make_error(ErrorCode::NotFound, "Unknown music segment.", std::string(segment));
    MixCommand c;
    c.type = MixCommand::Type::MusicGoto;
    c.index = static_cast<u32>(it - m.track->segments.begin());
    if (!m.post(c)) return make_error(ErrorCode::OutOfMemory, "Mixer command ring is full.");
    return {};
}

void Mixer::stop_music(f32 fade_ms) {
    MixCommand c;
    c.type = MixCommand::Type::MusicStop;
    c.frames = static_cast<u32>(std::clamp(fade_ms, 2.0f, 60000.0f) * 0.001f * static_cast<f32>(impl_->rate));
    (void)impl_->post(c);
    impl_->track.reset();
}

// ---- upkeep -----------------------------------------------------------------------------------------

void Mixer::update() {
    u32 id = 0;
    while (impl_->ended.pop(id)) impl_->live.erase(id);
    impl_->collect();
}

u32 Mixer::sample_rate() const noexcept { return impl_->rate; }

MixerStats Mixer::stats() const {
    Impl& m = *impl_;
    MixerStats s;
    s.active_instances = m.stats.instances.load(std::memory_order_relaxed);
    s.active_voices = m.stats.voices.load(std::memory_order_relaxed);
    s.virtual_voices = m.stats.virtual_voices.load(std::memory_order_relaxed);
    s.plays = m.stats.plays.load(std::memory_order_relaxed);
    s.stolen = m.stats.stolen.load(std::memory_order_relaxed);
    s.rejected = m.stats.rejected.load(std::memory_order_relaxed);
    s.cooldown_drops = m.stats.cooldown.load(std::memory_order_relaxed);
    s.ring_drops = m.ring_drops;
    s.retired = static_cast<u32>(m.old_cues.size() + m.old_mix.size() + m.old_tracks.size());
    s.limiter_gain_db = dsp::gain_to_db(m.stats.limiter_min.exchange(1.0f, std::memory_order_relaxed));
    for (usize b = 0; b < kBusCount; ++b) {
        s.duck_db[b] = m.stats.duck_db[b].load(std::memory_order_relaxed);
        s.bus_db[b] = m.stats.bus_db[b].load(std::memory_order_relaxed);
    }
    const u32 where = m.stats.music_pos.load(std::memory_order_relaxed);
    if (m.track && where != 0xFFFFFFFFu && (where >> 16) < m.track->segments.size()) {
        s.music_segment = m.track->segments[where >> 16].name;
        s.music_bar = where & 0xFFFFu;
    }
    s.snapshot = m.snapshot_name;
    return s;
}

Result<PcmSnapshot> render_cue(Mixer& mixer, std::string_view cue, const CuePlayParams& params, f32 seconds, u32 count,
                               f32 spacing_s) {
    if (!(seconds > 0.0f && seconds <= 120.0f) || count == 0 || count > 256 || !(spacing_s >= 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "render_cue: 0 < seconds <= 120, 1-256 plays.");
    }
    PcmSnapshot out{.sample_rate = mixer.sample_rate(), .channels = 2, .samples = {}};
    const u32 frames = static_cast<u32>(seconds * static_cast<f32>(out.sample_rate));
    const u32 spacing = (std::max)(1u, static_cast<u32>(spacing_s * static_cast<f32>(out.sample_rate)));
    out.samples.resize(static_cast<usize>(frames) * 2);
    u32 at = 0;
    for (u32 k = 0; at < frames; ++k) {
        if (k < count) {
            CuePlayParams p = params;
            if (p.seed != 0) p.seed += k;
            if (auto id = mixer.play(cue, p); !id) return std::unexpected(id.error());
        }
        const u32 n = k + 1 < count ? (std::min)(spacing, frames - at) : frames - at;
        mixer.render(out.samples.data() + static_cast<usize>(at) * 2, n);
        mixer.update();
        at += n;
    }
    return out;
}

} // namespace yr::audio
