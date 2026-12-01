#include "scene_internal.hpp"

#include <algorithm>
#include <exception>
#include <fstream>
#include <glaze/glaze.hpp>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace yr::scene::detail {

namespace {

[[nodiscard]] std::filesystem::path resolve_base_prefab_path(
    const std::filesystem::path& current_prefab_path,
    std::string_view base_ref) {
    const std::size_t scheme_pos = base_ref.find("://");
    if (scheme_pos != std::string_view::npos) {
        const std::string_view scheme = base_ref.substr(0, scheme_pos);
        const std::string_view rel = base_ref.substr(scheme_pos + 3);
        const std::filesystem::path rel_path = path_from_utf8(rel);
        const std::filesystem::path scheme_path = path_from_utf8(scheme);

        std::error_code ec;
        std::filesystem::path dir = current_prefab_path.parent_path();
        for (int depth = 0; depth < 12 && !dir.empty(); ++depth) {
            const auto candidate_with_scheme = dir / scheme_path / rel_path;
            if (std::filesystem::is_regular_file(candidate_with_scheme, ec) && !ec) {
                return candidate_with_scheme;
            }
            const auto candidate_direct = dir / rel_path;
            if (std::filesystem::is_regular_file(candidate_direct, ec) && !ec) {
                return candidate_direct;
            }
            const auto parent = dir.parent_path();
            if (parent == dir) {
                break;
            }
            dir = parent;
        }
        return std::filesystem::current_path() / scheme_path / rel_path;
    }

    const std::filesystem::path base_path = path_from_utf8(base_ref);
    if (base_path.is_absolute()) {
        return base_path;
    }
    return current_prefab_path.parent_path() / base_path;
}

[[nodiscard]] std::optional<std::vector<std::string>> merge_tags(
    const std::optional<std::vector<std::string>>& base_tags,
    const std::optional<std::vector<std::string>>& derived_tags) {
    if (!base_tags.has_value() && !derived_tags.has_value()) {
        return std::nullopt;
    }
    std::vector<std::string> merged;
    std::unordered_set<std::string> seen;
    auto append = [&](const std::optional<std::vector<std::string>>& src) {
        if (!src.has_value()) {
            return;
        }
        for (const auto& tag : *src) {
            if (!tag.empty() && seen.insert(tag).second) {
                merged.push_back(tag);
            }
        }
    };
    append(base_tags);
    append(derived_tags);
    if (merged.empty()) {
        return std::nullopt;
    }
    return merged;
}

[[nodiscard]] ecs::SceneEntityDesc merge_entity_desc(const ecs::SceneEntityDesc& base,
                                                     const ecs::SceneEntityDesc& derived) {
    ecs::SceneEntityDesc merged;
    merged.id = !derived.id.empty() ? derived.id : base.id;
    merged.name = derived.name.has_value() ? derived.name : base.name;
    merged.parent = derived.parent.has_value() ? derived.parent : base.parent;
    merged.prefab = derived.prefab.has_value() ? derived.prefab : base.prefab;
    merged.tags = merge_tags(base.tags, derived.tags);

    const ecs::SceneComponents base_effective = merge_components(base.components, base.overrides);
    const ecs::SceneComponents derived_effective =
        merge_components(derived.components, derived.overrides);
    const ecs::SceneComponents combined = merge_components(base_effective, derived_effective);

    if (combined.transform.has_value() || combined.camera.has_value() ||
        combined.mesh_renderer.has_value() || combined.directional_light.has_value() ||
        combined.point_light.has_value() || combined.script.has_value() ||
        combined.sky_atmosphere.has_value() || combined.post_process_volume.has_value()) {
        merged.components = combined;
    }
    return merged;
}

[[nodiscard]] PrefabDocument merge_prefab_documents(const PrefabDocument& base,
                                                    const PrefabDocument& derived) {
    PrefabDocument merged;
    merged.schema = derived.schema.has_value() ? derived.schema : base.schema;
    merged.version = derived.version;
    merged.name = derived.name.has_value() ? derived.name : base.name;
    merged.base_prefab = derived.base_prefab;
    merged.root = merge_entity_desc(base.root, derived.root);

    std::vector<ecs::SceneEntityDesc> children;
    std::unordered_map<std::string, std::size_t> child_index;
    if (base.children.has_value()) {
        for (const auto& child : *base.children) {
            child_index[child.id] = children.size();
            children.push_back(child);
        }
    }
    if (derived.children.has_value()) {
        for (const auto& child : *derived.children) {
            auto it = child_index.find(child.id);
            if (it != child_index.end()) {
                children[it->second] = merge_entity_desc(children[it->second], child);
            } else {
                child_index[child.id] = children.size();
                children.push_back(child);
            }
        }
    }
    if (!children.empty()) {
        merged.children = std::move(children);
    }
    return merged;
}

[[nodiscard]] Result<PrefabDocument> load_prefab_recursive(
    const std::filesystem::path& prefab_path,
    std::unordered_set<std::string>& visiting) {
    const std::string key = normalize_path_key(prefab_path);
    if (!visiting.insert(key).second) {
        return make_error(ErrorCode::InvalidArgument,
                          "Circular base_prefab inheritance detected: " + path_to_utf8(prefab_path));
    }

    struct VisitGuard {
        std::unordered_set<std::string>& set;
        std::string key_str;
        ~VisitGuard() {
            set.erase(key_str);
        }
    } guard{visiting, key};

    std::error_code fs_ec;
    if (!std::filesystem::exists(prefab_path, fs_ec) || fs_ec) {
        return make_error(ErrorCode::NotFound,
                          "Prefab file not found: " + path_to_utf8(prefab_path));
    }
    if (!std::filesystem::is_regular_file(prefab_path, fs_ec) || fs_ec) {
        return make_error(ErrorCode::IoError,
                          "Prefab path is not a regular file: " + path_to_utf8(prefab_path));
    }

    std::ifstream file(prefab_path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open prefab file: " + path_to_utf8(prefab_path));
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) {
        return make_error(ErrorCode::IoError,
                          "Failed reading prefab file: " + path_to_utf8(prefab_path));
    }

    PrefabDocument doc;
    const auto ec = glz::read_json(doc, text);
    if (ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse prefab JSON: " + path_to_utf8(prefab_path),
                          glz::format_error(ec, text));
    }

    if (doc.version != "1.0") {
        return make_error(ErrorCode::SchemaValidationError,
                          "Unsupported prefab version: " + doc.version);
    }
    if (doc.root.id.empty()) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Prefab root.id cannot be empty: " + path_to_utf8(prefab_path));
    }

    if (doc.base_prefab.has_value() && !doc.base_prefab->empty()) {
        const std::filesystem::path base_path =
            resolve_base_prefab_path(prefab_path, *doc.base_prefab);
        auto base_doc = load_prefab_recursive(base_path, visiting);
        if (!base_doc) {
            return std::unexpected(base_doc.error());
        }
        return merge_prefab_documents(*base_doc, doc);
    }

    // Fold root.overrides onto root.components if both exist.
    if (doc.root.overrides.has_value()) {
        doc.root.components = merge_components(doc.root.components, doc.root.overrides);
        doc.root.overrides.reset();
    }
    return doc;
}

[[nodiscard]] std::string resolve_prefab_entity_name(const ecs::World& world,
                                                     const PrefabDocument& prefab,
                                                     std::string_view instance_name) {
    std::string base_name =
        (prefab.name.has_value() && !prefab.name->empty()) ? *prefab.name : prefab.root.id;
    if (base_name.empty()) {
        base_name = "UnnamedPrefab";
    }
    if (base_name == instance_name) {
        return "__prefab_" + base_name;
    }
    const auto existing = world.raw().lookup(base_name.c_str());
    if (existing.is_valid() && !existing.has(flecs::Prefab)) {
        return "__prefab_" + base_name;
    }
    return base_name;
}

void apply_tags(ecs::World& world,
                flecs::entity entity,
                const std::optional<std::vector<std::string>>& tags) {
    if (!tags.has_value() || tags->empty()) {
        return;
    }
    flecs::entity yr_mod = world.raw().entity("yr");
    yr_mod.add(flecs::Module);
    flecs::entity tag_scope = yr_mod.lookup("yr_tags");
    if (!tag_scope.is_valid()) {
        tag_scope = world.raw().entity();
        tag_scope.child_of(yr_mod);
        tag_scope.add(flecs::Module);
        tag_scope.set_name("yr_tags");
    }
    for (const auto& tag : *tags) {
        if (!tag.empty()) {
            flecs::entity tag_ent = tag_scope.lookup(tag.c_str());
            if (!tag_ent.is_valid()) {
                tag_ent = world.raw().entity();
                tag_ent.child_of(tag_scope);
                tag_ent.set_name(tag.c_str());
            }
            entity.add(tag_ent);
        }
    }
}

[[nodiscard]] Result<void> validate_child_hierarchy(const PrefabDocument& prefab) {
    if (!prefab.children.has_value()) {
        return {};
    }
    std::unordered_set<std::string_view> child_ids;
    std::unordered_map<std::string_view, std::string_view> parent_map;
    for (const auto& child : *prefab.children) {
        if (child.id.empty()) {
            return make_error(ErrorCode::SchemaValidationError, "Prefab child id cannot be empty");
        }
        if (!child_ids.insert(child.id).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Duplicate prefab child id: " + child.id);
        }
        if (child.parent.has_value() && !child.parent->empty()) {
            parent_map.emplace(child.id, *child.parent);
        }
    }

    for (const auto& child : *prefab.children) {
        if (!child.parent.has_value() || child.parent->empty() || *child.parent == prefab.root.id) {
            continue;
        }
        if (!child_ids.contains(*child.parent)) {
            return make_error(ErrorCode::NotFound,
                              "Prefab child references unknown parent: " + *child.parent);
        }
        std::unordered_set<std::string_view> visited;
        std::string_view cur = child.id;
        while (true) {
            if (!visited.insert(cur).second) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Cycle detected in prefab child hierarchy: " + std::string(cur));
            }
            auto it = parent_map.find(cur);
            if (it == parent_map.end() || it->second == prefab.root.id) {
                break;
            }
            cur = it->second;
        }
    }
    return {};
}

} // namespace

Result<PrefabDocument> load_prefab_document(const std::filesystem::path& prefab_path) {
    try {
        std::unordered_set<std::string> visiting;
        return load_prefab_recursive(prefab_path, visiting);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while loading prefab: " + path_to_utf8(prefab_path),
                          e.what());
    }
}

Result<flecs::entity> instantiate_prefab_document(
    ecs::World& world,
    const PrefabDocument& prefab,
    std::string_view instance_name,
    const std::optional<ecs::SceneComponents>& overrides) {
    try {
        if (prefab.version != "1.0") {
            return make_error(ErrorCode::SchemaValidationError,
                              "Unsupported prefab version: " + prefab.version);
        }
        if (prefab.root.id.empty()) {
            return make_error(ErrorCode::SchemaValidationError, "Prefab root.id cannot be empty");
        }
        if (auto val = validate_child_hierarchy(prefab); !val) {
            return std::unexpected(val.error());
        }
        if (!instance_name.empty()) {
            const std::string inst_str(instance_name);
            const flecs::entity existing = world.raw().lookup(inst_str.c_str());
            if (existing.is_valid() && detail::is_user_scene_entity(existing)) {
                return make_error(ErrorCode::AlreadyExists,
                                  "Instance entity already exists: " + inst_str);
            }
        }

        const std::string prefab_entity_name =
            resolve_prefab_entity_name(world, prefab, instance_name);
        flecs::entity prefab_entity = world.create_prefab(prefab_entity_name);

        const ecs::SceneComponents root_comps =
            merge_components(prefab.root.components, prefab.root.overrides);
        sync_components(prefab_entity, root_comps);
        apply_tags(world, prefab_entity, prefab.root.tags);

        flecs::entity instance = world.instantiate_prefab(prefab_entity, instance_name);
        if (instance_name.empty()) {
            const std::string auto_name = "inst_" + std::to_string(instance.id());
            instance.set_name(auto_name.c_str());
        }

        const std::string display_name = !instance_name.empty()
                                             ? std::string(instance_name)
                                             : (prefab.root.name.has_value() ? *prefab.root.name
                                                                             : prefab.root.id);
        instance.set<ecs::Name>({display_name});

        if (overrides.has_value()) {
            apply_components(instance, *overrides);
        }

        if (prefab.children.has_value() && !prefab.children->empty()) {
            std::unordered_map<std::string, flecs::entity> child_entities;
            child_entities.reserve(prefab.children->size());

            // Pass 1: create child entities under root instance scope.
            for (const auto& child_desc : *prefab.children) {
                flecs::entity child = world.raw().entity();
                child.child_of(instance);
                child.set_name(child_desc.id.c_str());
                child_entities[child_desc.id] = child;
            }

            // Pass 2: reparent nested children and apply components/tags/name.
            for (const auto& child_desc : *prefab.children) {
                flecs::entity child = child_entities[child_desc.id];
                if (child_desc.parent.has_value() && !child_desc.parent->empty() &&
                    *child_desc.parent != prefab.root.id) {
                    auto pit = child_entities.find(*child_desc.parent);
                    if (pit != child_entities.end()) {
                        child.child_of(pit->second);
                    }
                }
                const std::string child_display =
                    child_desc.name.has_value() ? *child_desc.name : child_desc.id;
                child.set<ecs::Name>({child_display});
                apply_tags(world, child, child_desc.tags);

                const ecs::SceneComponents child_comps =
                    merge_components(child_desc.components, child_desc.overrides);
                apply_components(child, child_comps);
            }
        }

        return instance;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while instantiating prefab",
                          e.what());
    }
}

void update_existing_prefab_entity(ecs::World& world, const PrefabDocument& prefab) {
    const std::string base_name =
        (prefab.name.has_value() && !prefab.name->empty()) ? *prefab.name : prefab.root.id;
    if (base_name.empty()) {
        return;
    }
    const ecs::SceneComponents root_comps =
        merge_components(prefab.root.components, prefab.root.overrides);
    for (const std::string& candidate : {base_name, "__prefab_" + base_name}) {
        flecs::entity existing = world.raw().lookup(candidate.c_str());
        if (existing.is_valid() && existing.has(flecs::Prefab)) {
            sync_components(existing, root_comps);
            apply_tags(world, existing, prefab.root.tags);
        }
    }
}

} // namespace yr::scene::detail
