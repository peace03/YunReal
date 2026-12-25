#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/core/profile.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

namespace {

constexpr std::string_view kDefaultIblPreset = "procedural_day";

#ifdef YR_RUNTIME_HAS_PHASE3
/// A missing clip (NotFound) only warns: a bad AudioSource.clip must not abort scene load or the
/// simulation. sync_from_ecs parks the failed voice, so the warning fires once per entity.
[[nodiscard]] Result<void> sync_audio(audio::AudioEngine& audio, ecs::World& world) {
    auto r = audio.sync_from_ecs(world);
    if (!r && r.error().code == ErrorCode::NotFound) {
        log_warn("Audio clip skipped: " + describe(r.error()));
        return {};
    }
    return r;
}

/// A collider/character that cannot be built (missing or non-solid model, dynamic triangle mesh,
/// invalid CharacterController) only warns: PhysicsWorld records the failed entity and skips it
/// until its inputs change, so the warning fires once and the rest of the scene keeps simulating.
void sync_physics(physics::PhysicsWorld& physics, ecs::World& world) {
    if (auto r = physics.sync_from_ecs(world); !r) {
        log_warn("Physics entity skipped: " + describe(r.error()));
    }
}

#ifdef YR_RUNTIME_HAS_SCRIPT
/// Applies ctx.playSound / ctx.setAudioPlaying requests drained after a script update.
void apply_script_audio(audio::AudioEngine& audio,
                        ecs::World& world,
                        const std::vector<script::ScriptAudioRequest>& requests) {
    for (const auto& q : requests) {
        if (q.kind == script::ScriptAudioRequest::Kind::SetPlaying) {
            audio.set_ecs_voice_playing(q.entity_id, q.playing);
            continue;
        }
        if (q.kind == script::ScriptAudioRequest::Kind::SetParameter) {
            audio.set_ambience_parameter(q.clip, q.volume);
            continue;
        }
        audio::VoiceDesc d;
        d.volume = q.volume;
        d.pitch = q.pitch;
        const flecs::entity e(world.raw(), q.entity_id);
        if (e.is_valid() && e.is_alive() && e.has<ecs::Transform>()) {
            const auto& p = e.get<ecs::Transform>().position;
            d.position = Vec3(p[0], p[1], p[2]);
        } else {
            d.spatial = false;
        }
        if (auto r = audio.play_clip(q.clip, d); !r) {
            log_warn("ctx.playSound('" + q.clip + "') failed: " + describe(r.error()));
        }
    }
}
#endif
#endif

/// Preset names pass through; anything ending in `.hdr` resolves against the scene directory.
[[nodiscard]] std::string resolve_environment_source(const std::filesystem::path& scene_dir,
                                                     const std::optional<std::string>& hdri) {
    if (!hdri || hdri->empty()) {
        return std::string(kDefaultIblPreset);
    }
    std::string tail = hdri->size() >= 4 ? hdri->substr(hdri->size() - 4) : std::string{};
    std::ranges::transform(tail, tail.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    if (tail != ".hdr") {
        return *hdri;
    }
    const auto resolved = detail::resolve_scene_asset_path(scene_dir, *hdri);
    return resolved.empty() ? *hdri : detail::path_to_utf8(resolved);
}

[[nodiscard]] Result<render::IblResources> bake_ibl_now(rhi::IRhiDevice& device,
                                                        render::PbrPipeline& pbr,
                                                        std::string_view source) {
    auto cmd = device.create_command_list();
    if (!cmd) {
        return std::unexpected(cmd.error());
    }
    (*cmd)->begin();
    auto baked = pbr.bake_ibl(device, **cmd, source);
    (*cmd)->end();
    if (!baked) {
        return baked; // nothing usable was recorded; the list is dropped unsubmitted
    }
    if (auto r = device.submit(**cmd); !r) {
        log_warn("IBL bake submit failed: " + describe(r.error()));
    }
    device.wait_idle();
    return baked;
}

/// Re-bakes IBL when the scene's `settings.environment_hdri` names a different environment than
/// the last bake. A missing or corrupt `.hdr` never fails the scene: it warns and falls back to
/// the default procedural sky (retried on the next scene activation).
void sync_environment_ibl(rhi::IRhiDevice* device,
                          bool pbr_initialized,
                          render::PbrPipeline& pbr,
                          render::IblResources& ibl,
                          const std::filesystem::path& scene_dir,
                          const std::optional<std::string>& hdri) {
    if (!device || !pbr_initialized) {
        return;
    }
    const std::string desired = resolve_environment_source(scene_dir, hdri);
    if (desired == pbr.ibl_source()) {
        return;
    }
    device->wait_idle(); // in-flight frames still sample the current IBL textures
    auto baked = bake_ibl_now(*device, pbr, desired);
    if (!baked) {
        log_warn("environment_hdri '" + desired + "' unusable, using '" +
                 std::string(kDefaultIblPreset) + "': " + describe(baked.error()));
        if (pbr.ibl_source() == kDefaultIblPreset) {
            return;
        }
        baked = bake_ibl_now(*device, pbr, kDefaultIblPreset);
        if (!baked) {
            log_warn("Default IBL re-bake failed: " + describe(baked.error()));
            return;
        }
    }
    for (rhi::TextureHandle tex : {ibl.brdf_lut, ibl.prefilter_cubemap, ibl.irradiance_cubemap,
                                   ibl.env_cubemap}) {
        if (tex.is_valid()) device->destroy_texture(tex);
    }
    ibl = *baked;
}

[[nodiscard]] bool vec3_changed(const std::array<f32, 3>& a, const std::array<f32, 3>& b) noexcept {
    constexpr f32 kEps = 1e-6f;
    return std::abs(a[0] - b[0]) > kEps || std::abs(a[1] - b[1]) > kEps ||
           std::abs(a[2] - b[2]) > kEps;
}

[[nodiscard]] std::string entity_label(flecs::entity e) {
    if (const char* name = e.name().c_str(); name && name[0] != '\0') {
        return std::string(name);
    }
    if (e.has<ecs::Name>()) {
        const auto& n = e.get<ecs::Name>();
        if (!n.value.empty()) {
            return n.value;
        }
    }
    return "entity_" + std::to_string(static_cast<u64>(e.id()));
}

[[nodiscard]] bool is_user_scene_entity(flecs::entity entity) {
    if (!entity.is_alive() || !entity.is_valid()) {
        return false;
    }
    if (entity.id() == flecs::Wildcard || entity.id() == flecs::Any || entity.id() == flecs::This) {
        return false;
    }
    if (entity.has<EcsComponent>() || entity.has(EcsModule) || entity.has(EcsPrefab) ||
        entity.has<EcsMember>() || entity.has(flecs::Observer) ||
        entity.has(flecs::System) || entity.has(flecs::Pipeline)) {
        return false;
    }
    const char* name_cstr = entity.name().c_str();
    if (!name_cstr || name_cstr[0] == '\0') {
        return false;
    }
    const std::string_view name_sv{name_cstr};
    if (name_sv == "yr" || name_sv == "flecs" || name_sv == "core" || name_sv == "*" ||
        name_sv == "_" || name_sv.starts_with("flecs.") || name_sv.starts_with("yr.") ||
        name_sv.starts_with("$")) {
        return false;
    }
    for (flecs::entity p = entity.parent(); p.is_valid(); p = p.parent()) {
        if (p.has(EcsModule)) {
            return false;
        }
        if (const char* pn = p.name().c_str(); pn && pn[0] != '\0') {
            const std::string_view psv{pn};
            if (psv == "flecs" || psv == "yr" || psv == "core") {
                return false;
            }
        }
    }
    return true;
}

void clear_user_scene_entities(ecs::World& world) {
    std::vector<flecs::entity> to_destroy;
    world.raw().each([&](flecs::entity e) {
        if (is_user_scene_entity(e)) {
            to_destroy.push_back(e);
        }
    });
    for (flecs::entity e : to_destroy) {
        if (e.is_alive()) {
            e.destruct();
        }
    }
}

} // namespace

Result<void> EngineRuntime::Impl::reinit_physics_for_scene(const std::array<f32, 3>& gravity,
                                                           f32 fixed_dt) {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!config.enable_physics) {
        return {};
    }
    release_forensics(); // item 205: shard bodies live in the old physics world
    release_voxels();    // item 213: chunk bodies / cached shapes too (workers stop first)
    if (physics_initialized) {
        physics_world.shutdown();
        physics_initialized = false;
    }
    install_physics_mesh_provider();
    install_physics_heightfield_provider();
    physics::PhysicsWorldDesc desc{};
    desc.worker_threads = 0; // deterministic single-threaded stepping
    desc.max_bodies = (std::max)(config.physics_max_bodies, 1u);
    desc.gravity = Vec3(gravity[0], gravity[1], gravity[2]);
    desc.fixed_dt = fixed_dt;
    if (auto res = physics_world.initialize(desc); !res) {
        return res;
    }
    physics_initialized = true;
    reset_interaction(); // joints / hand body died with the old physics world
    sync_physics(physics_world, world);
#else
    (void)gravity;
    (void)fixed_dt;
#endif
    return {};
}

Result<void> EngineRuntime::Impl::apply_random_seed(u64 seed) {
#ifdef YR_RUNTIME_HAS_SCRIPT
    // Reseed only when the seed changes, so consecutive sim.step calls continue one sequence.
    if (script_engine && applied_seed != seed) {
        if (auto r = script_engine->set_random_seed(seed); !r) {
            return r;
        }
        applied_seed = seed;
    }
#else
    (void)seed;
#endif
    return {};
}

Result<void> EngineRuntime::Impl::resync_after_scene_rebuild() {
    reset_streaming(); // the rebuild destroyed every streamed entity: cells load again
    prev_model_matrices.clear();
    lod_levels.clear();
    sequencer_scene_rebuilt(); // item 239
#ifdef YR_RUNTIME_HAS_PHASE3
    if (physics_initialized) {
        sync_physics(physics_world, world);
    }
    if (audio_initialized) {
        if (auto r = sync_audio(audio_engine, world); !r) {
            return std::unexpected(r.error());
        }
    }
#endif
    return attach_scene_scripts(false);
}

Result<void> EngineRuntime::Impl::attach_scene_scripts(bool reload_modules) {
#ifdef YR_RUNTIME_HAS_SCRIPT
    if (!config.enable_scripts || !script_engine) {
        return {};
    }
    if (reload_modules) {
        loaded_script_modules.clear();
    }

    struct PendingScript {
        flecs::entity entity;
        std::filesystem::path full_path;
        ecs::ScriptComponent authored;
    };
    std::vector<PendingScript> pending;
    world.raw().each([&](flecs::entity e, const ecs::ScriptComponent& sc) {
        if (!sc.enabled || sc.module_path.empty()) {
            return;
        }
        std::filesystem::path mod_path =
            detail::resolve_scene_asset_path(active_scene_dir, sc.module_path);
        if (mod_path.empty()) {
            return;
        }
        pending.push_back(PendingScript{
            .entity = e,
            .full_path = std::move(mod_path),
            .authored = sc,
        });
    });

    for (const auto& item : pending) {
        const bool already_loaded =
            std::find(loaded_script_modules.begin(), loaded_script_modules.end(), item.full_path) !=
            loaded_script_modules.end();
        if (!already_loaded) {
            auto load_res = script_engine->bundle_and_load_module(item.full_path, world);
            if (!load_res) {
                return std::unexpected(load_res.error());
            }
            loaded_script_modules.push_back(item.full_path);
        }
        if (auto attach_res = script_engine->attach_entity_script(
                world, item.entity, item.full_path,
                item.authored.props_json.empty() ? "{}" : item.authored.props_json);
            !attach_res) {
            return std::unexpected(attach_res.error());
        }
        // The engine stores the resolved path; the component keeps the authored one so that
        // scene.save writes the scene-relative reference back.
        item.entity.set<ecs::ScriptComponent>(item.authored);
    }

    // A rebuild re-binds existing gameplay rather than starting it: skip onInit so it does not
    // overwrite the state that was just patched (onUpdate keeps running on the new bindings).
    if (reload_modules && !pending.empty()) {
        if (auto init_res = script_engine->step_on_init(world); !init_res) {
            return std::unexpected(init_res.error());
        }
    }
#endif
    return {};
}

Result<ecs::SceneDocument> EngineRuntime::load_scene_file(const std::filesystem::path& scene_path) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before load_scene_file().");
    }

    // Validate against an isolated staging world first so failed loads preserve the active scene.
    ecs::World staging_world;
    auto validate_res = ecs::load_scene_file(staging_world, scene_path);
    if (!validate_res) {
        return std::unexpected(validate_res.error());
    }
    impl_->supersede_world_stream();

    // Snapshot the active scene so a failure after the world swap (physics init, audio, script
    // attach) can roll back instead of leaving a half-activated new scene behind.
    const std::filesystem::path prev_path = impl_->active_scene_path;
    std::optional<std::string> prev_json;
    if (!prev_path.empty()) {
        if (auto snap = ecs::save_scene_json(impl_->world, impl_->active_settings)) {
            prev_json = std::move(*snap);
        }
    }

    auto load_res = impl_->activate_scene(
        scene_path, [&](ecs::World& w) { return ecs::load_scene_file(w, scene_path); });
    if (!load_res && prev_json) {
        (void)impl_->activate_scene(
            prev_path, [&](ecs::World& w) { return ecs::load_scene_json(w, *prev_json); });
    }
    return load_res;
}

Result<ecs::SceneDocument> EngineRuntime::Impl::activate_scene(
    const std::filesystem::path& scene_path,
    const std::function<Result<ecs::SceneDocument>(ecs::World&)>& load_into) {
    if (!active_scene_path.empty()) {
        scene_mgr.unwatch_file(active_scene_path);
    }

#ifdef YR_RUNTIME_HAS_SCRIPT
    if (script_engine) {
        std::vector<flecs::entity> scripted_entities;
        world.raw().each([&](flecs::entity e, const ecs::ScriptComponent&) {
            scripted_entities.push_back(e);
        });
        for (flecs::entity e : scripted_entities) {
            (void)script_engine->detach_entity_script(world, e);
        }
    }
#endif
    loaded_script_modules.clear();
    reset_sequencer(); // item 239: nothing of a running cutscene reaches the next scene
    reset_streaming(); // joins cell workers before physics / entities are torn down
    clear_user_scene_entities(world);

    auto load_res = load_into(world);
    if (!load_res) {
        return std::unexpected(load_res.error());
    }

    active_scene_path = scene_path;
    // A bare file name has no directory part; its assets sit in the working directory.
    std::error_code cwd_ec;
    active_scene_dir = scene_path.has_parent_path() ? scene_path.parent_path()
                                                    : std::filesystem::current_path(cwd_ec);
    // Models are cached by MeshRenderer key: a key resolving to another file (or a changed one)
    // in this scene must not reuse the old upload, nor may a preload of the last scene land now.
    preload = {};
    evict_stale_models();
    prev_model_matrices.clear();
    lod_levels.clear();
    decal_texture_paths.clear();
    has_prev_view_proj = false;
    warned_dynamic_sky_hdri = false;
    warned_extra_terrains.clear(); // a new scene warns about its own ignored Terrains
    warned_part_materials.clear();
    total_sim_steps = 0;
    sim_time_seconds = 0.0f;
    weather_audio_params = {-1.0f, -1.0f, -1.0f, -1.0f}; // a new scene resends the weather ambience
    lens_rt = {};
    adapt_time_seconds = 0.0f;
    if (load_res->settings) {
        active_settings = *load_res->settings;
    } else {
        active_settings = ecs::SceneSettings{};
        active_settings.fixed_dt = config.fixed_dt;
        active_settings.seed = config.seed;
    }
    YR_PROFILE_ZONE(zone_ibl, "level_ibl");
    sync_environment_ibl(device.get(), pbr_initialized, pbr_pipeline, ibl, active_scene_dir,
                         active_settings.environment_hdri);
    zone_ibl.end();
    YR_PROFILE_ZONE(zone_effects, "level_effects");
#ifdef YR_RUNTIME_HAS_PHASE3
    // A new scene never inherits particles. Build the particle GPU state now when the scene has
    // any emitter (even a disabled one), so lighting it later does not stall a frame on shaders.
    particles_need_reset = true;
    if (world.raw().count<ecs::ParticleEmitter>() > 0) {
        (void)ensure_particles();
    }
    // Same for VfxEffect: pipelines and every recipe of the scene are ready before its first frame.
    // A new scene retries a failed VFX init once (warned again) and never keeps the old effects.
    vfx_recipes.clear();
    vfx_failed = false;
    vfx_effects.release_effects();
    if (world.raw().count<ecs::VfxEffect>() > 0 && ensure_vfx_effects()) {
        world.raw().each([&](const ecs::VfxEffect& fx) {
            if (render::is_effekseer_effect_path(fx.recipe)) return;
            std::string key;
            (void)vfx_recipe_for(fx, key);
        });
    }
    reset_effekseer_for_scene(); // item 214
    // Item 181: a scene with a Weather gets its particle pipelines now (no compile when it rains).
    weather_particles.reset();
    if (world.raw().count<ecs::Weather>() > 0) {
        (void)ensure_weather_particles();
    }
#endif

    zone_effects.end();

    if (config.enable_hot_reload) {
        scene_mgr.watch_file(scene_path);
    }

    YR_PROFILE_ZONE(zone_physics, "level_physics");
    if (auto p_res = reinit_physics_for_scene(active_settings.gravity, active_settings.fixed_dt);
        !p_res) {
        return std::unexpected(p_res.error());
    }
    zone_physics.end();

    YR_PROFILE_SCOPE("level_audio_scripts");
#ifdef YR_RUNTIME_HAS_PHASE3
    if (audio_initialized) {
        if (auto a_res = sync_audio(audio_engine, world); !a_res) {
            return std::unexpected(a_res.error());
        }
    }
#endif

    // Seed before attaching so module top-level code and onInit see the scene's sequence.
    applied_seed.reset();
    if (auto r = apply_random_seed(active_settings.seed); !r) {
        return std::unexpected(r.error());
    }
#ifdef YR_RUNTIME_HAS_SCRIPT
    if (script_engine) {
        script_engine->set_time_scale(1.0f); // a pause never leaks into the next scene
    }
#endif
    if (auto s_res = attach_scene_scripts(); !s_res) {
        return std::unexpected(s_res.error());
    }

    return load_res;
}

Result<std::string> EngineRuntime::patch_scene_atomic(std::string_view patch_json) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before patch_scene_atomic().");
    }
    const Impl::SequencerSuspend suspend(*impl_); // item 239: the patch and its result see gameplay values
    if (auto r = impl_->scene_mgr.patch_scene_atomic(impl_->world, patch_json, &impl_->active_settings); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = impl_->resync_after_scene_rebuild(); !r) {
        return std::unexpected(r.error());
    }
    // A `/settings/environment_hdri` patch re-bakes the IBL; entity patches make this a no-op.
    sync_environment_ibl(impl_->device.get(), impl_->pbr_initialized, impl_->pbr_pipeline,
                         impl_->ibl, impl_->active_scene_dir, impl_->active_settings.environment_hdri);

    return ecs::save_scene_json(impl_->world, impl_->active_settings);
}

Result<ScriptReloadSummary> EngineRuntime::reload_scripts(std::string_view module_path) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before reload_scripts().");
    }

#ifdef YR_RUNTIME_HAS_SCRIPT
    if (!impl_->script_engine) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "Scripting engine is disabled in RuntimeConfig.");
    }

    ScriptReloadSummary summary{};
    const auto collect = [&](const script::ScriptReloadResult& res) {
        summary.reloaded_count += 1;
        summary.total_ms += res.total_ms;
        summary.modules.push_back(res.module_path);
        for (const auto& d : res.diagnostics) {
            if (d.is_error) {
                summary.ok = false;
            }
            summary.diagnostics.push_back(d.file + ":" + std::to_string(d.line) + ": " + d.message);
        }
    };

    if (module_path.empty() || module_path == "all") {
        auto changed = impl_->script_engine->hot_reload_if_changed(impl_->world);
        if (!changed) {
            return std::unexpected(changed.error());
        }
        if (!changed->empty()) {
            for (const auto& r : *changed) {
                collect(r);
            }
        } else {
            for (const auto& tracked : impl_->loaded_script_modules) {
                auto r = impl_->script_engine->bundle_and_load_module(tracked, impl_->world);
                if (!r) {
                    return std::unexpected(r.error());
                }
                collect(*r);
            }
        }
        return summary;
    }

    std::filesystem::path target =
        detail::resolve_scene_asset_path(impl_->active_scene_dir, module_path);
    if (target.empty()) {
        target = detail::path_from_utf8(module_path);
        if (target.is_relative() && !impl_->active_scene_dir.empty()) {
            target = (impl_->active_scene_dir / target).lexically_normal();
        }
    }
    auto res = impl_->script_engine->bundle_and_load_module(target, impl_->world);
    if (!res) {
        return std::unexpected(res.error());
    }
    if (std::find(impl_->loaded_script_modules.begin(), impl_->loaded_script_modules.end(),
                  target) == impl_->loaded_script_modules.end()) {
        impl_->loaded_script_modules.push_back(target);
    }
    collect(*res);
    return summary;
#else
    (void)module_path;
    return make_error(ErrorCode::UnsupportedFeature, "YR_ENABLE_SCRIPT is disabled.");
#endif
}

Result<void> EngineRuntime::poll_hot_reload() {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before poll_hot_reload().");
    }
    if (!impl_->config.enable_hot_reload) {
        return {};
    }

    auto scene_events = impl_->scene_mgr.poll_and_reload(impl_->world);
    if (!scene_events) {
        return std::unexpected(scene_events.error());
    }
    // Only successful reloads recreated the user entities; failed staging left them intact.
    if (std::ranges::any_of(*scene_events, [](const auto& ev) { return ev.succeeded; })) {
        if (auto r = impl_->resync_after_scene_rebuild(); !r) {
            return std::unexpected(r.error());
        }
    }

#ifdef YR_RUNTIME_HAS_SCRIPT
    if (impl_->script_engine) {
        auto reloads = impl_->script_engine->hot_reload_if_changed(impl_->world);
        if (!reloads) {
            return std::unexpected(reloads.error());
        }
    }
#endif
    return {};
}

f32 EngineRuntime::time_scale() const noexcept {
#ifdef YR_RUNTIME_HAS_SCRIPT
    if (impl_ && impl_->script_engine) {
        return impl_->script_engine->time_scale();
    }
#endif
    return 1.0f;
}

Result<void> EngineRuntime::Impl::run_paused_step(f32 unscaled_dt) {
    adapt_time_seconds += unscaled_dt;
    advance_fx(0.0f, unscaled_dt); // Phase I-4: menus and transitions keep moving
    tick_coro(unscaled_dt, 0.0f); // item 221: frame waits advance, game-time waits hold
    sequencer_paused_step(unscaled_dt);
#ifdef YR_RUNTIME_HAS_SCRIPT
    if (script_engine) {
        script_engine->set_unscaled_dt(unscaled_dt);
        if (auto r = script_engine->step_update(world, 0.0f); !r) {
            return std::unexpected(r.error());
        }
        [[maybe_unused]] const auto audio_requests = script_engine->take_audio_requests();
#ifdef YR_RUNTIME_HAS_PHASE3
        if (audio_initialized) {
            apply_script_audio(audio_engine, world, audio_requests);
        }
#endif
    }
#endif
    return {};
}

Result<void> EngineRuntime::step_paused(f32 unscaled_dt) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before step_paused().");
    }
    if (!std::isfinite(unscaled_dt) || unscaled_dt < 0.0f || unscaled_dt > 1.0f) {
        return make_error(ErrorCode::InvalidArgument, "unscaled_dt must be finite and in [0, 1].");
    }
    return impl_->run_paused_step(unscaled_dt);
}

Result<SimStepResult> EngineRuntime::step_simulation(u32 steps, f32 fixed_dt, u64 seed) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before step_simulation().");
    }
    if (!std::isfinite(fixed_dt) || fixed_dt <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "fixed_dt must be a finite positive number.");
    }
    // Runs synchronously on the caller (editor UI / MCP) thread: bound the work per call.
    constexpr u32 kMaxStepsPerCall = 10'000u;
    if (steps > kMaxStepsPerCall) {
        return make_error(ErrorCode::InvalidArgument, "steps must be <= 10000 per call.");
    }

    if (auto r = impl_->apply_random_seed(seed); !r) {
        return std::unexpected(r.error());
    }
    impl_->update_streaming(); // ECR-G09: cells around the camera exist before the physics sync

    struct TransformSnapshot {
        std::string name;
        ecs::Transform transform;
    };
    std::unordered_map<u64, TransformSnapshot> before;
    impl_->world.raw().each([&](flecs::entity e, const ecs::Transform& tr) {
        before.emplace(static_cast<u64>(e.id()),
                       TransformSnapshot{.name = entity_label(e), .transform = tr});
    });

    SimStepResult result{
        .steps = steps,
        .fixed_dt = fixed_dt,
        .seed = seed,
        .physics_state_hash = 0,
        .total_sim_steps = impl_->total_sim_steps,
    };

#ifdef YR_RUNTIME_HAS_PHASE3
    if (impl_->physics_initialized) {
        sync_physics(impl_->physics_world, impl_->world);
    }
    impl_->interaction_begin_call(); // item 194: no-op for scenes without interaction components
#endif
    impl_->physics_step_ms = 0.0;
    impl_->physics_steps_last = 0;

    for (u32 s = 0; s < steps; ++s) {
        // A script may pause mid-call: the remaining steps only tick scripts with real dt.
        const f32 scale = time_scale();
        // Item 205: a scrubbing forensic timeline replays recorded poses; the simulation holds.
        // Item 239: so does a paused cutscene.
        if (scale <= 0.0f || impl_->forensic_scrubbing() || impl_->sequence_holds_sim()) {
            if (auto r = impl_->run_paused_step(fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            continue;
        }
        impl_->adapt_time_seconds += fixed_dt / scale;
#ifdef YR_RUNTIME_HAS_SCRIPT
        if (impl_->script_engine) {
            impl_->script_engine->set_unscaled_dt(fixed_dt / scale);
            if (auto r = impl_->script_engine->step_fixed_update(impl_->world, fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            if (auto r = impl_->script_engine->step_update(impl_->world, fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            [[maybe_unused]] const auto audio_requests =
                impl_->script_engine->take_audio_requests();
#ifdef YR_RUNTIME_HAS_PHASE3
            if (impl_->audio_initialized) {
                apply_script_audio(impl_->audio_engine, impl_->world, audio_requests);
            }
#endif
        }
#endif

#ifdef YR_RUNTIME_HAS_PHASE3
        if (impl_->physics_initialized) {
            sync_physics(impl_->physics_world, impl_->world);
            if (auto r = impl_->interaction_pre_physics(fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            const auto physics_t0 = std::chrono::steady_clock::now();
            if (auto r = impl_->physics_world.step(fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            impl_->physics_step_ms +=
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - physics_t0).count();
            impl_->physics_steps_last += 1;
            if (auto r = impl_->physics_world.sync_to_ecs(impl_->world); !r) {
                return std::unexpected(r.error());
            }
            impl_->interaction_post_physics(fixed_dt);
        }
        if (impl_->config.enable_animation) {
            if (auto r = impl_->animation_system.sync_from_ecs(impl_->world, fixed_dt); !r) {
                return std::unexpected(r.error());
            }
        }
        if (impl_->audio_initialized) {
            if (auto r = impl_->update_audio(fixed_dt); !r) {
                return std::unexpected(r.error());
            }
            if (impl_->config.headless) {
                const u32 frames = (std::max)(1u, static_cast<u32>(48000.0f * fixed_dt));
                (void)impl_->audio_engine.render_pcm(frames);
            }
        }
#endif

        impl_->advance_weather(fixed_dt);
        impl_->advance_lens(fixed_dt); // Phase H-b (no-op while off)
        impl_->advance_fx(fixed_dt, fixed_dt / scale); // Phase I-4 (no-op before the first effect)
        impl_->tick_sequencer(fixed_dt); // item 239 (no-op without TriggerVolume and before sequence.*)
        impl_->tick_coro(fixed_dt / scale, scale); // item 221 (no-op until the first coro.* call)
        impl_->world.step(fixed_dt);
        impl_->total_sim_steps += 1;
        impl_->sim_time_seconds += fixed_dt;
    }

#ifdef YR_RUNTIME_HAS_PHASE3
    if (impl_->physics_initialized) {
        result.physics_state_hash = impl_->physics_world.state_hash();
    }
#endif
    result.total_sim_steps = impl_->total_sim_steps;

    impl_->world.raw().each([&](flecs::entity e, const ecs::Transform& tr) {
        const u64 id = static_cast<u64>(e.id());
        const auto it = before.find(id);
        if (it == before.end()) {
            result.diffs.push_back(EntityTransformDiff{
                .entity = entity_label(e),
                .prev_position = {0.0f, 0.0f, 0.0f},
                .position = tr.position,
                .prev_rotation_euler_deg = {0.0f, 0.0f, 0.0f},
                .rotation_euler_deg = tr.rotation_euler_deg,
            });
            return;
        }
        if (vec3_changed(it->second.transform.position, tr.position) ||
            vec3_changed(it->second.transform.rotation_euler_deg, tr.rotation_euler_deg)) {
            result.diffs.push_back(EntityTransformDiff{
                .entity = it->second.name,
                .prev_position = it->second.transform.position,
                .position = tr.position,
                .prev_rotation_euler_deg = it->second.transform.rotation_euler_deg,
                .rotation_euler_deg = tr.rotation_euler_deg,
            });
        }
    });

    std::sort(result.diffs.begin(), result.diffs.end(),
              [](const EntityTransformDiff& a, const EntityTransformDiff& b) {
                  return a.entity < b.entity;
              });

    return result;
}

} // namespace yr::runtime
