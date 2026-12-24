#include "scene_internal.hpp"
#include "yunreal/scene/scene_manager.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace yr::scene {

namespace detail {

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string normalize_path_key(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path norm = std::filesystem::weakly_canonical(path, ec);
    if (ec || norm.empty()) {
        norm = path.lexically_normal();
    }
    std::string key = path_to_utf8(norm);
#ifdef _WIN32
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
        return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
    });
#endif
    return key;
}

ecs::SceneComponents merge_components(const std::optional<ecs::SceneComponents>& base,
                                      const std::optional<ecs::SceneComponents>& override_comps) {
    ecs::SceneComponents result = base.value_or(ecs::SceneComponents{});
    if (!override_comps.has_value()) {
        return result;
    }
    const auto& ov = *override_comps;
    if (ov.transform.has_value()) result.transform = ov.transform;
    if (ov.camera.has_value()) result.camera = ov.camera;
    if (ov.mesh_renderer.has_value()) result.mesh_renderer = ov.mesh_renderer;
    if (ov.directional_light.has_value()) result.directional_light = ov.directional_light;
    if (ov.point_light.has_value()) result.point_light = ov.point_light;
    if (ov.script.has_value()) result.script = ov.script;
    if (ov.sky_atmosphere.has_value()) result.sky_atmosphere = ov.sky_atmosphere;
    if (ov.post_process_volume.has_value()) result.post_process_volume = ov.post_process_volume;
    return result;
}

void apply_components(flecs::entity entity, const ecs::SceneComponents& components) {
    if (components.transform.has_value()) entity.set<ecs::Transform>(*components.transform);
    if (components.camera.has_value()) entity.set<ecs::Camera>(*components.camera);
    if (components.mesh_renderer.has_value()) {
        entity.set<ecs::MeshRenderer>(*components.mesh_renderer);
    }
    if (components.directional_light.has_value()) {
        entity.set<ecs::DirectionalLight>(*components.directional_light);
    }
    if (components.point_light.has_value()) entity.set<ecs::PointLight>(*components.point_light);
    if (components.script.has_value()) entity.set<ecs::ScriptComponent>(*components.script);
    if (components.sky_atmosphere.has_value()) {
        entity.set<ecs::SkyAtmosphere>(*components.sky_atmosphere);
    }
    if (components.post_process_volume.has_value()) {
        entity.set<ecs::PostProcessVolume>(*components.post_process_volume);
    }
}

void sync_components(flecs::entity entity, const std::optional<ecs::SceneComponents>& components) {
    auto sync_one = [&]<typename T>(const std::optional<T>& opt) {
        if (opt.has_value()) {
            entity.set<T>(*opt);
        } else if (entity.has<T>()) {
            entity.remove<T>();
        }
    };
    const ecs::SceneComponents sc = components.value_or(ecs::SceneComponents{});
    sync_one(sc.transform);
    sync_one(sc.camera);
    sync_one(sc.mesh_renderer);
    sync_one(sc.directional_light);
    sync_one(sc.point_light);
    sync_one(sc.script);
    sync_one(sc.sky_atmosphere);
    sync_one(sc.post_process_volume);
}

ecs::SceneComponents extract_components(flecs::entity entity) {
    ecs::SceneComponents sc;
    if (entity.has<ecs::Transform>()) sc.transform = entity.get<ecs::Transform>();
    if (entity.has<ecs::Camera>()) sc.camera = entity.get<ecs::Camera>();
    if (entity.has<ecs::MeshRenderer>()) sc.mesh_renderer = entity.get<ecs::MeshRenderer>();
    if (entity.has<ecs::DirectionalLight>()) {
        sc.directional_light = entity.get<ecs::DirectionalLight>();
    }
    if (entity.has<ecs::PointLight>()) sc.point_light = entity.get<ecs::PointLight>();
    if (entity.has<ecs::ScriptComponent>()) sc.script = entity.get<ecs::ScriptComponent>();
    if (entity.has<ecs::SkyAtmosphere>()) sc.sky_atmosphere = entity.get<ecs::SkyAtmosphere>();
    if (entity.has<ecs::PostProcessVolume>()) {
        sc.post_process_volume = entity.get<ecs::PostProcessVolume>();
    }
    return sc;
}

bool is_user_scene_entity(flecs::entity entity) {
    if (!entity.is_alive() || !entity.is_valid()) return false;
    if (entity.id() == flecs::Wildcard || entity.id() == flecs::Any || entity.id() == flecs::This) {
        return false;
    }
    if (entity.has<EcsComponent>() || entity.has(EcsModule) || entity.has(EcsPrefab) ||
        entity.has<EcsMember>() || entity.has(flecs::Observer) ||
        entity.has(flecs::System) || entity.has(flecs::Pipeline)) {
        return false;
    }
    const char* name_cstr = entity.name();
    if (!name_cstr || name_cstr[0] == '\0') return false;
    const std::string_view name_sv{name_cstr};
    if (name_sv == "yr" || name_sv == "flecs" || name_sv == "core" ||
        name_sv == "*" || name_sv == "_" ||
        name_sv.starts_with("flecs.") || name_sv.starts_with("yr.") ||
        name_sv.starts_with("$")) {
        return false;
    }
    for (flecs::entity p = entity.parent(); p.is_valid(); p = p.parent()) {
        if (p.has(EcsModule)) return false;
        const char* pn = p.name();
        if (pn) {
            const std::string_view psv{pn};
            if (psv == "flecs" || psv == "yr" || psv == "core") return false;
        }
    }
    return true;
}

void copy_prefabs_to_world(const ecs::World& source, ecs::World& destination) {
    source.raw().each([&](flecs::entity e) {
        if (!e.is_alive() || !e.is_valid() || !e.has(flecs::Prefab)) {
            return;
        }
        const char* name_cstr = e.name();
        if (!name_cstr || name_cstr[0] == '\0') {
            return;
        }
        const std::string_view name_sv{name_cstr};
        if (name_sv.starts_with("flecs") || name_sv.starts_with("yr.")) {
            return;
        }
        flecs::entity tag_scope = source.raw().lookup("::yr::yr_tags");
        flecs::entity dst_tag_scope;
        if (tag_scope.is_valid()) {
            flecs::entity yr_mod = destination.raw().entity("yr");
            yr_mod.add(flecs::Module);
            dst_tag_scope = yr_mod.lookup("yr_tags");
            if (!dst_tag_scope.is_valid()) {
                dst_tag_scope = destination.raw().entity();
                dst_tag_scope.child_of(yr_mod);
                dst_tag_scope.add(flecs::Module);
                dst_tag_scope.set_name("yr_tags");
            }
        }
        flecs::entity dst_prefab = destination.create_prefab(name_sv);
        apply_components(dst_prefab, extract_components(e));
        if (tag_scope.is_valid() && dst_tag_scope.is_valid()) {
            e.each([&](flecs::id id) {
                if (id.is_entity()) {
                    flecs::entity tag_ent = id.entity();
                    if (tag_ent.is_valid() && tag_ent.parent() == tag_scope) {
                        const char* tname = tag_ent.name();
                        if (tname && tname[0] != '\0') {
                            flecs::entity dst_tag = dst_tag_scope.lookup(tname);
                            if (!dst_tag.is_valid()) {
                                dst_tag = destination.raw().entity();
                                dst_tag.child_of(dst_tag_scope);
                                dst_tag.set_name(tname);
                            }
                            dst_prefab.add(dst_tag);
                        }
                    }
                }
            });
        }
    });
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

} // namespace detail

namespace {

[[nodiscard]] bool is_prefab_file_path(const std::filesystem::path& path) {
    std::string lower = detail::path_to_utf8(path.filename());
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return lower.ends_with(".prefab.json");
}

} // namespace

struct SceneManager::Impl {
    platform::FileWatcher watcher;
    std::unordered_map<std::string, std::filesystem::path> watched_paths;
};

SceneManager::SceneManager() : impl_(std::make_unique<Impl>()) {}
SceneManager::~SceneManager() = default;
SceneManager::SceneManager(SceneManager&&) noexcept = default;
SceneManager& SceneManager::operator=(SceneManager&&) noexcept = default;

Result<PrefabDocument> SceneManager::load_prefab(const std::filesystem::path& prefab_path) {
    return detail::load_prefab_document(prefab_path);
}

Result<flecs::entity> SceneManager::instantiate_prefab(
    ecs::World& world,
    const PrefabDocument& prefab,
    std::string_view instance_name,
    const std::optional<ecs::SceneComponents>& overrides) {
    return detail::instantiate_prefab_document(world, prefab, instance_name, overrides);
}

Result<void> SceneManager::patch_scene_atomic(ecs::World& world,
                                              std::string_view rfc6902_patch_json,
                                              ecs::SceneSettings* settings) {
    try {
        auto current_json = ecs::save_scene_json(world, settings ? *settings : ecs::SceneSettings{});
        if (!current_json) {
            return std::unexpected(current_json.error());
        }

        auto patched_json = ecs::apply_scene_patch_json(*current_json, rfc6902_patch_json);
        if (!patched_json) {
            return std::unexpected(patched_json.error());
        }

        // Validate against an isolated staging World before touching the live World.
        ecs::World staging_world;
        detail::copy_prefabs_to_world(world, staging_world);
        auto staged = ecs::load_scene_json(staging_world, *patched_json);
        if (!staged) {
            return std::unexpected(staged.error());
        }

        // Staging succeeded: atomically replace user entities in live World.
        detail::clear_user_scene_entities(world);
        auto committed = ecs::load_scene_json(world, *patched_json);
        if (!committed) {
            // Rollback from the saved snapshot and verify recovery
            detail::clear_user_scene_entities(world);
            auto rb = ecs::load_scene_json(world, *current_json);
            if (!rb) {
                return make_error(ErrorCode::Unknown,
                                  "Atomic scene patch commit and rollback both failed",
                                  committed.error().message + " | rollback: " + rb.error().message);
            }
            return std::unexpected(committed.error());
        }
        if (settings && committed->settings) {
            *settings = *committed->settings;
        }
        return {};
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception during atomic scene patch",
                          e.what());
    }
}

void SceneManager::watch_file(const std::filesystem::path& path) {
    if (!impl_) {
        return;
    }
    const std::string utf8 = detail::path_to_utf8(path);
    impl_->watched_paths[utf8] = path;
    impl_->watcher.watch(utf8);
}

void SceneManager::unwatch_file(const std::filesystem::path& path) {
    if (!impl_) {
        return;
    }
    const std::string utf8 = detail::path_to_utf8(path);
    impl_->watched_paths.erase(utf8);
    impl_->watcher.unwatch(utf8);
}

Result<std::vector<SceneReloadEvent>> SceneManager::poll_and_reload(ecs::World& world) {
    try {
        std::vector<SceneReloadEvent> events;
        if (!impl_) {
            return events;
        }

        const std::vector<std::string> changed = impl_->watcher.poll_changes();
        events.reserve(changed.size());

        for (const std::string& path_utf8 : changed) {
            const auto it = impl_->watched_paths.find(path_utf8);
            const std::filesystem::path fs_path =
                (it != impl_->watched_paths.end()) ? it->second : detail::path_from_utf8(path_utf8);

            if (is_prefab_file_path(fs_path)) {
                auto loaded = detail::load_prefab_document(fs_path);
                if (!loaded) {
                    events.push_back(SceneReloadEvent{
                        .path = path_utf8,
                        .succeeded = false,
                        .error_message = describe(loaded.error()),
                    });
                    continue;
                }
                detail::update_existing_prefab_entity(world, *loaded);
                events.push_back(SceneReloadEvent{
                    .path = path_utf8,
                    .succeeded = true,
                    .error_message = {},
                });
                continue;
            }

            // Read changed scene file ONCE to eliminate TOCTOU divergence between staging and commit.
            std::string file_contents;
            {
                std::error_code fs_ec;
                if (std::filesystem::is_directory(fs_path, fs_ec) ||
                    (!std::filesystem::is_regular_file(fs_path, fs_ec) && !fs_ec)) {
                    events.push_back(SceneReloadEvent{
                        .path = path_utf8,
                        .succeeded = false,
                        .error_message = "Scene path is not a regular file: " + path_utf8,
                    });
                    continue;
                }
                std::ifstream file(fs_path, std::ios::in | std::ios::binary);
                if (!file.is_open()) {
                    events.push_back(SceneReloadEvent{
                        .path = path_utf8,
                        .succeeded = false,
                        .error_message = "Failed to open scene file: " + path_utf8,
                    });
                    continue;
                }
                file_contents.assign((std::istreambuf_iterator<char>(file)),
                                     std::istreambuf_iterator<char>());
            }

            ecs::World staging_world;
            detail::copy_prefabs_to_world(world, staging_world);
            auto staged = ecs::load_scene_json(staging_world, file_contents);
            if (!staged) {
                events.push_back(SceneReloadEvent{
                    .path = path_utf8,
                    .succeeded = false,
                    .error_message = describe(staged.error()),
                });
                continue;
            }

            auto backup_json = ecs::save_scene_json(world);
            detail::clear_user_scene_entities(world);
            auto committed = ecs::load_scene_json(world, file_contents);
            if (!committed) {
                if (backup_json) {
                    detail::clear_user_scene_entities(world);
                    (void)ecs::load_scene_json(world, *backup_json);
                }
                events.push_back(SceneReloadEvent{
                    .path = path_utf8,
                    .succeeded = false,
                    .error_message = describe(committed.error()),
                });
                continue;
            }

            events.push_back(SceneReloadEvent{
                .path = path_utf8,
                .succeeded = true,
                .error_message = {},
            });
        }

        return events;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception during scene poll_and_reload",
                          e.what());
    }
}

} // namespace yr::scene
