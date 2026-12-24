#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/platform/file_watch.hpp"

#include <filesystem>
#include <glaze/core/common.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::scene {

struct PrefabDocument {
    std::optional<std::string> schema;
    std::string version = "1.0";
    std::optional<std::string> name;
    std::optional<std::string> base_prefab;
    ecs::SceneEntityDesc root;
    std::optional<std::vector<ecs::SceneEntityDesc>> children;
};

struct SceneReloadEvent {
    std::string path;
    bool succeeded = false;
    std::string error_message;
};

/// Manages prefab loading/instantiation, atomic RFC 6902 patching, and live file hot-reload.
class SceneManager {
public:
    SceneManager();
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;
    SceneManager(SceneManager&&) noexcept;
    SceneManager& operator=(SceneManager&&) noexcept;

    [[nodiscard]] Result<PrefabDocument> load_prefab(const std::filesystem::path& prefab_path);
    [[nodiscard]] Result<flecs::entity> instantiate_prefab(
        ecs::World& world,
        const PrefabDocument& prefab,
        std::string_view instance_name = {},
        const std::optional<ecs::SceneComponents>& overrides = std::nullopt);

    /// `settings` (optional, in / out): the scene settings the patch applies to, so `/settings/...`
    /// operations reach the caller; unchanged when the patch fails.
    [[nodiscard]] Result<void> patch_scene_atomic(ecs::World& world,
                                                  std::string_view rfc6902_patch_json,
                                                  ecs::SceneSettings* settings = nullptr);

    void watch_file(const std::filesystem::path& path);
    void unwatch_file(const std::filesystem::path& path);
    [[nodiscard]] Result<std::vector<SceneReloadEvent>> poll_and_reload(ecs::World& world);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::scene

template <>
struct glz::meta<yr::scene::PrefabDocument> {
    using T = yr::scene::PrefabDocument;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "version", &T::version,
        "name", &T::name,
        "base_prefab", &T::base_prefab,
        "root", &T::root,
        "children", &T::children);
};
