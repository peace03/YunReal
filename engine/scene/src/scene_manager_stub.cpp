#include "yunreal/scene/scene_manager.hpp"

namespace yr::scene {

struct SceneManager::Impl {};

SceneManager::SceneManager() : impl_(std::make_unique<Impl>()) {}
SceneManager::~SceneManager() = default;
SceneManager::SceneManager(SceneManager&&) noexcept = default;
SceneManager& SceneManager::operator=(SceneManager&&) noexcept = default;

Result<PrefabDocument> SceneManager::load_prefab(const std::filesystem::path&) {
    return make_error(ErrorCode::NotImplemented, "SceneManager is scheduled for Phase 2.");
}

Result<flecs::entity> SceneManager::instantiate_prefab(ecs::World&,
                                                         const PrefabDocument&,
                                                         std::string_view,
                                                         const std::optional<ecs::SceneComponents>&) {
    return make_error(ErrorCode::NotImplemented, "SceneManager is scheduled for Phase 2.");
}

Result<void> SceneManager::patch_scene_atomic(ecs::World&, std::string_view) {
    return make_error(ErrorCode::NotImplemented, "SceneManager is scheduled for Phase 2.");
}

void SceneManager::watch_file(const std::filesystem::path&) {}

void SceneManager::unwatch_file(const std::filesystem::path&) {}

Result<std::vector<SceneReloadEvent>> SceneManager::poll_and_reload(ecs::World&) {
    return make_error(ErrorCode::NotImplemented, "SceneManager is scheduled for Phase 2.");
}

} // namespace yr::scene
