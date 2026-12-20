#include "yunreal/ecs/scene_delta.hpp"

#include "yunreal/ecs/scene_codec.hpp"

#include <exception>
#include <glaze/glaze.hpp>
#include <glaze/json/patch.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::ecs {

namespace {

// u64 number mode keeps seeds / ids above 2^53 exact through the round trip.
using Json = glz::generic_json<glz::num_mode::u64>;
using JsonObject = Json::object_t;
using JsonArray = Json::array_t;

constexpr std::string_view kDeltaFormat = "yun.scene.delta";

[[nodiscard]] Result<Json> parse(std::string_view text, std::string_view what) {
    Json value;
    if (auto ec = glz::read_json(value, text); ec) {
        return make_error(ErrorCode::ParseError, std::string(what) + " is not valid JSON",
                          glz::format_error(ec, text));
    }
    if (!value.is_object()) {
        return make_error(ErrorCode::SchemaValidationError, std::string(what) + " must be a JSON object");
    }
    return value;
}

[[nodiscard]] const JsonArray* entities_of(const Json& scene) {
    const auto& obj = scene.get_object();
    auto it = obj.find("entities");
    return it != obj.end() && it->second.is_array() ? &it->second.get_array() : nullptr;
}

[[nodiscard]] std::string id_of(const Json& entity) {
    if (!entity.is_object()) return {};
    const auto& obj = entity.get_object();
    auto it = obj.find("id");
    return it != obj.end() && it->second.is_string() ? it->second.get_string() : std::string{};
}

[[nodiscard]] Json member_or_empty(const Json& scene, std::string_view key) {
    const auto& obj = scene.get_object();
    auto it = obj.find(key);
    if (it != obj.end()) return it->second;
    Json empty;
    empty.data = JsonObject{};
    return empty;
}

} // namespace

Result<std::string> make_scene_delta(std::string_view baseline_json, std::string_view current_json,
                                     std::string_view baseline_label, SceneDeltaStats* stats) {
    try {
        auto base = parse(baseline_json, "baseline scene");
        if (!base) return std::unexpected(base.error());
        auto cur = parse(current_json, "current scene");
        if (!cur) return std::unexpected(cur.error());
        SceneDeltaStats s{};
        s.baseline_bytes = baseline_json.size();
        s.current_bytes = current_json.size();

        std::unordered_map<std::string, const Json*> base_by_id;
        std::vector<std::string> base_order;
        if (const auto* arr = entities_of(*base)) {
            for (const auto& e : *arr) {
                auto id = id_of(e);
                if (id.empty()) continue;
                base_by_id.emplace(id, &e);
                base_order.push_back(std::move(id));
            }
        }

        Json changes;
        changes.data = JsonObject{};
        Json added;
        added.data = JsonArray{};
        std::unordered_set<std::string> seen;
        if (const auto* arr = entities_of(*cur)) {
            for (const auto& e : *arr) {
                auto id = id_of(e);
                if (id.empty()) {
                    return make_error(ErrorCode::SchemaValidationError, "current scene has an entity without an id");
                }
                seen.insert(id);
                auto it = base_by_id.find(id);
                if (it == base_by_id.end()) {
                    added.get_array().push_back(e);
                    ++s.added;
                } else if (!glz::equal(*it->second, e)) {
                    auto patch = glz::merge_diff(*it->second, e);
                    if (!patch) return make_error(ErrorCode::Unknown, "merge diff failed");
                    changes.get_object().emplace(id, std::move(*patch));
                    ++s.changed;
                }
            }
        }
        for (const auto& id : base_order) {
            if (seen.contains(id)) continue;
            changes.get_object().emplace(id, nullptr);
            ++s.removed;
        }

        auto settings_patch = glz::merge_diff(member_or_empty(*base, "settings"), member_or_empty(*cur, "settings"));
        if (!settings_patch) return make_error(ErrorCode::Unknown, "settings merge diff failed");
        s.settings_changed = !settings_patch->get_object().empty();

        Json delta;
        delta.data = JsonObject{};
        auto& obj = delta.get_object();
        obj.emplace("format", std::string(kDeltaFormat));
        obj.emplace("version", std::string("1.0"));
        obj.emplace("baseline", std::string(baseline_label));
        obj.emplace("entities", std::move(changes));
        obj.emplace("added", std::move(added));
        obj.emplace("settings", std::move(*settings_patch));
        auto text = glz::write_json(delta);
        if (!text) return make_error(ErrorCode::Unknown, "failed to serialise scene delta");
        s.delta_bytes = text->size();
        if (stats) *stats = s;
        return std::move(*text);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Unexpected exception while building scene delta", e.what());
    }
}

Result<std::string> apply_scene_delta(std::string_view baseline_json, std::string_view delta_json,
                                      SceneDeltaStats* stats) {
    try {
        auto base = parse(baseline_json, "baseline scene");
        if (!base) return std::unexpected(base.error());
        auto delta = parse(delta_json, "scene delta");
        if (!delta) return std::unexpected(delta.error());
        const auto& dobj = delta->get_object();
        auto fmt = dobj.find("format");
        if (fmt == dobj.end() || !fmt->second.is_string() || fmt->second.get_string() != kDeltaFormat) {
            return make_error(ErrorCode::SchemaValidationError, "scene delta must declare format \"yun.scene.delta\"");
        }
        SceneDeltaStats s{};
        s.baseline_bytes = baseline_json.size();
        s.delta_bytes = delta_json.size();

        const Json changes = member_or_empty(*delta, "entities");
        if (!changes.is_object()) {
            return make_error(ErrorCode::SchemaValidationError, "scene delta \"entities\" must be an object");
        }
        JsonArray merged;
        std::unordered_set<std::string> present;
        if (const auto* arr = entities_of(*base)) {
            for (const auto& e : *arr) {
                const auto id = id_of(e);
                auto it = changes.get_object().find(id);
                if (id.empty() || it == changes.get_object().end()) {
                    merged.push_back(e);
                } else if (it->second.is_null()) {
                    ++s.removed;
                    continue;
                } else {
                    Json patched = e;
                    if (auto ec = glz::merge_patch(patched, it->second); ec) {
                        return make_error(ErrorCode::ParseError, "merge patch failed for entity " + id);
                    }
                    merged.push_back(std::move(patched));
                    ++s.changed;
                }
                present.insert(id);
            }
        }
        for (const auto& [id, patch] : changes.get_object()) {
            if (!patch.is_null() && !present.contains(id)) {
                return make_error(ErrorCode::NotFound, "scene delta patches entity '" + id + "' missing from the baseline");
            }
        }
        if (auto it = dobj.find("added"); it != dobj.end() && it->second.is_array()) {
            for (const auto& e : it->second.get_array()) {
                if (present.contains(id_of(e))) {
                    return make_error(ErrorCode::AlreadyExists, "scene delta adds existing entity '" + id_of(e) + "'");
                }
                merged.push_back(e);
                ++s.added;
            }
        }

        Json out = *base;
        auto& oobj = out.get_object();
        Json entities;
        entities.data = std::move(merged);
        oobj["entities"] = std::move(entities);
        if (auto it = dobj.find("settings"); it != dobj.end() && it->second.is_object() &&
                                             !it->second.get_object().empty()) {
            Json settings = member_or_empty(*base, "settings");
            if (auto ec = glz::merge_patch(settings, it->second); ec) {
                return make_error(ErrorCode::ParseError, "merge patch failed for scene settings");
            }
            oobj["settings"] = std::move(settings);
            s.settings_changed = true;
        }
        auto text = glz::write_json(out);
        if (!text) return make_error(ErrorCode::Unknown, "failed to serialise merged scene");
        if (auto doc = parse_scene_document(*text); !doc) return std::unexpected(doc.error());
        s.current_bytes = text->size();
        if (stats) *stats = s;
        return std::move(*text);
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Unexpected exception while applying scene delta", e.what());
    }
}

} // namespace yr::ecs
