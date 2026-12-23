#pragma once
// Item 236: state of scene transitions (runtime_world_stream*.cpp only).
#include "runtime_internal.hpp"

#include "yunreal/ecs/scene_codec.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <map>

namespace yr::runtime {

/// One asset of the target level: decoded on a worker, uploaded on the render thread.
struct LevelUnit {
    std::string model;  ///< MeshRenderer key, or...
    detail::MaterialTextureUse texture; ///< ...a texture of a `.yun.mat.json`
    [[nodiscard]] std::string label() const { return model.empty() ? detail::path_to_utf8(texture.path.filename()) : model; }
};

struct PreparedUnit {
    LevelUnit unit;
    std::shared_ptr<PreparedModel> model;
    TextureData texture;
};

/// Worker output: everything about the target level that needs no ECS or GPU access.
struct LevelPackage {
    bool ok = false;
    std::string error;
    ecs::SceneDocument doc;
    std::unordered_set<std::string> model_keys; ///< all models of the level (resident ones included)
    std::vector<LevelUnit> units;               ///< not resident yet
    std::unordered_set<std::string> foliage_meshes; ///< keys whose foliage vertices are prepared too
#ifdef YR_RUNTIME_HAS_PHASE3
    std::unordered_map<std::string, std::shared_ptr<const physics::MeshColliderSource>> collision;
    CharacterPrefetch characters;
#endif
    f64 ms = 0.0;
};

struct LevelPackageRequest {
    std::filesystem::path scene_path;
    std::filesystem::path scene_dir;
    std::string scene_json; ///< TransitionDesc::scene_json
    std::unordered_map<std::string, std::string> resident_models; ///< key -> source stamp
    std::unordered_set<std::string> resident_textures;
    bool gpu = false;
    bool physics = false;
};

/// Worker body: parses the scene and lists what is not resident. Never throws (LevelPackage::error).
[[nodiscard]] std::shared_ptr<LevelPackage> build_level_package(const LevelPackageRequest& req);

namespace detail {
template <class T>
[[nodiscard]] bool is_ready(const std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
} // namespace detail

struct EngineRuntime::Impl::WorldStreamRuntime {
    world_stream::TransitionTracker tracker;
    world_stream::PersistentWorld persistent;
    world_stream::LevelRegistry registry;
    world_stream::DeferredDestroyQueue graveyard;
    WorldStreamStats stats;
    u64 mixer_revision = 0;

    // --- the running transition ---
    std::filesystem::path scene_path;
    std::filesystem::path scene_dir;
    std::future<std::shared_ptr<LevelPackage>> package_job;
    std::shared_ptr<LevelPackage> package;
    std::deque<std::future<std::shared_ptr<PreparedUnit>>> in_flight; ///< launch order
    std::shared_ptr<PreparedUnit> uploading;
    std::shared_ptr<TerrainPrefetch> terrain;            ///< handed to Impl at the swap
    std::shared_ptr<detail::FoliagePrefetch> foliage;    ///< likewise
    std::vector<std::future<void>> level_jobs;           ///< terrain images, foliage scatter
    std::vector<std::future<void>> mesh_jobs;            ///< foliage meshes: read staged_models, so never outlive them
    usize launched = 0;
    usize decoded = 0;
    usize uploaded = 0;
    std::unordered_map<std::string, CachedGpuModel> staged_models; ///< not visible to the old level
    enum class SwapStep : u8 { Validate, Snapshot, Swap } swap_step = SwapStep::Validate;
    bool swapped = false;
    std::filesystem::path rollback_path;
    std::string rollback_json;
    std::unordered_set<std::string> touched_textures;
    std::chrono::steady_clock::time_point last_update{};

    // --- workers that may outlive a cancelled transition (their results are dropped) ---
    std::vector<std::future<std::shared_ptr<LevelPackage>>> dead_packages;
    std::vector<std::future<std::shared_ptr<PreparedUnit>>> dead_units;
    std::vector<std::future<void>> cpu_frees; ///< retired CPU meshes, freed off the render thread
    std::atomic<bool> cancel_prewarm{false};
    std::future<Result<rhi::ComputePrewarmReport>> prewarm_job;
    bool prewarm_done = false;
};

} // namespace yr::runtime
