#include "yunreal/ecs/scene_codec.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/patch.hpp>
#include <unordered_map>
#include <unordered_set>

namespace yr::ecs {

namespace {

void apply_components(flecs::entity e, const SceneComponents& sc) {
    if (sc.transform.has_value()) {
        e.set<Transform>(*sc.transform);
    }
    if (sc.camera.has_value()) {
        e.set<Camera>(*sc.camera);
    }
    if (sc.mesh_renderer.has_value()) {
        e.set<MeshRenderer>(*sc.mesh_renderer);
    }
    if (sc.directional_light.has_value()) {
        e.set<DirectionalLight>(*sc.directional_light);
    }
    if (sc.point_light.has_value()) {
        e.set<PointLight>(*sc.point_light);
    }
}

std::string to_lower_copy(std::string_view sv) {
    std::string result;
    result.reserve(sv.size());
    for (char c : sv) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return result;
}

} // namespace

Result<SceneDocument> load_scene_json(World& world, std::string_view json_text) {
    SceneDocument doc;
    auto ec = glz::read_json(doc, json_text);
    if (ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse scene JSON",
                          glz::format_error(ec, json_text));
    }

    if (doc.version != "1.0") {
        return make_error(ErrorCode::SchemaValidationError,
                          "Unsupported scene version: " + doc.version);
    }

    std::unordered_set<std::string> seen_ids;
    for (const auto& entity_desc : doc.entities) {
        if (entity_desc.id.empty()) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Scene entity id cannot be empty");
        }
        if (!seen_ids.insert(entity_desc.id).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Duplicate entity id found in scene: " + entity_desc.id);
        }
    }

    // Verify all referenced parents exist before mutating world
    for (const auto& entity_desc : doc.entities) {
        if (entity_desc.parent.has_value()) {
            const auto& parent_id = *entity_desc.parent;
            bool parent_in_scene = seen_ids.contains(parent_id);
            bool parent_in_world = false;
            if (!parent_in_scene) {
                auto existing = world.raw().lookup(parent_id.c_str());
                parent_in_world = existing.is_valid();
            }
            if (!parent_in_scene && !parent_in_world) {
                return make_error(ErrorCode::NotFound,
                                  "Referenced parent entity not found: " + parent_id);
            }
        }
    }

    // Pass 1: Instantiate entities
    std::unordered_map<std::string, flecs::entity> created_entities;
    for (const auto& entity_desc : doc.entities) {
        auto e = world.raw().entity(entity_desc.id.c_str());
        created_entities[entity_desc.id] = e;
    }

    // Pass 2: Attach Name, parent, prefab, tags, components, and overrides
    for (const auto& entity_desc : doc.entities) {
        auto e = created_entities[entity_desc.id];

        // Name
        if (entity_desc.name.has_value()) {
            e.set<Name>({*entity_desc.name});
        } else {
            e.set<Name>({entity_desc.id});
        }

        // Parent
        if (entity_desc.parent.has_value()) {
            auto it = created_entities.find(*entity_desc.parent);
            if (it != created_entities.end()) {
                e.child_of(it->second);
            } else {
                auto p = world.raw().lookup(entity_desc.parent->c_str());
                if (p.is_valid()) {
                    e.child_of(p);
                }
            }
        }

        // Prefab
        if (entity_desc.prefab.has_value()) {
            auto prefab = world.raw().lookup(entity_desc.prefab->c_str());
            if (prefab.is_valid()) {
                e.is_a(prefab);
            }
        }

        // Tags
        if (entity_desc.tags.has_value()) {
            for (const auto& tag : *entity_desc.tags) {
                if (!tag.empty()) {
                    e.add(world.raw().entity(tag.c_str()));
                }
            }
        }

        // Components
        if (entity_desc.components.has_value()) {
            apply_components(e, *entity_desc.components);
        }

        // Overrides
        if (entity_desc.overrides.has_value()) {
            apply_components(e, *entity_desc.overrides);
        }
    }

    return doc;
}

Result<SceneDocument> load_scene_file(World& world,
                                      const std::filesystem::path& scene_path) {
    std::ifstream file(scene_path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open scene file: " + scene_path.string());
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return load_scene_json(world, text);
}

bool is_user_scene_entity(flecs::entity e) {
    if (!e.is_alive() || !e.is_valid()) return false;
    if (e.id() == flecs::Wildcard || e.id() == flecs::Any || e.id() == flecs::This) {
        return false;
    }
    if (e.has<EcsComponent>() || e.has(EcsModule) || e.has(EcsPrefab) ||
        e.has<EcsMember>() || e.has(flecs::Observer) ||
        e.has(flecs::System) || e.has(flecs::Pipeline)) {
        return false;
    }
    const char* name_cstr = e.name();
    if (!name_cstr || name_cstr[0] == '\0') return false;
    const std::string_view name_sv{name_cstr};
    if (name_sv == "yr" || name_sv == "flecs" || name_sv == "core" ||
        name_sv == "*" || name_sv == "_" ||
        name_sv.starts_with("flecs.") || name_sv.starts_with("yr.") ||
        name_sv.starts_with("$")) {
        return false;
    }
    for (flecs::entity p = e.parent(); p.is_valid(); p = p.parent()) {
        if (p.has(EcsModule)) {
            return false;
        }
        const char* pn = p.name();
        if (pn) {
            const std::string_view psv{pn};
            if (psv == "flecs" || psv == "yr" || psv == "core") {
                return false;
            }
        }
    }
    return true;
}

Result<std::string> save_scene_json(const World& world, const SceneSettings& settings) {
    SceneDocument doc{
        .schema = "../../schemas/yun.scene.schema.json",
        .version = "1.0",
        .settings = settings,
        .entities = {},
    };

    world.raw().each([&](flecs::entity e) {
        if (!is_user_scene_entity(e)) return;
        const std::string_view name_sv{e.name()};

        bool has_tr = e.has<Transform>();
        bool has_cam = e.has<Camera>();
        bool has_mesh = e.has<MeshRenderer>();
        bool has_dir_light = e.has<DirectionalLight>();
        bool has_point_light = e.has<PointLight>();
        bool has_name = e.has<Name>();

        SceneEntityDesc desc;
        desc.id = std::string(name_sv);

        if (has_name) {
            const auto& n = e.get<Name>();
            if (!n.value.empty()) {
                desc.name = n.value;
            }
        }

        auto parent = e.target(flecs::ChildOf);
        if (parent.is_valid() && parent != flecs::entity::null()) {
            const char* pname = parent.name();
            if (pname && pname[0] != '\0' && !std::string_view(pname).starts_with("flecs")) {
                desc.parent = pname;
            }
        }

        auto prefab = e.target(flecs::IsA);
        if (prefab.is_valid() && prefab != flecs::entity::null()) {
            const char* prname = prefab.name();
            if (prname && prname[0] != '\0') {
                desc.prefab = prname;
            }
        }

        SceneComponents sc;
        bool has_comps = false;
        if (has_tr) {
            sc.transform = e.get<Transform>();
            has_comps = true;
        }
        if (has_cam) {
            sc.camera = e.get<Camera>();
            has_comps = true;
        }
        if (has_mesh) {
            sc.mesh_renderer = e.get<MeshRenderer>();
            has_comps = true;
        }
        if (has_dir_light) {
            sc.directional_light = e.get<DirectionalLight>();
            has_comps = true;
        }
        if (has_point_light) {
            sc.point_light = e.get<PointLight>();
            has_comps = true;
        }

        if (has_comps) {
            desc.components = sc;
        }

        doc.entities.push_back(std::move(desc));
    });

    std::string json_str;
    auto ec = glz::write<glz::opts{.prettify = true}>(doc, json_str);
    if (ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to serialize scene to JSON",
                          glz::format_error(ec, json_str));
    }

    return json_str;
}

Result<void> save_scene_file(const World& world,
                             const std::filesystem::path& scene_path,
                             const SceneSettings& settings) {
    auto json_res = save_scene_json(world, settings);
    if (!json_res) {
        return std::unexpected(json_res.error());
    }

    if (scene_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(scene_path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create directories for: " + scene_path.string(),
                              ec.message());
        }
    }

    std::ofstream file(scene_path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError,
                          "Failed to open scene file for writing: " + scene_path.string());
    }

    file.write(json_res->data(), static_cast<std::streamsize>(json_res->size()));
    if (!file) {
        return make_error(ErrorCode::IoError,
                          "Failed to write scene file: " + scene_path.string());
    }

    return {};
}

Result<std::string> apply_scene_patch_json(std::string_view scene_json,
                                           std::string_view rfc6902_patch_json) {
    auto patched_res = glz::patch_json(scene_json, rfc6902_patch_json);
    if (!patched_res) {
        return make_error(ErrorCode::ParseError,
                          "Failed to apply RFC 6902 JSON patch",
                          glz::format_error(patched_res.error(), scene_json));
    }

    SceneDocument doc;
    auto ec = glz::read_json(doc, *patched_res);
    if (ec) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Patched JSON does not conform to SceneDocument schema",
                          glz::format_error(ec, *patched_res));
    }

    if (doc.version != "1.0") {
        return make_error(ErrorCode::SchemaValidationError,
                          "Patched scene has invalid version: " + doc.version);
    }

    std::unordered_set<std::string> seen_ids;
    for (const auto& entity_desc : doc.entities) {
        if (entity_desc.id.empty()) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Patched scene contains entity with empty id");
        }
        if (!seen_ids.insert(entity_desc.id).second) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Patched scene contains duplicate entity id: " + entity_desc.id);
        }
    }

    return *patched_res;
}

struct InspectionDocument {
    std::vector<SceneEntityDesc> entities;
};

Result<std::string> inspect_world_json(const World& world, std::string_view query_filter) {
    std::string lower_filter = to_lower_copy(query_filter);
    std::vector<SceneEntityDesc> matched;

    world.raw().each([&](flecs::entity e) {
        if (!is_user_scene_entity(e)) return;
        const std::string_view name_sv{e.name()};

        bool has_tr = e.has<Transform>();
        bool has_cam = e.has<Camera>();
        bool has_mesh = e.has<MeshRenderer>();
        bool has_dir_light = e.has<DirectionalLight>();
        bool has_point_light = e.has<PointLight>();
        bool has_name = e.has<Name>();

        if (!lower_filter.empty()) {
            std::string lower_id = to_lower_copy(name_sv);
            std::string lower_name;
            if (has_name) {
                const auto& n = e.get<Name>();
                if (!n.value.empty()) {
                    lower_name = to_lower_copy(n.value);
                }
            }

            bool matches = (lower_id.find(lower_filter) != std::string::npos) ||
                           (!lower_name.empty() && lower_name.find(lower_filter) != std::string::npos);

            if (!matches && has_tr && std::string_view("transform").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_cam && std::string_view("camera").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_mesh && std::string_view("meshrenderer").find(lower_filter) != std::string_view::npos) {
                matches = true;
            }
            if (!matches && has_dir_light && (std::string_view("directionallight").find(lower_filter) != std::string_view::npos || std::string_view("light").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }
            if (!matches && has_point_light && (std::string_view("pointlight").find(lower_filter) != std::string_view::npos || std::string_view("light").find(lower_filter) != std::string_view::npos)) {
                matches = true;
            }

            if (!matches) {
                return;
            }
        }

        SceneEntityDesc desc;
        desc.id = std::string(name_sv);

        if (has_name) {
            const auto& n = e.get<Name>();
            if (!n.value.empty()) {
                desc.name = n.value;
            }
        }

        auto parent = e.target(flecs::ChildOf);
        if (parent.is_valid() && parent != flecs::entity::null()) {
            const char* pname = parent.name();
            if (pname && pname[0] != '\0' && !std::string_view(pname).starts_with("flecs")) {
                desc.parent = pname;
            }
        }

        auto prefab = e.target(flecs::IsA);
        if (prefab.is_valid() && prefab != flecs::entity::null()) {
            const char* prname = prefab.name();
            if (prname && prname[0] != '\0') {
                desc.prefab = prname;
            }
        }

        SceneComponents sc;
        bool has_comps = false;
        if (has_tr) {
            sc.transform = e.get<Transform>();
            has_comps = true;
        }
        if (has_cam) {
            sc.camera = e.get<Camera>();
            has_comps = true;
        }
        if (has_mesh) {
            sc.mesh_renderer = e.get<MeshRenderer>();
            has_comps = true;
        }
        if (has_dir_light) {
            sc.directional_light = e.get<DirectionalLight>();
            has_comps = true;
        }
        if (has_point_light) {
            sc.point_light = e.get<PointLight>();
            has_comps = true;
        }

        if (has_comps) {
            desc.components = sc;
        }

        matched.push_back(std::move(desc));
    });

    InspectionDocument report{
        .entities = std::move(matched),
    };

    std::string json_str;
    auto ec = glz::write<glz::opts{.prettify = true}>(report, json_str);
    if (ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to serialize inspection JSON",
                          glz::format_error(ec, json_str));
    }

    return json_str;
}

} // namespace yr::ecs

template <>
struct glz::meta<yr::ecs::InspectionDocument> {
    using T = yr::ecs::InspectionDocument;
    static constexpr auto value = glz::object("entities", &T::entities);
};
