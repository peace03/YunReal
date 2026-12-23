#include "runtime_internal.hpp"
#include "yunreal/core/source_path.hpp"

#ifdef YR_RUNTIME_HAS_AUDIO_GEN
#include "yunreal/audio_gen/sfx_v2.hpp"
#endif

#include <cmath>
#include <filesystem>
#include <string>
#include <system_error>

namespace yr::runtime {

namespace detail {

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path find_repo_file(const std::filesystem::path& rel_path) {
    std::error_code ec;
    if (std::filesystem::exists(rel_path, ec) && !ec) {
        return rel_path.lexically_normal();
    }
    auto cur = std::filesystem::current_path(ec);
    if (!ec) {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / rel_path;
            if (std::filesystem::exists(candidate, ec) && !ec) {
                return candidate.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
    }
    auto src = yr::source_path(__FILE__).parent_path();
    for (int depth = 0; depth < 10 && !src.empty(); ++depth) {
        const auto candidate = src / rel_path;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        const auto parent = src.parent_path();
        if (parent == src) {
            break;
        }
        src = parent;
    }
    return {};
}

std::filesystem::path resolve_scene_asset_path(const std::filesystem::path& active_scene_dir,
                                               std::string_view asset_path_utf8) {
    if (asset_path_utf8.empty()) {
        return {};
    }
    const std::filesystem::path rel = path_from_utf8(asset_path_utf8);
    std::error_code ec;
    if (rel.is_absolute()) {
        return (std::filesystem::is_regular_file(rel, ec) && !ec) ? rel.lexically_normal()
                                                                  : std::filesystem::path{};
    }
    if (!active_scene_dir.empty()) {
        const auto direct = active_scene_dir / rel;
        if (std::filesystem::is_regular_file(direct, ec) && !ec) {
            return direct.lexically_normal();
        }
        if (active_scene_dir.has_parent_path()) {
            const auto parent_rel = active_scene_dir.parent_path() / rel;
            if (std::filesystem::is_regular_file(parent_rel, ec) && !ec) {
                return parent_rel.lexically_normal();
            }
        }
    }
    const auto repo_hit = find_repo_file(rel);
    if (!repo_hit.empty() && std::filesystem::is_regular_file(repo_hit, ec) && !ec) {
        return repo_hit;
    }
    return {};
}

std::string aov_to_rdg_resource(std::string_view aov_name) {
    if (aov_name == "lit" || aov_name == "final_ldr") return "final_ldr";
    if (aov_name == "hdr_lit") return "hdr_lit";
    if (aov_name == "albedo" || aov_name == "gbuffer_albedo") return "gbuffer_albedo";
    if (aov_name == "normal" || aov_name == "gbuffer_normal") return "gbuffer_normal";
    if (aov_name == "roughness_metallic" || aov_name == "gbuffer_roughness_metallic") {
        return "gbuffer_roughness_metallic";
    }
    if (aov_name == "depth") return "depth";
    if (aov_name == "gi_irradiance") return "gi_irradiance";
    if (aov_name == "meshlet_id") return "meshlet_id";
    if (aov_name == "overdraw") return "overdraw";
    return std::string(aov_name);
}

} // namespace detail

EngineRuntime::EngineRuntime() : impl_(std::make_unique<Impl>()) {
    impl_->mcp_registry = ai_bridge::create_mcp_registry();
    impl_->bind_mcp_tools(*this);
}

EngineRuntime::~EngineRuntime() {
    shutdown();
}

EngineRuntime::EngineRuntime(EngineRuntime&& other) noexcept : impl_(std::move(other.impl_)) {
    if (impl_ && impl_->mcp_registry) {
        impl_->bind_mcp_tools(*this);
    }
}

EngineRuntime& EngineRuntime::operator=(EngineRuntime&& other) noexcept {
    if (this != &other) {
        shutdown();
        impl_ = std::move(other.impl_);
        if (impl_ && impl_->mcp_registry) {
            impl_->bind_mcp_tools(*this);
        }
    }
    return *this;
}

Result<void> EngineRuntime::initialize(const RuntimeConfig& config) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
        impl_->mcp_registry = ai_bridge::create_mcp_registry();
    }
    if (impl_->initialized) {
        shutdown();
    }

    if (config.width == 0 || config.height == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "RuntimeConfig width and height must be non-zero.");
    }
    if (!std::isfinite(config.fixed_dt) || config.fixed_dt <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "RuntimeConfig fixed_dt must be a finite positive number.");
    }

    impl_->config = config;
    impl_->frame_index = 0;
    impl_->total_sim_steps = 0;
    impl_->sim_time_seconds = 0.0f;
    impl_->last_stats = RuntimeFrameStats{};
    impl_->has_prev_view_proj = false;
    impl_->prev_model_matrices.clear();
    impl_->lod_levels.clear();

#ifdef YR_RUNTIME_HAS_PHASE3
    if (config.enable_physics) {
        if (auto r = impl_->reinit_physics_for_scene({0.0f, -9.81f, 0.0f}, config.fixed_dt); !r) {
            shutdown();
            return r;
        }
    }
    if (config.enable_audio) {
        audio::AudioEngineDesc audio_desc{};
        audio_desc.backend =
            config.headless ? audio::AudioBackend::Null : audio::AudioBackend::Default;
        if (auto r = impl_->audio_engine.initialize(audio_desc); !r) {
            audio_desc.backend = audio::AudioBackend::Null;
            if (auto fallback = impl_->audio_engine.initialize(audio_desc); !fallback) {
                shutdown();
                return fallback;
            }
        }
        impl_->audio_initialized = true;
        // AudioSource.clip / ctx.playSound ids resolve like other scene assets (ECR-01).
        impl_->audio_engine.set_clip_resolver([impl = impl_.get()](std::string_view clip) {
            return detail::resolve_scene_asset_path(impl->active_scene_dir, clip);
        });
#ifdef YR_RUNTIME_HAS_AUDIO_GEN
        // Item 219: "modal:<material>?impulse=..&speed=..&mass=..&size=.." one-shots: the mode bank is
        // built where the voice starts (audio thread when async) and rendered block by block while mixing.
        // The embedded presets are parsed here, not on the first hit.
        (void)audio_gen::modal_materials();
        impl_->audio_engine.set_clip_synthesizer("modal", [](std::string_view clip, u32 rate) -> Result<std::unique_ptr<audio::SynthVoice>> {
            auto impact = audio_gen::parse_modal_clip(clip);
            if (!impact) return std::unexpected(impact.error());
            auto voice = audio_gen::ModalVoice::create(*impact, rate); // bank only; rendered per block
            if (!voice) return std::unexpected(voice.error());
            return std::unique_ptr<audio::SynthVoice>(std::move(*voice));
        });
#endif
    }
#endif

#ifdef YR_RUNTIME_HAS_SCRIPT
    if (config.enable_scripts) {
        script::ScriptEngineDesc sdesc{};
        sdesc.ts_sdk_dir =
            config.ts_sdk_dir.empty() ? detail::find_repo_file(std::filesystem::path("sdk") / "ts")
                                      : config.ts_sdk_dir;
        sdesc.enable_hot_reload = config.enable_hot_reload;
        auto se_res = script::create_quickjs_script_engine(sdesc);
        if (!se_res) {
            shutdown();
            return std::unexpected(se_res.error());
        }
        impl_->script_engine = std::move(*se_res);
#ifdef YR_RUNTIME_HAS_PHASE3
        impl_->scene_query = impl_->make_scene_query();
        impl_->script_engine->set_scene_query(impl_->scene_query.get());
#endif
    }
#endif

    // Before the renderers compile their first shader: the observer records them all.
    if (config.asset_hot_reload_debounce_ms > 0u && config.enable_rhi) {
        impl_->start_asset_hot_reload();
    }

    if (config.enable_rhi) {
        if (auto gpu_res = impl_->initialize_gpu(); !gpu_res) {
            shutdown();
            return gpu_res;
        }
    }

    impl_->bind_mcp_tools(*this);
    impl_->initialized = true;
    return {};
}

void EngineRuntime::shutdown() {
    if (!impl_) {
        return;
    }

    impl_->asset_reload.reset(); // Phase G2-b: joins its worker before anything it touches goes away
    impl_->release_world_stream(); // item 236: joins its workers, empties the deferred destroy queue
    impl_->reset_streaming(/*immediate=*/true);
    impl_->shutdown_flow_ui();
    impl_->shutdown_gpu();

#ifdef YR_RUNTIME_HAS_SCRIPT
    impl_->script_engine.reset();
#ifdef YR_RUNTIME_HAS_PHASE3
    impl_->scene_query.reset(); // after the engine that referenced it
#endif
#endif

#ifdef YR_RUNTIME_HAS_PHASE3
    if (impl_->audio_initialized) {
        impl_->audio_engine.shutdown();
        impl_->audio_initialized = false;
    }
    if (impl_->physics_initialized) {
        impl_->physics_world.shutdown();
        impl_->physics_initialized = false;
    }
    impl_->reset_interaction();
#endif

    impl_->loaded_script_modules.clear();
    impl_->prev_model_matrices.clear();
    impl_->lod_levels.clear();
    impl_->has_prev_view_proj = false;
    impl_->initialized = false;
}

bool EngineRuntime::is_initialized() const noexcept {
    return impl_ && impl_->initialized;
}

const RuntimeConfig& EngineRuntime::config() const noexcept {
    static const RuntimeConfig kDefault{};
    return impl_ ? impl_->config : kDefault;
}

Result<void> EngineRuntime::resize(u32 width, u32 height) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before resize().");
    }
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument, "Resize dimensions must be non-zero.");
    }
    impl_->config.width = width;
    impl_->config.height = height;
    if (impl_->device && impl_->postfx_initialized) {
        impl_->device->wait_idle();
        if (auto r = impl_->postfx_pipeline.resize(*impl_->device, width, height); !r) {
            return r;
        }
    }
    return {};
}

Result<RuntimeFrameStats> EngineRuntime::render_frame() {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before render_frame().");
    }
    if (impl_->asset_reload) {
        impl_->pump_asset_hot_reload(); // Phase G2-b: swaps happen here, between frames
    }
    impl_->update_world_stream(); // item 236: no-op before the first transition / persistent world call
    impl_->apply_render_interpolation(); // item 194: no-op unless set_render_interpolation(true)
    auto stats = impl_->render_frame_internal({});
    impl_->restore_render_interpolation();
    return stats;
}

rhi::TextureHandle EngineRuntime::last_lit_texture() const noexcept {
    return impl_ ? impl_->resolve_aov_texture("lit") : rhi::TextureHandle{};
}

rhi::TextureHandle EngineRuntime::aov_texture(std::string_view aov_name) const noexcept {
    return impl_ ? impl_->resolve_aov_texture(aov_name) : rhi::TextureHandle{};
}

Result<std::vector<std::string>> EngineRuntime::capture_aov(
    const ai_bridge::AovCaptureRequest& request) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before capture_aov().");
    }
    if (!request.scene_path.empty()) {
        const auto req_path = detail::path_from_utf8(request.scene_path);
        if (req_path != impl_->active_scene_path) {
            if (auto load_res = load_scene_file(req_path); !load_res) {
                return std::unexpected(load_res.error());
            }
        }
    }
    return impl_->capture_aov_internal(request);
}

Result<ai_bridge::FrameReport> EngineRuntime::profile_frame(u32 frames,
                                                            std::string_view camera_entity) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before profile_frame().");
    }
    return impl_->profile_frame_internal(
        ai_bridge::ProfileFrameRequest{.frames = frames, .camera_entity = std::string(camera_entity)});
}

Result<ai_bridge::FrameReport> EngineRuntime::profile_frame(const ai_bridge::ProfileFrameRequest& request) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before profile_frame().");
    }
    return impl_->profile_frame_internal(request);
}

const std::vector<ai_bridge::PassTimingReport>& EngineRuntime::last_pass_reports() const noexcept {
    static const std::vector<ai_bridge::PassTimingReport> kEmpty{};
    return impl_ ? impl_->last_pass_reports : kEmpty;
}

const RuntimeFrameStats& EngineRuntime::last_frame_stats() const noexcept {
    static const RuntimeFrameStats kEmpty{};
    return impl_ ? impl_->last_stats : kEmpty;
}

ecs::World& EngineRuntime::world() noexcept { return impl_->world; }
const ecs::World& EngineRuntime::world() const noexcept { return impl_->world; }
scene::SceneManager& EngineRuntime::scene_manager() noexcept { return impl_->scene_mgr; }
rhi::IRhiDevice* EngineRuntime::rhi_device() noexcept { return impl_ ? impl_->device.get() : nullptr; }
const rhi::IRhiDevice* EngineRuntime::rhi_device() const noexcept { return impl_ ? impl_->device.get() : nullptr; }

physics::PhysicsWorld* EngineRuntime::physics_world() noexcept {
#ifdef YR_RUNTIME_HAS_PHASE3
    return (impl_ && impl_->physics_initialized) ? &impl_->physics_world : nullptr;
#else
    return nullptr;
#endif
}

const nav::NavMesh* EngineRuntime::navmesh() const noexcept {
#ifdef YR_RUNTIME_HAS_PHASE3
    return (impl_ && impl_->ai.navmesh().valid()) ? &impl_->ai.navmesh() : nullptr;
#else
    return nullptr;
#endif
}

animation::AnimationSystem* EngineRuntime::animation_system() noexcept {
#ifdef YR_RUNTIME_HAS_PHASE3
    return impl_ ? &impl_->animation_system : nullptr;
#else
    return nullptr;
#endif
}

audio::AudioEngine* EngineRuntime::audio_engine() noexcept {
#ifdef YR_RUNTIME_HAS_PHASE3
    return (impl_ && impl_->audio_initialized) ? &impl_->audio_engine : nullptr;
#else
    return nullptr;
#endif
}

script::IScriptEngine* EngineRuntime::script_engine() noexcept {
#ifdef YR_RUNTIME_HAS_SCRIPT
    return impl_ ? impl_->script_engine.get() : nullptr;
#else
    return nullptr;
#endif
}

ai_bridge::IMcpToolRegistry& EngineRuntime::mcp_registry() noexcept { return *impl_->mcp_registry; }
const ai_bridge::IMcpToolRegistry& EngineRuntime::mcp_registry() const noexcept { return *impl_->mcp_registry; }

void EngineRuntime::set_live_sync_callback(LiveSyncCallback callback) {
    if (impl_) {
        impl_->live_sync_cb = std::move(callback);
    }
}

const std::filesystem::path& EngineRuntime::active_scene_path() const noexcept {
    static const std::filesystem::path kEmpty{};
    return impl_ ? impl_->active_scene_path : kEmpty;
}

const ecs::SceneSettings& EngineRuntime::active_scene_settings() const noexcept {
    static const ecs::SceneSettings kDefault{};
    return impl_ ? impl_->active_settings : kDefault;
}

} // namespace yr::runtime
