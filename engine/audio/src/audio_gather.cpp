// Item 175: calling-thread half of the pipeline. One ECS pass per update() builds a FrameInput:
// listener, per-source transforms + engine drive values (procedural clips), reverb zones,
// ambience, static box geometry for acoustics, and one-time registrations of new entities.
// Nothing here touches voices or miniaudio, so the async audio thread can own them.
#include "audio_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/ecs/weather.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>

namespace yr::audio {

namespace {

constexpr u32 kOcclusionRaysPerFrame = 8; // async: physics query budget on the calling thread
constexpr f32 kOcclusionPeriod = 0.1f;
constexpr u32 kGeometryCheckFrames = 30;
constexpr f32 kDoorClosedRad = 0.05f;

/// Engine parameters every procedural preset may read (first component of each kind).
struct EnvDrive {
    bool wind = false;
    f32 wind_strength = 1.0f, gust = 0.5f;
    /// ECR-A03: every visible WaterSurface; proc:waves picks the one at / nearest to its source.
    struct Water {
        u64 entity = 0;
        f32 x = 0.0f, z = 0.0f; // entity world XZ (disc center)
        f32 radius = 0.0f;
        std::array<f32, 4> bounds{};
        bool bounded = false;
        f32 wind = 0.0f, height = 0.0f, length = 0.0f, caps = 0.0f;
    };
    std::vector<Water> waters;
    bool wet = false;
    f32 rain = 0.0f, wetness = 0.0f, puddles = 0.0f;
};

EnvDrive read_env(flecs::world& w) {
    EnvDrive d;
    // Item 181: the weather drives the procedural rain / wind / waves on copies of the components,
    // exactly as the renderer sees them (no Weather or a settled clear sky = the authored values).
    const std::optional<ecs::WeatherMix> weather = ecs::active_weather(w);
    std::optional<ecs::WindSettings> wind;
    w.each<ecs::WindSettings>([&](flecs::entity, const ecs::WindSettings& ws) {
        if (!wind) wind = ws;
    });
    if (weather && (weather->wind > 0.0f || weather->rain > 0.0f)) {
        ecs::WindSettings ws = wind.value_or(ecs::WindSettings{.enabled = false});
        ecs::apply_weather(ws, *weather);
        wind = ws;
    }
    if (wind) {
        d.wind = true;
        d.wind_strength = wind->enabled ? wind->strength : 0.0f;
        d.gust = wind->gust_strength;
    }
    w.each<ecs::WaterSurface>([&](flecs::entity e, const ecs::WaterSurface& s) {
        if (!s.visible) return;
        EnvDrive::Water wd;
        wd.entity = e.id();
        const Mat4 m = ecs::world_matrix(e);
        wd.x = m[3][0];
        wd.z = m[3][2];
        wd.radius = s.radius_m;
        wd.bounds = s.bounds_xz;
        wd.bounded = s.radius_m > 0.0f || (s.bounds_xz[2] > s.bounds_xz[0] && s.bounds_xz[3] > s.bounds_xz[1]);
        wd.wind = weather ? ecs::weather_water(s, *weather).wind_speed_mps : s.wind_speed_mps;
        wd.height = s.wave_height_m;
        wd.length = s.wave_length_m;
        wd.caps = s.whitecaps_from_wind ? 1.0f : 0.0f;
        d.waters.push_back(wd);
    });
    std::optional<ecs::SurfaceWetness> wet;
    w.each<ecs::SurfaceWetness>([&](flecs::entity, const ecs::SurfaceWetness& s) {
        if (!wet && s.enabled) wet = s;
    });
    if (weather && (weather->wetness > 0.0f || weather->rain > 0.0f)) {
        ecs::SurfaceWetness s = wet.value_or(ecs::SurfaceWetness{.wetness = 0.0f, .puddle_coverage = 0.0f});
        ecs::apply_weather(s, *weather);
        wet = s;
    }
    if (wet) {
        d.wet = true;
        d.rain = wet->rain_intensity;
        d.wetness = wet->wetness;
        d.puddles = wet->puddle_coverage;
    }
    return d;
}

/// Preset kinds = 1 + index in procedural_presets() (order checked by test_audio_procedural.cpp).
enum : u8 { kWind = 1, kLeaves, kWaves, kRain, kWaterfall, kFootsteps };

/// 1 + preset index for "proc:" clips, else 0.
u8 proc_kind(std::string_view clip) {
    if (!clip.starts_with("proc:")) return 0;
    const usize q = clip.find('?');
    const std::string_view name = clip.substr(5, q == std::string_view::npos ? std::string_view::npos : q - 5);
    const auto& presets = procedural_presets();
    for (usize i = 0; i < presets.size(); ++i) {
        if (presets[i].name == name) return static_cast<u8>(i + 1);
    }
    return 0;
}

void set_slot(std::array<f32, kProceduralSlots>& drive, u32& mask, u32 slot, f32 v) {
    if (std::isfinite(v)) {
        drive[slot] = v;
        mask |= 1u << slot;
    }
}

/// ECR-A03: the water body a proc:waves source at `e` hears: its own WaterSurface, else the nearest
/// bounded body (lake / pool) whose edge is within kLakeReachM, else the first unbounded one (ocean),
/// else the nearest bounded body. Before this every source took the first visible body in entity
/// order (a crater lake could drive the sea shore).
const EnvDrive::Water* water_for(const EnvDrive& env, flecs::entity e) {
    constexpr f32 kLakeReachM = 30.0f;
    if (env.waters.empty()) return nullptr;
    const u64 id = e.is_valid() ? e.id() : 0u;
    for (const auto& wd : env.waters) {
        if (wd.entity == id) return &wd;
    }
    const ecs::Transform* tp = e.is_valid() ? e.try_get<ecs::Transform>() : nullptr;
    if (tp == nullptr) return &env.waters.front();
    const f32 px = tp->position[0], pz = tp->position[2];
    const auto edge_distance = [&](const EnvDrive::Water& wd) {
        f32 dist = 0.0f;
        if (wd.radius > 0.0f) dist = (std::max)(dist, std::hypot(px - wd.x, pz - wd.z) - wd.radius);
        if (wd.bounds[2] > wd.bounds[0] && wd.bounds[3] > wd.bounds[1]) {
            const f32 dx = (std::max)({wd.bounds[0] - px, 0.0f, px - wd.bounds[2]});
            const f32 dz = (std::max)({wd.bounds[1] - pz, 0.0f, pz - wd.bounds[3]});
            dist = (std::max)(dist, std::hypot(dx, dz));
        }
        return dist;
    };
    const EnvDrive::Water* lake = nullptr;
    f32 best = 0.0f;
    for (const auto& wd : env.waters) {
        if (!wd.bounded) continue;
        const f32 dist = edge_distance(wd);
        if (lake == nullptr || dist < best) {
            lake = &wd;
            best = dist;
        }
    }
    if (lake != nullptr && best <= kLakeReachM) return lake;
    for (const auto& wd : env.waters) {
        if (!wd.bounded) return &wd;
    }
    return lake;
}

/// Fills the drive slots of a procedural clip from the engine state (see procedural_presets.cpp).
void fill_drive(u8 kind, const EnvDrive& env, flecs::entity e, std::array<f32, kProceduralSlots>& drive, u32& mask) {
    switch (kind) {
    case kWind:
    case kLeaves:
        if (env.wind) {
            set_slot(drive, mask, 0, env.wind_strength);
            if (kind == kWind) set_slot(drive, mask, 1, env.gust);
        }
        break;
    case kWaves:
        if (const EnvDrive::Water* wd = water_for(env, e)) {
            set_slot(drive, mask, 0, wd->wind);
            set_slot(drive, mask, 1, wd->height);
            set_slot(drive, mask, 2, wd->length);
            set_slot(drive, mask, 3, wd->caps);
        }
        break;
    case kRain:
        if (env.wet) {
            set_slot(drive, mask, 0, env.rain);
            set_slot(drive, mask, 1, env.wetness);
            set_slot(drive, mask, 2, env.puddles);
        }
        break;
    case kWaterfall:
        if (const ecs::Waterfall* wfp = e.is_valid() ? e.try_get<ecs::Waterfall>() : nullptr) {
            const ecs::Waterfall& wf = *wfp;
            if (!wf.enabled) {
                set_slot(drive, mask, 2, 0.0f); // disabled sheet: silent
                break;
            }
            set_slot(drive, mask, 0, wf.lip_speed_mps);
            if (wf.path.size() >= 2) {
                const auto* tr = e.try_get<ecs::Transform>();
                const f32 sy = tr != nullptr ? std::abs(tr->scale[1]) : 1.0f;
                set_slot(drive, mask, 1, (std::max)(0.0f, (wf.path.front()[1] - wf.path.back()[1]) * sy));
            }
            set_slot(drive, mask, 2, wf.width_m);
        }
        break;
    case kFootsteps:
        if (env.wet) set_slot(drive, mask, 1, env.wetness);
        break;
    default:
        break;
    }
}

u64 hash_mix(u64 h, f32 v) {
    u32 bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    std::memcpy(&bits, &v, sizeof(bits));
    return (h ^ bits) * 0x100000001B3ull;
}

/// Static box geometry of the acoustics; returns its hash.
u64 gather_boxes(flecs::world& w, std::vector<AcousticBox>& boxes) {
    u64 h = 0xCBF29CE484222325ull;
    w.each<ecs::Collider>([&](flecs::entity e, const ecs::Collider& c) {
        const ecs::Transform* t = e.try_get<ecs::Transform>();
        if (t == nullptr || c.shape != "box" || c.is_trigger) return;
        // Item 194: a dynamic hinge door counts as a wall only while closed (|angle| < ~3 deg); open
        // doors drop out so the opening is clear. Closed doors sleep, so the hash stays stable.
        const ecs::Interactable* door = e.try_get<ecs::Interactable>();
        if (door != nullptr && (!door->enabled || door->kind != "door")) door = nullptr;
        if (door != nullptr && !(std::abs(door->value) < kDoorClosedRad)) return;
        if (const auto* rb = e.try_get<ecs::RigidBody>();
            door == nullptr && rb != nullptr && rb->motion_type == "dynamic") {
            return;
        }
        const Mat4 m = ecs::world_matrix(e, *t);
        Vec3 axes[3] = {Vec3(m[0]), Vec3(m[1]), Vec3(m[2])};
        AcousticBox b;
        b.center = Vec3(m[3]);
        b.absorption = std::isfinite(c.acoustic_absorption) ? std::clamp(c.acoustic_absorption, 0.0f, 1.0f) : 0.1f;
        b.transmission_db = std::isfinite(c.acoustic_transmission_db) ? (std::min)(c.acoustic_transmission_db, 0.0f) : -30.0f;
        if (door != nullptr && std::isfinite(door->closed_transmission_db)) {
            b.transmission_db = (std::min)(door->closed_transmission_db, 0.0f);
        }
        Vec3 scale(glm::length(axes[0]), glm::length(axes[1]), glm::length(axes[2]));
        if (!(scale.x > 1e-6f && scale.y > 1e-6f && scale.z > 1e-6f) || !finite_v(b.center)) return;
        b.rotation = glm::quat_cast(Mat3(axes[0] / scale.x, axes[1] / scale.y, axes[2] / scale.z));
        b.half_extents = Vec3(c.half_extents[0], c.half_extents[1], c.half_extents[2]) * scale;
        for (const f32 v : {b.center.x, b.center.y, b.center.z, b.half_extents.x, b.half_extents.y,
                            b.half_extents.z, b.rotation.x, b.rotation.y, b.rotation.z, b.rotation.w,
                            b.absorption, b.transmission_db}) {
            h = hash_mix(h, v);
        }
        boxes.push_back(b);
    });
    return h;
}

} // namespace

VoiceHandle AudioEngine::Impl::new_lazy_handle() {
    const u32 id = game.next_lazy++ & ~kLazyBit;
    if (game.next_lazy >= kLazyBit) game.next_lazy = 1;
    return VoiceHandle{kLazyBit | id, 1};
}

void AudioEngine::Impl::gather(ecs::World& world, f32 dt, bool full, FrameInput& out) {
    flecs::world& w = world.raw();
    const u64 frame = ++game.frame;
    out.dt += dt; // a coalesced frame carries the summed time
    out.full = out.full || full;
    const bool lazy = async_running();

    // Listener (first active wins) and the effective options.
    AudioOptions opt = options;
    bool listener_found = false;
    // Single-component each<T> + try_get: no per-call query construction (~µs each).
    w.each<ecs::AudioListener>([&](flecs::entity le, const ecs::AudioListener& l) {
        const ecs::Transform* tp = le.try_get<ecs::Transform>();
        if (!l.active || listener_found || tp == nullptr) return;
        const ecs::Transform& t = *tp;
        listener_found = true;
        const Quat q(glm::radians(Vec3(t.rotation_euler_deg[0], t.rotation_euler_deg[1], t.rotation_euler_deg[2])));
        ListenerState s;
        s.position = Vec3(t.position[0], t.position[1], t.position[2]);
        s.forward = q * Vec3(0, 0, -1);
        s.up = q * Vec3(0, 1, 0);
        if (finite_v(s.position) && finite_v(s.forward) && finite_v(s.up)) {
            out.listener = s;
            out.listener_found = true;
        }
        out.listener_volume = std::isfinite(l.master_volume) ? (std::max)(l.master_volume, 0.0f) : 1.0f;
        opt.async_pipeline = opt.async_pipeline || l.async_pipeline;
        opt.acoustics = opt.acoustics || l.acoustics;
        opt.binaural = opt.binaural || l.binaural;
        opt.mixer = opt.mixer || l.mixer || l.steam_audio || !l.steam_reverb.empty();
        opt.steam_hrtf = opt.steam_hrtf || l.steam_audio;
        if (!l.steam_reverb.empty()) opt.steam_reverb = l.steam_reverb;
        if (l.acoustics) opt.acoustic_rays = l.acoustic_rays;
    });
    if (!listener_found) out.listener_volume = 1.0f;
    opt.acoustic_rays = std::clamp(opt.acoustic_rays, 4u, 64u);
    out.options = opt;
    if (opt.mixer && !mixer && !game.mixer_failed) {
        if (auto r = enable_mixer(desc.mixer); !r) {
            game.mixer_failed = true;
            log_error("Audio bus mixer: " + r.error().message);
        }
    }
    update_steam(out);
    const Vec3 lp = out.listener_found ? out.listener.position : listener.position;

    const EnvDrive env = full ? read_env(w) : EnvDrive{};

    // Sources: register once, then position / drive / occlusion samples every frame.
    u32 occlusion_budget = lazy ? kOcclusionRaysPerFrame : 0u;
    w.each<ecs::AudioSource>([&](flecs::entity e, const ecs::AudioSource& src) {
        const ecs::Transform* tp = e.try_get<ecs::Transform>();
        if (tp == nullptr) return;
        const Vec3 pos(tp->position[0], tp->position[1], tp->position[2]);
        auto [it, fresh] = game.sources.try_emplace(e.id());
        GameSide::SourceMirror& mir = it->second;
        if (gather_cue(e.id(), src, pos, mir, fresh)) {
            mir.frame = frame;
            return;
        }
        if (fresh) {
            SourceConfig cfg;
            cfg.entity = e.id();
            cfg.clip = src.clip;
            const bool file = !src.clip.empty() && !src.clip.starts_with("tone:") && !src.clip.starts_with("proc:");
            if (file) cfg.path = resolve(src.clip); // resolver runs on the calling thread only
            cfg.play_on_start = src.play_on_start;
            VoiceDesc& d = cfg.desc;
            d.position = pos;
            d.volume = src.volume;
            d.pitch = src.pitch;
            d.looping = src.looping;
            d.spatial = src.spatial;
            d.attenuation = parse_attenuation(src.attenuation);
            d.min_distance = src.min_distance;
            d.max_distance = src.max_distance;
            d.rolloff = src.rolloff;
            d.doppler_factor = src.doppler_factor;
            d.occlusion_enabled = src.occlusion_enabled;
            d.occlusion_lpf_min_hz = src.occlusion_lpf_min_hz;
            d.occlusion_gain_db = src.occlusion_gain_db;
            if (!src.bus.empty()) d.bus = parse_bus(src.bus).value_or(Bus::Sfx);
            mir.occlusion_enabled = src.occlusion_enabled;
            mir.proc_kind = proc_kind(src.clip);
            if (mir.proc_kind != 0) {
                if (auto spec = parse_procedural_clip(src.clip); spec && spec->preset == "footsteps") {
                    mir.stride = spec->values[3];
                }
            }
            out.source_configs.push_back(std::move(cfg));
        }
        SourceInput s;
        s.entity = e.id();
        s.position = pos;
        mir.frame = frame;
        if (mir.proc_kind != 0) {
            fill_drive(mir.proc_kind, env, e, s.drive, s.drive_mask);
            if (mir.proc_kind == kFootsteps) {
                f32 speed = 0.0f;
                bool grounded = true;
                if (const auto* cs = e.try_get<ecs::CharacterState>()) {
                    speed = std::hypot(cs->velocity[0], cs->velocity[2]);
                    grounded = cs->grounded;
                } else if (mir.has_last && dt > 0.0f) {
                    const Vec3 dv = pos - mir.last_position;
                    speed = std::hypot(dv.x, dv.z) / dt;
                }
                speed = std::isfinite(speed) && speed < 50.0f ? speed : 0.0f; // teleports never step
                set_slot(s.drive, s.drive_mask, 2, speed);
                if (surface_hardness_query) { // ECR-A02: terrain layer under the walker
                    const f32 h = surface_hardness_query(pos);
                    if (h >= 0.0f) set_slot(s.drive, s.drive_mask, 0, (std::min)(h, 1.0f));
                }
                if (grounded && speed > 0.2f) {
                    mir.stride_accum += speed * dt;
                    while (mir.stride_accum >= mir.stride) {
                        mir.stride_accum -= mir.stride;
                        ++mir.steps;
                    }
                }
            }
        }
        s.steps = mir.steps;
        mir.last_position = pos;
        mir.has_last = true;
        // Async: the physics occlusion query stays on this thread (round-robin, bounded per frame).
        if (lazy && mir.occlusion_enabled && occlusion_query && !opt.acoustics) {
            mir.occlusion_timer -= dt;
            if (mir.occlusion_timer <= 0.0f && occlusion_budget > 0) {
                --occlusion_budget;
                const f32 occ = occlusion_query(lp, pos, e.id());
                s.occlusion = std::isfinite(occ) ? std::clamp(occ, 0.0f, 1.0f) : 0.0f;
                mir.occlusion_timer = kOcclusionPeriod;
            }
        }
        out.sources.push_back(s);
    });
    std::erase_if(game.sources, [&](const auto& kv) {
        if (kv.second.frame == frame) return false;
        if (kv.second.cue_id != 0 && mixer) mixer->stop(kv.second.cue_id);
        out.removed_sources.push_back(kv.first);
        return true;
    });

    if (!full) return;

    // Reverb zones (plain copies; non-finite ones are filtered on the apply side).
    w.each<ecs::ReverbZone>([&](flecs::entity ze, const ecs::ReverbZone& z) {
        const ecs::Transform* t = ze.try_get<ecs::Transform>();
        if (t == nullptr) return;
        ZoneInput zi;
        zi.center = Vec3(t->position[0], t->position[1], t->position[2]);
        zi.sphere = z.shape == "sphere";
        zi.half_extents = Vec3(z.half_extents[0], z.half_extents[1], z.half_extents[2]);
        zi.radius = z.radius;
        zi.blend_distance_m = z.blend_distance_m;
        zi.priority = z.priority;
        zi.decay_time_s = z.decay_time_s;
        zi.early_delay_ms = z.early_delay_ms;
        zi.early_gain = z.early_gain;
        zi.lowpass_hz = z.lowpass_hz;
        zi.wet = z.wet;
        out.zones.push_back(zi);
    });

    // Ambient layers / one-shots.
    w.each<ecs::AmbientLayer>([&](flecs::entity e, const ecs::AmbientLayer& layer) {
        auto [it, fresh] = game.layers.try_emplace(e.id(), frame);
        it->second = frame;
        if (fresh) {
            LayerConfig cfg{.entity = e.id(), .clip = layer.clip, .parameter = layer.parameter};
            if (!layer.clip.empty() && !layer.clip.starts_with("tone:") && !layer.clip.starts_with("proc:")) {
                cfg.path = resolve(layer.clip);
            }
            game.layer_proc[e.id()] = proc_kind(layer.clip);
            out.layer_configs.push_back(std::move(cfg));
        }
        LayerInput li{.entity = e.id(), .volume = layer.volume, .range_min = layer.range_min,
                      .range_max = layer.range_max, .fade_width = layer.fade_width, .fade_seconds = layer.fade_seconds};
        fill_drive(game.layer_proc[e.id()], env, e, li.drive, li.drive_mask);
        out.layers.push_back(li);
    });
    std::erase_if(game.layers, [&](const auto& kv) {
        if (kv.second == frame) return false;
        out.removed_layers.push_back(kv.first);
        game.layer_proc.erase(kv.first);
        return true;
    });
    w.each<ecs::AmbientOneShot>([&](flecs::entity e, const ecs::AmbientOneShot& shot) {
        auto [it, fresh] = game.oneshots.try_emplace(e.id(), frame);
        it->second = frame;
        if (fresh) {
            OneShotConfig cfg;
            cfg.entity = e.id();
            const std::string_view name{e.name()};
            cfg.seed_key = name.empty() ? e.id() : std::hash<std::string_view>{}(name);
            cfg.clips = shot.clips;
            for (const auto& c : shot.clips) {
                const bool file = !c.starts_with("tone:") && !c.starts_with("proc:");
                cfg.paths.push_back(file ? resolve(c) : std::filesystem::path{});
            }
            cfg.parameter = shot.parameter;
            out.oneshot_configs.push_back(std::move(cfg));
        }
        out.oneshots.push_back({.entity = e.id(), .interval_min_s = shot.interval_min_s,
                                .interval_max_s = shot.interval_max_s, .radius_min_m = shot.radius_min_m,
                                .radius_max_m = shot.radius_max_m, .volume = shot.volume,
                                .pitch_jitter = shot.pitch_jitter, .range_min = shot.range_min,
                                .range_max = shot.range_max});
    });
    std::erase_if(game.oneshots, [&](const auto& kv) {
        if (kv.second == frame) return false;
        out.removed_oneshots.push_back(kv.first);
        return true;
    });

    // Static box geometry for acoustics: hashed every kGeometryCheckFrames, sent when it changed.
    if ((opt.acoustics || !opt.steam_reverb.empty()) && (game.geometry_check++ % kGeometryCheckFrames) == 0) {
        std::vector<AcousticBox> boxes;
        u64 h = gather_boxes(w, boxes);
        h = hash_mix(h, static_cast<f32>(game.static_meshes_version)); // ECR-A01 meshes / terrain
        if (h != game.geometry_hash) {
            game.geometry_hash = h;
            out.geometry_boxes = std::move(boxes);
            out.geometry_meshes = game.static_meshes;
            out.geometry_changed = true;
        }
    }
}

Result<SteamBake> AudioEngine::bake_reverb(ecs::World& world, const SteamBakeDesc& desc) {
    std::vector<AcousticBox> boxes;
    (void)gather_boxes(world.raw(), boxes);
    const auto& meshes = impl_->game.static_meshes;
    return SteamAudio::bake(boxes, meshes ? *meshes : std::vector<AcousticMesh>{}, desc);
}

} // namespace yr::audio
