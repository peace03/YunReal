#include "yunreal/prefab/prefab_registry.hpp"
#include "yunreal/prefab/schema_validator.hpp"

#include <algorithm>
#include <charconv>
#include <exception>
#include <glaze/glaze.hpp>
#include <glaze/json/patch.hpp>
#include <unordered_set>

namespace yr::prefab {

namespace detail {

struct SyncCounts {
    u32 updated = 0;
    u32 spawned = 0;
    u32 removed = 0;
};

[[nodiscard]] Result<SyncCounts> sync_resolved_entities_to_world(
    ecs::World& world,
    const std::vector<ResolvedPrefabEntity>& resolved,
    std::vector<std::string>& previously_spawned,
    std::unordered_map<std::string, u64>& entity_handles);

} // namespace detail

namespace {

using Json = glz::generic_json<glz::num_mode::u64>;
using JsonObject = Json::object_t;
using JsonArray = Json::array_t;

[[nodiscard]] std::string escape_pointer_token(std::string_view token) {
    std::string out;
    out.reserve(token.size());
    for (const char ch : token) {
        if (ch == '~') {
            out.append("~0");
        } else if (ch == '/') {
            out.append("~1");
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

[[nodiscard]] Result<std::vector<std::string>> split_json_pointer(std::string_view pointer) {
    if (!is_valid_json_pointer(pointer)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Invalid RFC 6901 JSON Pointer: '" + std::string(pointer) + "'");
    }
    std::vector<std::string> tokens;
    usize pos = 1u;
    while (pos <= pointer.size()) {
        const usize slash = pointer.find('/', pos);
        const std::string_view raw =
            (slash == std::string_view::npos) ? pointer.substr(pos) : pointer.substr(pos, slash - pos);
        std::string decoded;
        decoded.reserve(raw.size());
        for (usize i = 0; i < raw.size(); ++i) {
            if (raw[i] == '~' && i + 1u < raw.size()) {
                decoded.push_back(raw[i + 1u] == '1' ? '/' : '~');
                ++i;
            } else {
                decoded.push_back(raw[i]);
            }
        }
        tokens.push_back(std::move(decoded));
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1u;
    }
    return tokens;
}

[[nodiscard]] bool parse_array_index(std::string_view token, usize& out_idx) noexcept {
    if (token.empty()) {
        return false;
    }
    usize value = 0;
    const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (ec != std::errc{} || ptr != token.data() + token.size()) {
        return false;
    }
    out_idx = value;
    return true;
}

[[nodiscard]] Result<Json> parse_json_any(std::string_view text, std::string_view label) {
    Json val;
    if (auto ec = glz::read_json(val, text); ec) {
        return make_error(ErrorCode::ParseError,
                          "Invalid JSON for " + std::string(label) + ": " +
                              glz::format_error(ec, text));
    }
    return val;
}

[[nodiscard]] Result<std::string> write_json_any(const Json& val) {
    std::string out;
    if (auto ec = glz::write_json(val, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize JSON value.");
    }
    return out;
}

[[nodiscard]] Result<Json> apply_pointer_to_json(Json root,
                                                 std::string_view property_path,
                                                 std::string_view op,
                                                 std::string_view value_json) {
    auto tokens_res = split_json_pointer(property_path);
    if (!tokens_res) {
        return std::unexpected(tokens_res.error());
    }
    const auto& tokens = *tokens_res;
    if (tokens.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Empty JSON pointer.");
    }

    Json new_val;
    if (op != "remove") {
        auto parsed = parse_json_any(value_json, "override value");
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        new_val = std::move(*parsed);
    }

    Json* cur = &root;
    for (usize i = 0; i + 1u < tokens.size(); ++i) {
        const std::string& tok = tokens[i];
        if (cur->is_object()) {
            auto& obj = cur->get_object();
            auto it = obj.find(tok);
            if (it == obj.end()) {
                if (op == "remove") {
                    return root; // Removing missing intermediate path is a no-op.
                }
                Json child;
                child.data = JsonObject{};
                it = obj.emplace(tok, std::move(child)).first;
            }
            cur = &it->second;
        } else if (cur->is_array()) {
            usize idx = 0;
            if (!parse_array_index(tok, idx) || idx >= cur->get_array().size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Array index out of range in pointer: " + std::string(property_path));
            }
            cur = &cur->get_array()[idx];
        } else {
            return make_error(ErrorCode::InvalidArgument,
                              "Cannot traverse non-container along pointer: " + std::string(property_path));
        }
    }

    const std::string& leaf = tokens.back();
    if (cur->is_object()) {
        auto& obj = cur->get_object();
        if (op == "remove") {
            obj.erase(leaf);
        } else {
            obj[leaf] = std::move(new_val);
        }
        return root;
    }
    if (cur->is_array()) {
        auto& arr = cur->get_array();
        if (leaf == "-" && op == "add") {
            arr.push_back(std::move(new_val));
            return root;
        }
        usize idx = 0;
        if (!parse_array_index(leaf, idx)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Invalid array index at leaf of pointer: " + std::string(property_path));
        }
        if (op == "remove") {
            if (idx >= arr.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Array index out of range on remove: " + std::string(property_path));
            }
            arr.erase(arr.begin() + static_cast<std::ptrdiff_t>(idx));
        } else if (op == "add" && idx == arr.size()) {
            arr.push_back(std::move(new_val));
        } else if (idx < arr.size()) {
            arr[idx] = std::move(new_val);
        } else {
            return make_error(ErrorCode::InvalidArgument,
                              "Array index out of range: " + std::string(property_path));
        }
        return root;
    }
    return make_error(ErrorCode::InvalidArgument,
                      "Leaf parent is not an object or array: " + std::string(property_path));
}

[[nodiscard]] bool json_values_equal(const Json& a, const Json& b) noexcept {
    if (a.is_number() && b.is_number()) {
        return a.as<double>() == b.as<double>();
    }
    if (a.is_object() && b.is_object()) {
        const auto& ao = a.get_object();
        const auto& bo = b.get_object();
        if (ao.size() != bo.size()) return false;
        for (const auto& [k, v] : ao) {
            const auto it = bo.find(k);
            if (it == bo.end() || !json_values_equal(v, it->second)) return false;
        }
        return true;
    }
    if (a.is_array() && b.is_array()) {
        const auto& aa = a.get_array();
        const auto& ba = b.get_array();
        if (aa.size() != ba.size()) return false;
        for (usize i = 0; i < aa.size(); ++i) {
            if (!json_values_equal(aa[i], ba[i])) return false;
        }
        return true;
    }
    return glz::equal(a, b);
}

void diff_json_recursive(const Json& base,
                         const Json& edited,
                         const std::string& current_path,
                         std::string_view target_node_path,
                         std::vector<PropertyOverride>& out) {
    if (json_values_equal(base, edited)) {
        return;
    }
    if (base.is_object() && edited.is_object()) {
        const auto& b_obj = base.get_object();
        const auto& e_obj = edited.get_object();
        for (const auto& [k, e_val] : e_obj) {
            const std::string child_path = current_path + "/" + escape_pointer_token(k);
            auto it = b_obj.find(k);
            if (it == b_obj.end()) {
                if (auto text = write_json_any(e_val)) {
                    out.push_back(PropertyOverride{
                        .target_node_path = std::string(target_node_path),
                        .property_path = child_path,
                        .op = "add",
                        .value_json = std::move(*text),
                    });
                }
            } else {
                diff_json_recursive(it->second, e_val, child_path, target_node_path, out);
            }
        }
        for (const auto& [k, b_val] : b_obj) {
            (void)b_val;
            if (!e_obj.contains(k)) {
                out.push_back(PropertyOverride{
                    .target_node_path = std::string(target_node_path),
                    .property_path = current_path + "/" + escape_pointer_token(k),
                    .op = "remove",
                    .value_json = "null",
                });
            }
        }
        return;
    }
    if (base.is_array() && edited.is_array() && base.get_array().size() == edited.get_array().size()) {
        const auto& b_arr = base.get_array();
        const auto& e_arr = edited.get_array();
        for (usize i = 0; i < b_arr.size(); ++i) {
            diff_json_recursive(b_arr[i], e_arr[i], current_path + "/" + std::to_string(i),
                                target_node_path, out);
        }
        return;
    }
    if (!current_path.empty()) {
        if (auto text = write_json_any(edited)) {
            out.push_back(PropertyOverride{
                .target_node_path = std::string(target_node_path),
                .property_path = current_path,
                .op = "replace",
                .value_json = std::move(*text),
            });
        }
    }
}

[[nodiscard]] std::string join_node_path(std::string_view prefix, std::string_view leaf) {
    if (prefix.empty()) return std::string(leaf);
    if (leaf.empty()) return std::string(prefix);
    return std::string(prefix) + "/" + std::string(leaf);
}

[[nodiscard]] Result<std::string> merge_components_json(std::string_view base_json,
                                                        std::string_view overlay_json) {
    auto base = parse_json_any(base_json.empty() ? "{}" : base_json, "base components");
    if (!base) return std::unexpected(base.error());
    auto over = parse_json_any(overlay_json.empty() ? "{}" : overlay_json, "overlay components");
    if (!over) return std::unexpected(over.error());
    if (!base->is_object() || !over->is_object()) {
        return make_error(ErrorCode::SchemaValidationError, "Components JSON must be an object.");
    }
    // Shallow-by-component recursive object merge (arrays replace as whole).
    auto merge_rec = [](auto&& self, Json& dst, const Json& src) -> void {
        if (dst.is_object() && src.is_object()) {
            auto& d_obj = dst.get_object();
            for (const auto& [k, v] : src.get_object()) {
                auto it = d_obj.find(k);
                if (it != d_obj.end() && it->second.is_object() && v.is_object()) {
                    self(self, it->second, v);
                } else {
                    d_obj[k] = v;
                }
            }
        } else {
            dst = src;
        }
    };
    merge_rec(merge_rec, *base, *over);
    return write_json_any(*base);
}

} // namespace

// Internal per-registry flecs handle cache kept outside the header via a tiny local map keyed by
// (registry pointer, entity_id) — wait: better to keep zero global state! We use an instance-local
// helper map inside sync_instance_to_world / remove_instance via entity lookup.

void PrefabRegistry::clear() noexcept {
    prefab_order_.clear();
    prefabs_.clear();
    instance_order_.clear();
    instances_.clear();
    spawned_entities_.clear();
    entity_owners_.clear();
}

bool PrefabRegistry::depends_on_prefab(std::string_view root_guid,
                                       std::string_view target_guid,
                                       u32 depth) const {
    if (root_guid.empty() || target_guid.empty() || depth > kMaxPrefabNestingDepth) {
        return false;
    }
    if (root_guid == target_guid) {
        return true;
    }
    const auto it = prefabs_.find(std::string(root_guid));
    if (it == prefabs_.end()) {
        return false;
    }
    const PrefabAsset& asset = it->second;
    if (!asset.base_prefab_guid.empty() &&
        depends_on_prefab(asset.base_prefab_guid, target_guid, depth + 1u)) {
        return true;
    }
    for (const auto& node : asset.nodes) {
        if (!node.nested_prefab_guid.empty() &&
            depends_on_prefab(node.nested_prefab_guid, target_guid, depth + 1u)) {
            return true;
        }
    }
    return false;
}

Result<void> PrefabRegistry::check_prefab_cycles(const PrefabAsset& candidate) const {
    if (!candidate.base_prefab_guid.empty()) {
        if (candidate.base_prefab_guid == candidate.guid ||
            depends_on_prefab(candidate.base_prefab_guid, candidate.guid)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Cycle detected in base_prefab_guid for prefab: " + candidate.guid);
        }
    }
    for (const auto& node : candidate.nodes) {
        if (!node.nested_prefab_guid.empty()) {
            if (node.nested_prefab_guid == candidate.guid ||
                depends_on_prefab(node.nested_prefab_guid, candidate.guid)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Cycle detected in nested_prefab_guid for prefab: " + candidate.guid);
            }
        }
    }
    return {};
}

Result<void> PrefabRegistry::register_prefab(PrefabAsset asset) {
    const ValidationReport rep = validate_prefab_asset(asset);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid PrefabAsset (" + rep.errors.front().path + "): " +
                              rep.errors.front().message);
    }
    if (auto cyc = check_prefab_cycles(asset); !cyc) {
        return cyc;
    }
    const std::string key = asset.guid;
    const bool is_new = !prefabs_.contains(key);
    prefabs_[key] = std::move(asset);
    if (is_new) {
        prefab_order_.push_back(key);
    }
    return {};
}

bool PrefabRegistry::unregister_prefab(std::string_view prefab_guid) {
    const std::string key(prefab_guid);
    if (prefabs_.erase(key) == 0u) {
        return false;
    }
    std::erase(prefab_order_, key);
    return true;
}

const PrefabAsset* PrefabRegistry::find_prefab(std::string_view prefab_guid) const noexcept {
    const auto it = prefabs_.find(std::string(prefab_guid));
    return (it == prefabs_.end()) ? nullptr : &it->second;
}

std::vector<const PrefabAsset*> PrefabRegistry::list_prefabs() const {
    std::vector<const PrefabAsset*> out;
    out.reserve(prefab_order_.size());
    for (const auto& k : prefab_order_) {
        if (const auto it = prefabs_.find(k); it != prefabs_.end()) {
            out.push_back(&it->second);
        }
    }
    return out;
}

Result<void> PrefabRegistry::register_instance(PrefabInstanceDesc instance) {
    const ValidationReport rep = validate_prefab_instance(instance);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Invalid PrefabInstanceDesc (" + rep.errors.front().path + "): " +
                              rep.errors.front().message);
    }
    if (!prefabs_.contains(instance.source_prefab_guid)) {
        return make_error(ErrorCode::NotFound,
                          "Source prefab not registered: " + instance.source_prefab_guid);
    }
    const std::string key = instance.instance_guid;
    const bool is_new = !instances_.contains(key);
    instances_[key] = std::move(instance);
    if (is_new) {
        instance_order_.push_back(key);
    }
    return {};
}

bool PrefabRegistry::remove_instance(std::string_view instance_guid, ecs::World* world) {
    const std::string key(instance_guid);
    if (instances_.erase(key) == 0u) {
        return false;
    }
    std::erase(instance_order_, key);
    if (auto it = spawned_entities_.find(key); it != spawned_entities_.end()) {
        if (world != nullptr) {
            for (usize i = it->second.size(); i > 0u; --i) {
                const std::string& eid = it->second[i - 1u];
                if (flecs::entity e = world->raw().lookup(eid.c_str()); e.is_valid() && e.is_alive()) {
                    e.destruct();
                } else {
                    world->raw().each([&](flecs::entity cand) {
                        const char* nm = cand.name().c_str();
                        if (nm && std::string_view(nm) == eid && cand.is_alive()) {
                            cand.destruct();
                        }
                    });
                }
            }
        }
        for (const auto& eid : it->second) {
            entity_owners_.erase(eid);
        }
        spawned_entities_.erase(it);
    }
    return true;
}

const PrefabInstanceDesc* PrefabRegistry::find_instance(std::string_view instance_guid) const noexcept {
    const auto it = instances_.find(std::string(instance_guid));
    return (it == instances_.end()) ? nullptr : &it->second;
}

const PrefabInstanceDesc* PrefabRegistry::find_instance_by_entity(std::string_view entity_id) const noexcept {
    if (const auto own = entity_owners_.find(std::string(entity_id)); own != entity_owners_.end()) {
        return find_instance(own->second.instance_guid);
    }
    for (const auto& k : instance_order_) {
        const auto it = instances_.find(k);
        if (it != instances_.end() && it->second.entity_id == entity_id) {
            return &it->second;
        }
    }
    return nullptr;
}

std::vector<const PrefabInstanceDesc*> PrefabRegistry::list_instances() const {
    std::vector<const PrefabInstanceDesc*> out;
    out.reserve(instance_order_.size());
    for (const auto& k : instance_order_) {
        if (const auto it = instances_.find(k); it != instances_.end()) {
            out.push_back(&it->second);
        }
    }
    return out;
}

Result<std::vector<ResolvedPrefabEntity>> PrefabRegistry::resolve_instance(
    const PrefabInstanceDesc& instance) const {
    if (!prefabs_.contains(instance.source_prefab_guid)) {
        return make_error(ErrorCode::NotFound,
                          "Source prefab not registered: " + instance.source_prefab_guid);
    }

    // Helper: flattens a prefab (with base_prefab_guid inheritance + nested_prefab_guid expansion).
    struct FlatNode {
        std::string target_node_path;
        std::string parent_node_path;
        std::string source_prefab_guid;
        std::string name;
        std::string components_json = "{}";
        std::vector<std::string> tags;
        bool is_root = false;
    };

    auto resolve_asset_nodes = [&](auto&& self,
                                   const std::string& prefab_guid,
                                   u32 depth) -> Result<std::vector<PrefabNode>> {
        if (depth > kMaxPrefabNestingDepth) {
            return make_error(ErrorCode::InvalidArgument, "Maximum prefab nesting depth exceeded.");
        }
        const auto it = prefabs_.find(prefab_guid);
        if (it == prefabs_.end()) {
            return make_error(ErrorCode::NotFound, "Referenced prefab not found: " + prefab_guid);
        }
        const PrefabAsset& asset = it->second;
        std::vector<PrefabNode> merged;
        if (!asset.base_prefab_guid.empty()) {
            auto base_nodes = self(self, asset.base_prefab_guid, depth + 1u);
            if (!base_nodes) return std::unexpected(base_nodes.error());
            merged = std::move(*base_nodes);
        }
        for (const auto& node : asset.nodes) {
            auto existing = std::ranges::find(merged, node.node_guid, &PrefabNode::node_guid);
            if (existing == merged.end()) {
                merged.push_back(node);
            } else {
                existing->name = node.name;
                if (!node.parent_node_guid.empty()) existing->parent_node_guid = node.parent_node_guid;
                if (!node.nested_prefab_guid.empty()) existing->nested_prefab_guid = node.nested_prefab_guid;
                auto comb = merge_components_json(existing->components_json, node.components_json);
                if (!comb) return std::unexpected(comb.error());
                existing->components_json = std::move(*comb);
                for (const auto& ov : node.nested_overrides) {
                    existing->nested_overrides.push_back(ov);
                }
                for (const auto& tag : node.tags) {
                    if (std::ranges::find(existing->tags, tag) == existing->tags.end()) {
                        existing->tags.push_back(tag);
                    }
                }
            }
        }
        return merged;
    };

    std::vector<FlatNode> flat;
    auto expand_prefab = [&](auto&& self,
                             const std::string& prefab_guid,
                             const std::string& path_prefix,
                             const std::string& mount_parent_path,
                             bool is_outer_root,
                             u32 depth) -> Result<void> {
        if (depth > kMaxPrefabNestingDepth) {
            return make_error(ErrorCode::InvalidArgument, "Maximum prefab nesting depth exceeded.");
        }
        auto nodes_res = resolve_asset_nodes(resolve_asset_nodes, prefab_guid, depth);
        if (!nodes_res) return std::unexpected(nodes_res.error());
        const auto& nodes = *nodes_res;
        if (nodes.empty()) {
            return make_error(ErrorCode::SchemaValidationError, "Prefab has no nodes: " + prefab_guid);
        }

        const std::string& root_guid = nodes.front().node_guid;
        for (usize i = 0; i < nodes.size(); ++i) {
            const PrefabNode& n = nodes[i];
            const bool is_local_root = (i == 0u);
            const std::string node_path =
                is_local_root ? path_prefix : join_node_path(path_prefix, n.node_guid);

            std::string parent_path;
            if (is_local_root) {
                parent_path = mount_parent_path;
            } else if (n.parent_node_guid.empty() || n.parent_node_guid == root_guid) {
                parent_path = path_prefix;
            } else {
                parent_path = join_node_path(path_prefix, n.parent_node_guid);
            }

            if (!n.nested_prefab_guid.empty()) {
                const usize before_size = flat.size();
                if (auto r = self(self, n.nested_prefab_guid, node_path, parent_path, false, depth + 1u); !r) {
                    return r;
                }
                // Merge outer node's components onto the nested prefab's root node.
                if (before_size < flat.size()) {
                    if (!n.name.empty()) {
                        flat[before_size].name = n.name;
                    }
                    if (!n.components_json.empty() && n.components_json != "{}") {
                        auto comb = merge_components_json(flat[before_size].components_json, n.components_json);
                        if (!comb) return std::unexpected(comb.error());
                        flat[before_size].components_json = std::move(*comb);
                    }
                }
                // Apply sparse nested_overrides declared by this parent prefab node.
                for (const auto& nov : n.nested_overrides) {
                    const std::string full_target = join_node_path(node_path, nov.target_node_path);
                    for (usize k = before_size; k < flat.size(); ++k) {
                        if (flat[k].target_node_path == full_target) {
                            auto patched = apply_json_pointer(flat[k].components_json,
                                                              nov.property_path, nov.op, nov.value_json);
                            if (!patched) return std::unexpected(patched.error());
                            flat[k].components_json = std::move(*patched);
                            break;
                        }
                    }
                }
            } else {
                flat.push_back(FlatNode{
                    .target_node_path = node_path,
                    .parent_node_path = parent_path,
                    .source_prefab_guid = prefab_guid,
                    .name = n.name,
                    .components_json = n.components_json,
                    .tags = n.tags,
                    .is_root = is_outer_root && is_local_root,
                });
            }
        }
        return {};
    };

    if (auto r = expand_prefab(expand_prefab, instance.source_prefab_guid, "", "", true, 0u); !r) {
        return std::unexpected(r.error());
    }

    // Append instance-only added nodes.
    for (const auto& added : instance.added_nodes) {
        flat.push_back(FlatNode{
            .target_node_path = added.node_guid,
            .parent_node_path = added.parent_node_guid,
            .source_prefab_guid = instance.source_prefab_guid,
            .name = added.name,
            .components_json = added.components_json,
            .tags = added.tags,
            .is_root = false,
        });
    }

    // Drop suppressed node paths (and their descendants).
    if (!instance.removed_node_paths.empty()) {
        std::erase_if(flat, [&](const FlatNode& fn) {
            if (fn.is_root) return false;
            for (const auto& rem : instance.removed_node_paths) {
                if (fn.target_node_path == rem ||
                    (fn.target_node_path.size() > rem.size() &&
                     fn.target_node_path.starts_with(rem) &&
                     fn.target_node_path[rem.size()] == '/')) {
                    return true;
                }
            }
            return false;
        });
    }

    // Build output entities and apply instance sparse overrides.
    std::vector<ResolvedPrefabEntity> out;
    out.reserve(flat.size());
    std::unordered_map<std::string, usize> index_by_path;
    index_by_path.reserve(flat.size());

    for (const auto& fn : flat) {
        const std::string entity_id = derive_stable_entity_id(instance.entity_id, fn.target_node_path);
        const std::string parent_eid =
            fn.is_root ? instance.parent_entity_id
                       : derive_stable_entity_id(instance.entity_id, fn.parent_node_path);
        const StableGuid stable_guid = derive_stable_entity_guid(instance.instance_guid, fn.target_node_path);
        index_by_path[fn.target_node_path] = out.size();
        out.push_back(ResolvedPrefabEntity{
            .entity_id = entity_id,
            .stable_guid_hex = format_guid_hex(stable_guid),
            .parent_entity_id = parent_eid,
            .target_node_path = fn.target_node_path,
            .source_prefab_guid = fn.source_prefab_guid,
            .name = fn.name,
            .components_json = fn.components_json,
            .tags = fn.tags,
        });
    }

    for (const auto& ov : instance.overrides) {
        auto it = index_by_path.find(ov.target_node_path);
        if (it == index_by_path.end()) {
            return make_error(ErrorCode::NotFound,
                              "Sparse override targets unknown node_path '" + ov.target_node_path +
                                  "' on instance '" + instance.instance_guid + "'");
        }
        ResolvedPrefabEntity& ent = out[it->second];
        auto patched = apply_json_pointer(ent.components_json, ov.property_path, ov.op, ov.value_json);
        if (!patched) {
            return std::unexpected(patched.error());
        }
        ent.components_json = std::move(*patched);
        if (std::ranges::find(ent.overridden_paths, ov.property_path) == ent.overridden_paths.end()) {
            ent.overridden_paths.push_back(ov.property_path);
        }
    }

    return out;
}

Result<std::vector<ResolvedPrefabEntity>> PrefabRegistry::resolve_instance_by_guid(
    std::string_view instance_guid) const {
    const PrefabInstanceDesc* inst = find_instance(instance_guid);
    if (!inst) {
        return make_error(ErrorCode::NotFound, "Prefab instance not found: " + std::string(instance_guid));
    }
    return resolve_instance(*inst);
}

Result<std::string> PrefabRegistry::resolve_source_node_components(
    std::string_view source_prefab_guid,
    std::string_view target_node_path) const {
    PrefabInstanceDesc probe{};
    probe.instance_guid = "__probe__";
    probe.source_prefab_guid = std::string(source_prefab_guid);
    probe.entity_id = "__probe__";
    auto resolved = resolve_instance(probe);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    for (const auto& ent : *resolved) {
        if (ent.target_node_path == target_node_path) {
            return ent.components_json;
        }
    }
    return make_error(ErrorCode::NotFound,
                      "Node path '" + std::string(target_node_path) + "' not found in prefab '" +
                          std::string(source_prefab_guid) + "'");
}

Result<std::vector<ResolvedPrefabEntity>> PrefabRegistry::sync_instance_to_world(
    std::string_view instance_guid,
    ecs::World& world) {
    const PrefabInstanceDesc* inst = find_instance(instance_guid);
    if (!inst) {
        return make_error(ErrorCode::NotFound, "Prefab instance not found: " + std::string(instance_guid));
    }
    auto resolved = resolve_instance(*inst);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const std::string key(instance_guid);
    auto& spawned = spawned_entities_[key];
    // Rebuild reverse ownership map cleanly for this instance.
    for (const auto& old_id : spawned) {
        entity_owners_.erase(old_id);
    }
    std::unordered_map<std::string, u64> transient_handles;
    auto counts = detail::sync_resolved_entities_to_world(world, *resolved, spawned, transient_handles);
    if (!counts) {
        return std::unexpected(counts.error());
    }
    for (const auto& ent : *resolved) {
        entity_owners_[ent.entity_id] = EntityOwnership{
            .instance_guid = inst->instance_guid,
            .source_prefab_guid = ent.source_prefab_guid,
            .target_node_path = ent.target_node_path,
            .stable_guid_hex = ent.stable_guid_hex,
        };
    }
    return resolved;
}

Result<std::vector<ResolvedPrefabEntity>> PrefabRegistry::instantiate_into_world(
    PrefabInstanceDesc instance,
    ecs::World& world) {
    const std::string guid = instance.instance_guid;
    if (auto r = register_instance(std::move(instance)); !r) {
        return std::unexpected(r.error());
    }
    return sync_instance_to_world(guid, world);
}

Result<std::string> PrefabRegistry::set_instance_override(
    std::string_view instance_guid,
    std::string_view target_node_path,
    std::string_view property_path,
    std::string_view value_json,
    ecs::World* world,
    std::string_view op) {
    if (!is_valid_json_pointer(property_path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Invalid property_path: " + std::string(property_path));
    }
    auto it = instances_.find(std::string(instance_guid));
    if (it == instances_.end()) {
        return make_error(ErrorCode::NotFound, "Prefab instance not found: " + std::string(instance_guid));
    }
    PrefabInstanceDesc& inst = it->second;

    // Capture previous effective value before mutation (for Undo/Redo).
    std::string before_json = "null";
    if (auto cur_resolved = resolve_instance(inst)) {
        for (const auto& ent : *cur_resolved) {
            if (ent.target_node_path == target_node_path) {
                if (auto prev = get_json_pointer(ent.components_json, property_path)) {
                    before_json = *prev;
                }
                break;
            }
        }
    }

    // Compare against source value: if identical, prune override to stay strictly sparse.
    bool matches_source = false;
    if (op != "remove") {
        if (auto base_comp = resolve_source_node_components(inst.source_prefab_guid, target_node_path)) {
            if (auto base_val_str = get_json_pointer(*base_comp, property_path)) {
                auto base_j = parse_json_any(*base_val_str, "base");
                auto next_j = parse_json_any(value_json, "next");
                if (base_j && next_j && json_values_equal(*base_j, *next_j)) {
                    matches_source = true;
                }
            }
        }
    }

    auto existing = std::ranges::find_if(inst.overrides, [&](const PropertyOverride& ov) {
        return ov.target_node_path == target_node_path && ov.property_path == property_path;
    });

    if (matches_source) {
        if (existing != inst.overrides.end()) {
            inst.overrides.erase(existing);
        }
    } else if (existing != inst.overrides.end()) {
        existing->op = std::string(op);
        existing->value_json = std::string(value_json);
    } else {
        inst.overrides.push_back(PropertyOverride{
            .target_node_path = std::string(target_node_path),
            .property_path = std::string(property_path),
            .op = std::string(op),
            .value_json = std::string(value_json),
        });
    }

    // Validate resolution after edit (rolls back if invalid).
    if (auto check = resolve_instance(inst); !check) {
        return std::unexpected(check.error());
    }
    if (world != nullptr) {
        if (auto r = sync_instance_to_world(instance_guid, *world); !r) {
            return std::unexpected(r.error());
        }
    }
    return before_json;
}

Result<std::string> PrefabRegistry::revert_instance_override(
    std::string_view instance_guid,
    std::string_view target_node_path,
    std::string_view property_path,
    ecs::World* world) {
    auto it = instances_.find(std::string(instance_guid));
    if (it == instances_.end()) {
        return make_error(ErrorCode::NotFound, "Prefab instance not found: " + std::string(instance_guid));
    }
    PrefabInstanceDesc& inst = it->second;
    auto existing = std::ranges::find_if(inst.overrides, [&](const PropertyOverride& ov) {
        return ov.target_node_path == target_node_path && ov.property_path == property_path;
    });
    if (existing == inst.overrides.end()) {
        return make_error(ErrorCode::NotFound,
                          "Override not found on instance '" + std::string(instance_guid) +
                              "' at " + std::string(property_path));
    }
    const std::string prev_val = existing->value_json;
    inst.overrides.erase(existing);
    if (world != nullptr) {
        if (auto r = sync_instance_to_world(instance_guid, *world); !r) {
            return std::unexpected(r.error());
        }
    }
    return prev_val;
}

Result<PropagationReport> PrefabRegistry::edit_source_property(
    std::string_view prefab_guid,
    std::string_view node_guid,
    std::string_view property_path,
    std::string_view value_json,
    ecs::World* world,
    std::string* out_before_json) {
    auto it = prefabs_.find(std::string(prefab_guid));
    if (it == prefabs_.end()) {
        return make_error(ErrorCode::NotFound, "Prefab not found: " + std::string(prefab_guid));
    }
    PrefabAsset& asset = it->second;
    PrefabNode* target = nullptr;
    if (node_guid.empty()) {
        if (!asset.nodes.empty()) target = &asset.nodes.front();
    } else {
        for (auto& n : asset.nodes) {
            if (n.node_guid == node_guid) {
                target = &n;
                break;
            }
        }
    }
    if (!target) {
        return make_error(ErrorCode::NotFound,
                          "Node '" + std::string(node_guid) + "' not found in prefab '" +
                              std::string(prefab_guid) + "'");
    }

    if (out_before_json) {
        auto prev = get_json_pointer(target->components_json, property_path);
        *out_before_json = prev ? *prev : "null";
    }
    const std::string_view op = (value_json == "null") ? "remove" : "replace";
    auto updated = apply_json_pointer(target->components_json, property_path, op, value_json);
    if (!updated) {
        return std::unexpected(updated.error());
    }
    target->components_json = std::move(*updated);
    return propagate_source_edit(prefab_guid, world);
}

Result<PropagationReport> PrefabRegistry::propagate_source_edit(std::string_view prefab_guid,
                                                                ecs::World* world) {
    if (!prefabs_.contains(std::string(prefab_guid))) {
        return make_error(ErrorCode::NotFound, "Prefab not found: " + std::string(prefab_guid));
    }
    PropagationReport report{.source_prefab_guid = std::string(prefab_guid)};
    for (const auto& inst_guid : instance_order_) {
        const auto it = instances_.find(inst_guid);
        if (it == instances_.end()) continue;
        const PrefabInstanceDesc& inst = it->second;
        if (!depends_on_prefab(inst.source_prefab_guid, prefab_guid)) {
            continue;
        }
        report.affected_instances += 1u;
        report.affected_instance_guids.push_back(inst.instance_guid);
        report.preserved_overrides += static_cast<u32>(inst.overrides.size());

        if (world != nullptr) {
            const usize prev_count = spawned_entities_[inst.instance_guid].size();
            auto synced = sync_instance_to_world(inst.instance_guid, *world);
            if (!synced) return std::unexpected(synced.error());
            const usize next_count = synced->size();
            report.updated_entities += static_cast<u32>(next_count);
            if (next_count > prev_count) {
                report.spawned_entities += static_cast<u32>(next_count - prev_count);
            } else if (prev_count > next_count) {
                report.removed_entities += static_cast<u32>(prev_count - next_count);
            }
        } else {
            auto resolved = resolve_instance(inst);
            if (!resolved) return std::unexpected(resolved.error());
            report.updated_entities += static_cast<u32>(resolved->size());
        }
    }
    return report;
}

Result<PropagationReport> PrefabRegistry::apply_override_to_source(
    std::string_view instance_guid,
    std::string_view target_node_path,
    std::string_view property_path,
    ecs::World* world) {
    auto it = instances_.find(std::string(instance_guid));
    if (it == instances_.end()) {
        return make_error(ErrorCode::NotFound, "Prefab instance not found: " + std::string(instance_guid));
    }
    PrefabInstanceDesc& inst = it->second;
    auto ov_it = std::ranges::find_if(inst.overrides, [&](const PropertyOverride& ov) {
        return ov.target_node_path == target_node_path && ov.property_path == property_path;
    });
    if (ov_it == inst.overrides.end()) {
        return make_error(ErrorCode::NotFound, "Override not found on instance.");
    }
    const std::string value_json = ov_it->value_json;

    // Resolve which source prefab & local node_guid owns target_node_path.
    auto resolved = resolve_instance(inst);
    if (!resolved) return std::unexpected(resolved.error());
    std::string target_prefab_guid = inst.source_prefab_guid;
    std::string local_node_guid;
    for (const auto& ent : *resolved) {
        if (ent.target_node_path == target_node_path) {
            target_prefab_guid = ent.source_prefab_guid;
            const usize slash = target_node_path.rfind('/');
            local_node_guid = (slash == std::string_view::npos)
                                  ? std::string(target_node_path)
                                  : std::string(target_node_path.substr(slash + 1u));
            break;
        }
    }
    // Check if local_node_guid exists in target_prefab_guid; if not (e.g. nested root), use root node.
    if (const PrefabAsset* pa = find_prefab(target_prefab_guid)) {
        if (std::ranges::none_of(pa->nodes, [&](const PrefabNode& n) { return n.node_guid == local_node_guid; })) {
            local_node_guid.clear();
        }
    }

    inst.overrides.erase(ov_it);
    return edit_source_property(target_prefab_guid, local_node_guid, property_path, value_json, world);
}

Result<std::vector<PropertyOverride>> PrefabRegistry::diff_sparse_overrides(
    std::string_view target_node_path,
    std::string_view base_components_json,
    std::string_view edited_components_json) {
    try {
        auto base = parse_json_any(base_components_json.empty() ? "{}" : base_components_json, "base");
        if (!base) return std::unexpected(base.error());
        auto edited =
            parse_json_any(edited_components_json.empty() ? "{}" : edited_components_json, "edited");
        if (!edited) return std::unexpected(edited.error());

        std::vector<PropertyOverride> overrides;
        diff_json_recursive(*base, *edited, "", target_node_path, overrides);
        return overrides;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Exception diffing sparse overrides.", e.what());
    }
}

Result<std::string> PrefabRegistry::get_json_pointer(std::string_view components_json,
                                                     std::string_view property_path) {
    try {
        auto root = parse_json_any(components_json.empty() ? "{}" : components_json, "components");
        if (!root) return std::unexpected(root.error());
        auto tokens = split_json_pointer(property_path);
        if (!tokens) return std::unexpected(tokens.error());

        const Json* cur = &*root;
        for (const auto& tok : *tokens) {
            if (cur->is_object()) {
                const auto& obj = cur->get_object();
                const auto it = obj.find(tok);
                if (it == obj.end()) {
                    return make_error(ErrorCode::NotFound,
                                      "JSON pointer not found: " + std::string(property_path));
                }
                cur = &it->second;
            } else if (cur->is_array()) {
                usize idx = 0;
                if (!parse_array_index(tok, idx) || idx >= cur->get_array().size()) {
                    return make_error(ErrorCode::NotFound,
                                      "JSON pointer array index not found: " + std::string(property_path));
                }
                cur = &cur->get_array()[idx];
            } else {
                return make_error(ErrorCode::NotFound,
                                  "JSON pointer traverses scalar: " + std::string(property_path));
            }
        }
        return write_json_any(*cur);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Exception reading JSON pointer.", e.what());
    }
}

Result<std::string> PrefabRegistry::apply_json_pointer(std::string_view components_json,
                                                       std::string_view property_path,
                                                       std::string_view op,
                                                       std::string_view value_json) {
    try {
        auto root = parse_json_any(components_json.empty() ? "{}" : components_json, "components");
        if (!root) return std::unexpected(root.error());
        auto patched = apply_pointer_to_json(std::move(*root), property_path, op, value_json);
        if (!patched) return std::unexpected(patched.error());
        return write_json_any(*patched);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Exception applying JSON pointer.", e.what());
    }
}

Result<std::string> PrefabRegistry::export_library_json() const {
    PrefabLibraryBundle bundle{};
    bundle.schema = "https://yunreal.dev/schemas/yun.prefab.sparse.schema.json";
    bundle.kind = "prefab_library";
    bundle.version = std::string(kPrefabSchemaVersion);
    for (const auto& k : prefab_order_) {
        if (auto it = prefabs_.find(k); it != prefabs_.end()) {
            bundle.prefabs.push_back(it->second);
        }
    }
    for (const auto& k : instance_order_) {
        if (auto it = instances_.find(k); it != instances_.end()) {
            bundle.instances.push_back(it->second);
        }
    }
    std::string out;
    if (auto ec = glz::write_json(bundle, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize PrefabLibraryBundle.");
    }
    return out;
}

Result<void> PrefabRegistry::import_library_json(std::string_view json_text, ecs::World* world) {
    const ValidationReport rep = validate_prefab_json(json_text);
    if (!rep.valid || rep.document_kind != "prefab_library") {
        const std::string msg = rep.errors.empty() ? "Expected kind 'prefab_library'" : rep.errors.front().message;
        return make_error(ErrorCode::SchemaValidationError, "Invalid PrefabLibraryBundle: " + msg);
    }
    PrefabLibraryBundle bundle{};
    if (auto ec = glz::read_json(bundle, json_text); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse PrefabLibraryBundle.",
                          glz::format_error(ec, json_text));
    }

    PrefabRegistry staged;
    for (auto& p : bundle.prefabs) {
        if (auto r = staged.register_prefab(std::move(p)); !r) {
            return r;
        }
    }
    for (auto& inst : bundle.instances) {
        if (auto r = staged.register_instance(std::move(inst)); !r) {
            return r;
        }
    }

    *this = std::move(staged);
    if (world != nullptr) {
        for (const auto& inst_guid : instance_order_) {
            if (auto r = sync_instance_to_world(inst_guid, *world); !r) {
                return std::unexpected(r.error());
            }
        }
    }
    return {};
}

std::optional<PrefabRegistry::EntityOwnership> PrefabRegistry::find_entity_ownership(
    std::string_view entity_id) const {
    const auto it = entity_owners_.find(std::string(entity_id));
    if (it == entity_owners_.end()) {
        return std::nullopt;
    }
    return it->second;
}

} // namespace yr::prefab
