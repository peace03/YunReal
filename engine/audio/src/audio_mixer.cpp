// AudioEngine <-> Mixer glue (Phase G3-b). Off by default: without a mixer the device reads the
// miniaudio graph directly, exactly as before. With it, every voice passes a bus node; the node adds
// the cue audio of its bus and applies the bus strip, and the master strip + limiter run last:
//
//   spatial voices  -> bus node (per bus) -> env splitter (dry, reverb, early) -> endpoint -> master
//   2D voices       -> bus node (per bus) ------------------------------------> endpoint -> master
#include "audio_internal.hpp"
#include "mix_dsp.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace yr::audio {

namespace {

constexpr f32 kOcclusionPeriod = 0.1f;
constexpr u32 kQueriesPerUpdate = 8, kPathsPerUpdate = 16;

struct BusNode {
    ma_node_base base{};
    AudioEngine::Impl* engine = nullptr;
    Bus bus = Bus::Sfx;
    bool spatial = false;
};

void bus_process(ma_node* node, const float** in, ma_uint32* in_count, float** out, ma_uint32* out_count) {
    auto& n = *reinterpret_cast<BusNode*>(node);
    const u32 frames = *out_count;
    if (in != nullptr && in[0] != nullptr) std::copy_n(in[0], frames * 2, out[0]);
    else std::fill_n(out[0], frames * 2, 0.0f);
    if (in_count != nullptr) *in_count = frames;
    if (n.engine->block_mixer != nullptr && frames == kMixBlock) n.engine->block_mixer->process_bus(n.bus, n.spatial, out[0]);
}

ma_node_vtable g_bus_vtable = {bus_process, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

} // namespace

struct MixNodes {
    std::array<std::array<std::unique_ptr<BusNode>, 2>, kBusCount> nodes;
    ~MixNodes() {
        for (auto& pair : nodes) {
            for (auto& n : pair) {
                if (n) ma_node_uninit(&n->base, nullptr);
            }
        }
    }
};

void MixNodesDeleter::operator()(MixNodes* n) const { delete n; }

Result<void> AudioEngine::Impl::enable_mixer(const MixerDesc& d) {
    if (mixer) return mixer->configure(d);
    if (!initialized) return make_error(ErrorCode::InvalidArgument, "AudioEngine is not initialized.");
    if (desc.channels != 2) return make_error(ErrorCode::UnsupportedFeature, "The bus mixer needs a stereo output.");
    auto mx = Mixer::create(d, desc.sample_rate);
    if (!mx) return std::unexpected(mx.error());
    (*mx)->set_clip_resolver([this](std::string_view clip) { return resolve(clip); });
    for (const auto& [scheme, loader] : cue_loaders) (*mx)->set_loader(scheme, loader);
    std::unique_ptr<MixNodes, MixNodesDeleter> nodes(new MixNodes{});
    ma_node_graph* graph = ma_engine_get_node_graph(&engine);
    static const ma_uint32 kCh = 2;
    for (u32 b = 1; b < kBusCount; ++b) {
        for (const bool spatial : {false, true}) {
            auto n = std::make_unique<BusNode>();
            n->engine = this;
            n->bus = static_cast<Bus>(b);
            n->spatial = spatial;
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &g_bus_vtable;
            cfg.pInputChannels = &kCh;
            cfg.pOutputChannels = &kCh;
            if (ma_node_init(graph, &cfg, nullptr, &n->base) != MA_SUCCESS) {
                return make_error(ErrorCode::OutOfMemory, "Bus node creation failed.");
            }
            ma_node_attach_output_bus(&n->base, 0, spatial && bus ? env_input() : ma_engine_get_endpoint(&engine), 0);
            nodes->nodes[b][spatial ? 1 : 0] = std::move(n);
        }
    }
    mixer = std::move(*mx);
    mix_nodes = std::move(nodes);
    routing.store(mix_nodes.get(), std::memory_order_release); // voices follow on the applying thread
    live_mixer.store(mixer.get(), std::memory_order_release);  // rendering switches at the next callback
    return {};
}

void AudioEngine::Impl::route_to_bus(Voice& v) {
    MixNodes* n = routing.load(std::memory_order_acquire);
    if (n == nullptr) return;
    const u32 b = v.mix_bus == Bus::Master ? static_cast<u32>(Bus::Sfx) : static_cast<u32>(v.mix_bus);
    ma_node* last = v.hrtf ? hrtf_base(*v.hrtf) : v.has_lpf ? static_cast<ma_node*>(&v.lpf) : static_cast<ma_node*>(&v.sound);
    ma_node_attach_output_bus(last, 0, &n->nodes[b][v.spatial && bus ? 1 : 0]->base, 0);
}

void AudioEngine::Impl::sync_bus_routing() {
    if (routing.load(std::memory_order_acquire) == nullptr) return;
    for (u32 i = 0; i < voices.size(); ++i) {
        Voice& v = *voices[i];
        if (!v.alive) continue;
        if (!voices_routed) route_to_bus(v); // sounds that were playing when the mixer came up
        if (v.dying && finished(v)) {
            release(v);
            free_slots.push_back(i);
        }
    }
    voices_routed = true;
}

void AudioEngine::Impl::render(f32* out, u32 frames) {
    Mixer* mx = live_mixer.load(std::memory_order_acquire);
    // Spatial voices split into a dry and a reverb path. miniaudio caches 480 frames of the split, and a branch
    // attached while playing (early reflections) lags by one read: a longer read pulls the voice twice and a
    // changing length tears that branch. So the graph is always read in whole blocks of 480.
    const usize ch = desc.channels;
    while (frames > 0 && (mx == nullptr || direct_left > 0)) { // leftovers go out before the mixer takes over
        if (direct_left == 0) {
            if (frames >= kGraphBlock) { // the usual device period: no copy
                (void)ma_engine_read_pcm_frames(&engine, out, kGraphBlock, nullptr);
                out += kGraphBlock * ch;
                frames -= kGraphBlock;
                continue;
            }
            (void)ma_engine_read_pcm_frames(&engine, direct_fifo.data(), kGraphBlock, nullptr);
            direct_left = kGraphBlock;
        }
        const u32 n = (std::min)(frames, direct_left);
        std::copy_n(direct_fifo.data() + (kGraphBlock - direct_left) * ch, n * ch, out);
        out += n * ch;
        frames -= n;
        direct_left -= n;
    }
    const dsp::ScopedFlushDenormals ftz;
    while (frames > 0) {
        if (fifo_left == 0) {
            mx->begin_block();
            fifo.fill(0.0f);
            block_mixer = mx;
            (void)ma_engine_read_pcm_frames(&engine, fifo.data(), kMixBlock, nullptr);
            block_mixer = nullptr;
            mx->finish_block(fifo.data());
            fifo_left = kMixBlock;
        }
        const u32 n = (std::min)(frames, fifo_left);
        std::copy_n(fifo.data() + (kMixBlock - fifo_left) * 2, n * 2, out);
        out += n * 2;
        frames -= n;
        fifo_left -= n;
    }
}

// ---- cues (calling thread) ---------------------------------------------------------------------------

Result<void> AudioEngine::Impl::ensure_cue(std::string_view clip) {
    if (!mixer) {
        if (auto r = enable_mixer(desc.mixer); !r) return r; // a cue: clip is the opt-in
    }
    if (clip.starts_with("cue:")) clip.remove_prefix(4);
    const std::string name(clip.substr(0, clip.find('?')));
    if (mixer->has_cue(name)) return {};
    const std::filesystem::path path = resolve(name);
    auto cue = load_cue_file(path);
    if (!cue) return std::unexpected(cue.error());
    cue->name = name;
    if (auto r = mixer->load_cue(*cue); !r) return r;
    cue_files.emplace_back(name, path);
    return {};
}

Result<VoiceHandle> AudioEngine::Impl::play_cue(std::string_view clip, const VoiceDesc& d) {
    if (auto r = ensure_cue(clip); !r) return std::unexpected(r.error());
    auto id = mixer->play_clip(clip, {.position = d.position, .volume = d.volume, .pitch = d.pitch});
    if (!id) return std::unexpected(id.error());
    return VoiceHandle{kCueBit | (*id & kCueIdMask), 1};
}

bool AudioEngine::Impl::set_cue_playing(u64 entity, bool playing) {
    const auto it = game.sources.find(entity);
    if (it == game.sources.end()) {
        game.cue_requests[entity] = playing; // not gathered yet
        return false;
    }
    GameSide::SourceMirror& mir = it->second;
    if (mir.cue_clip.empty()) return false;
    if (!mixer) return true;
    if (!playing) {
        mixer->stop(mir.cue_id);
        mir.cue_id = 0;
        return true;
    }
    if (mir.cue_id != 0 && mixer->playing(mir.cue_id)) return true;
    auto id = mixer->play_clip(mir.cue_clip, {.position = mir.last_position, .volume = mir.cue_volume, .pitch = mir.cue_pitch});
    if (!id) log_warn("SoundCue: " + id.error().message);
    mir.cue_id = id ? *id : 0;
    return true;
}

bool AudioEngine::Impl::gather_cue(u64 entity, const ecs::AudioSource& src, const Vec3& pos, GameSide::SourceMirror& mir, bool fresh) {
    if (fresh) {
        if (!src.clip.starts_with("cue:")) return false;
        mir.cue_clip = src.clip;
        mir.cue_volume = src.volume;
        mir.cue_pitch = src.pitch;
        mir.last_position = pos;
        bool play = src.play_on_start;
        if (const auto it = game.cue_requests.find(entity); it != game.cue_requests.end()) play = it->second;
        if (auto r = ensure_cue(src.clip); !r) {
            log_error("SoundCue '" + src.clip + "': " + r.error().message + " " + r.error().detail);
            mir.cue_clip = "cue:"; // reported once, stays silent
            return true;
        }
        if (play) (void)set_cue_playing(entity, true);
        return true;
    }
    if (mir.cue_clip.empty()) return false;
    mir.last_position = pos;
    if (mir.cue_id != 0 && mixer) mixer->set_position(mir.cue_id, pos);
    return true;
}

void AudioEngine::Impl::update_mixer(FrameInput& in) {
    game.cue_requests.clear();
    if (!mixer) return;
    mixer->update();
    const ListenerState& l = in.listener_found ? in.listener : game_listener;
    game_listener = l;
    mixer->set_listener(l.position, l.forward, l.up, in.options.binaural);
    if (steam && !in.options.steam_reverb.empty()) steam->set_listener(l.position, l.forward, l.up);
    in.cue_probes.clear();
    if (!in.full || (!in.options.acoustics && !occlusion_query)) return;
    game.probe_timer += in.dt;
    if (game.probe_timer < kOcclusionPeriod && !in.options.acoustics) return;
    game.probe_timer = 0.0f;
    mixer->probes(in.cue_probes);
    if (in.options.acoustics || in.cue_probes.empty()) return; // the applying thread traces them
    const u32 n = static_cast<u32>(in.cue_probes.size());
    for (u32 k = 0; k < (std::min)(n, kQueriesPerUpdate); ++k) {
        const Mixer::Probe& p = in.cue_probes[game.probe_cursor++ % n];
        f32 occ = occlusion_query(l.position, p.position, 0);
        occ = std::isfinite(occ) ? std::clamp(occ, 0.0f, 1.0f) : 0.0f;
        mixer->set_occlusion(p.id, {.gain = dsp::db_to_gain(-12.0f * occ), .lowpass_hz = 20000.0f * std::pow(0.04f, occ)});
    }
    in.cue_probes.clear();
}

void AudioEngine::Impl::update_steam(FrameInput& in) {
    const AudioOptions& o = in.options;
    const bool reverb = !o.steam_reverb.empty();
    if (!mixer || (!steam && !o.steam_hrtf && !reverb) || game.steam_failed) return;
    const auto fail = [&](const Error& e) {
        game.steam_failed = true; // reported once; the built-in renderers go on
        log_error("Steam Audio: " + e.message + (e.detail.empty() ? "" : " " + e.detail));
    };
    if (!steam) {
        auto s = SteamAudio::create({.sample_rate = desc.sample_rate, .slots = Mixer::kMaxInstances + desc.max_voices, .bilinear = false, .reverb = true, .threads = 1});
        if (!s) return fail(s.error());
        steam = std::move(*s);
        live_steam.store(steam.get(), std::memory_order_release);
        game.geometry_hash = 0; // send the geometry (again)
        game.geometry_check = 0;
    }
    IBinauralRenderer* hrtf = o.steam_hrtf ? steam.get() : nullptr;
    if (steam_hrtf.exchange(hrtf) != hrtf) mixer->set_binaural_renderer(hrtf);
    if (reverb && o.steam_reverb != steam_probe_file) {
        steam_probe_file = o.steam_reverb;
        std::vector<u8> data;
        if (o.steam_reverb != "trace") {
            std::ifstream file(resolve(o.steam_reverb), std::ios::binary);
            data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            if (data.empty()) log_error("Steam Audio: baked reverb '" + o.steam_reverb + "' not found; tracing instead.");
        }
        if (auto r = steam->load_probes(data); !r) return fail(r.error());
    }
    if (steam_reverb_on.exchange(reverb) != reverb) mixer->set_reverb_renderer(reverb ? steam.get() : nullptr);
}

void AudioEngine::Impl::update_cue_paths(const FrameInput& in) {
    Mixer* mx = live_mixer.load(std::memory_order_acquire);
    if (mx == nullptr || in.cue_probes.empty()) return;
    const u32 n = static_cast<u32>(in.cue_probes.size());
    for (u32 k = 0; k < (std::min)(n, kPathsPerUpdate); ++k) {
        const Mixer::Probe& p = in.cue_probes[cue_path_cursor++ % n];
        CueSpatial s;
        if (!geometry.empty()) {
            const SoundPath path = find_sound_path(geometry, listener.position, p.position);
            s = {.gain = std::clamp(path.gain, 0.0f, 1.0f), .lowpass_hz = path.lowpass_hz,
                 .apparent_position = path.apparent_position, .moved = path.diffracted};
        }
        mx->push_occlusion(p.id, s);
    }
}

Result<CueDesc> load_cue_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return make_error(ErrorCode::NotFound, "SoundCue file not found.", path.string());
    const std::string json{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto cue = parse_cue_json(json);
    if (!cue) return make_error(cue.error().code, cue.error().message, path.string() + ": " + cue.error().detail);
    return cue;
}

// ---- public API ---------------------------------------------------------------------------------------

Result<void> AudioEngine::enable_mixer(const MixerDesc& d) { return impl_->enable_mixer(d); }
Result<void> AudioEngine::enable_mixer() { return impl_->mixer ? Result<void>{} : impl_->enable_mixer(impl_->desc.mixer); }
Mixer* AudioEngine::mixer() const noexcept { return impl_->mixer.get(); }
Result<void> AudioEngine::preload_cue(std::string_view clip) { return impl_->ensure_cue(clip); }
const std::vector<std::pair<std::string, std::filesystem::path>>& AudioEngine::loaded_cue_files() const noexcept { return impl_->cue_files; }

void AudioEngine::set_cue_loader(std::string scheme, CuePcmLoader loader) {
    if (impl_->mixer) impl_->mixer->set_loader(scheme, loader);
    impl_->cue_loaders[std::move(scheme)] = std::move(loader);
}

SteamAudioStats AudioEngine::steam_stats() const { return impl_->steam ? impl_->steam->stats() : SteamAudioStats{}; }

BackendStats AudioEngine::backend_stats() const { return impl_->device ? impl_->device->stats() : BackendStats{}; }
const char* AudioEngine::backend_name() const { return impl_->device ? impl_->device->name() : "none"; }

} // namespace yr::audio
