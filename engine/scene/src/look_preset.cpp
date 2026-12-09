#include "yunreal/scene/look_preset.hpp"

#include "look_builtin.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace yr::scene {

namespace {

using Json = glz::generic;

[[nodiscard]] Result<Json> parse_object(std::string_view text, std::string_view what) {
    Json value{};
    if (auto ec = glz::read_json(value, text); ec || !value.is_object()) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(what) + " must be a JSON object.");
    }
    return value;
}

void deep_merge(Json& base, const Json& over) {
    if (!base.is_object() || !over.is_object()) {
        base = over;
        return;
    }
    auto& base_obj = base.get_object();
    for (const auto& [key, value] : over.get_object()) {
        const auto it = base_obj.find(key);
        if (it != base_obj.end() && it->second.is_object() && value.is_object()) {
            deep_merge(it->second, value);
        } else {
            base_obj[key] = value;
        }
    }
}

[[nodiscard]] Result<void> merge_raw(std::optional<glz::raw_json>& base,
                                     const std::optional<glz::raw_json>& over,
                                     std::string_view what) {
    if (!over) {
        return {};
    }
    if (!base) {
        base = over;
        return {};
    }
    auto a = parse_object(base->str, what);
    auto b = parse_object(over->str, what);
    if (!a || !b) {
        return std::unexpected(!a ? a.error() : b.error());
    }
    deep_merge(*a, *b);
    std::string out;
    if (glz::write_json(*a, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize merged look delta.");
    }
    base = glz::raw_json{std::move(out)};
    return {};
}

/// `slot` (or a default component) with the delta object merged over it.
template <class T>
[[nodiscard]] Result<T> patched_component(const std::optional<T>& slot,
                                          const glz::raw_json& delta,
                                          std::string_view what) {
    std::string text;
    if (glz::write_json(slot.value_or(T{}), text)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize " + std::string(what));
    }
    auto base = parse_object(text, what);
    auto over = parse_object(delta.str, what);
    if (!base || !over) {
        return std::unexpected(!base ? base.error() : over.error());
    }
    deep_merge(*base, *over);
    text.clear();
    if (glz::write_json(*base, text)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize " + std::string(what));
    }
    T out{};
    if (auto ec = glz::read_json(out, text); ec) {
        return make_error(ErrorCode::InvalidArgument,
                          "Invalid " + std::string(what) + " look field.",
                          glz::format_error(ec, text));
    }
    return out;
}

[[nodiscard]] bool valid_name(std::string_view name) {
    return !name.empty() && name.size() <= 48 &&
           std::ranges::all_of(name, [](char c) {
               return std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) ||
                      c == '_';
           });
}

[[nodiscard]] bool finite_angle(const std::optional<f32>& v) {
    return !v || (std::isfinite(*v) && std::abs(*v) <= 720.0f);
}

/// Parses every component delta into a scratch component, so a bad preset fails when added.
[[nodiscard]] Result<void> validate_delta(const LookDelta& d) {
    if (!finite_angle(d.sun_elevation_deg) || !finite_angle(d.sun_azimuth_deg)) {
        return make_error(ErrorCode::InvalidArgument, "sun_elevation_deg / sun_azimuth_deg must be finite.");
    }
    if (d.post_process_volume) {
        if (auto r = patched_component<ecs::PostProcessVolume>({}, *d.post_process_volume,
                                                               "post_process_volume"); !r) {
            return std::unexpected(r.error());
        }
    }
    if (d.sky_atmosphere) {
        if (auto r = patched_component<ecs::SkyAtmosphere>({}, *d.sky_atmosphere, "sky_atmosphere"); !r) {
            return std::unexpected(r.error());
        }
    }
    if (d.directional_light) {
        if (auto r = patched_component<ecs::DirectionalLight>({}, *d.directional_light,
                                                              "directional_light"); !r) {
            return std::unexpected(r.error());
        }
    }
    return {};
}

[[nodiscard]] bool id_taken(const ecs::SceneDocument& doc, std::string_view id) {
    return std::ranges::any_of(doc.entities, [&](const ecs::SceneEntityDesc& e) { return e.id == id; });
}

} // namespace

LookPresetRegistry LookPresetRegistry::with_builtins() {
    LookPresetRegistry registry;
    LookPresetPack pack{};
    // The built-in text is part of the binary: a parse failure is a programming error, caught by tests.
    if (!glz::read_json(pack, detail::kBuiltinLookPresetsJson)) {
        registry.presets_ = std::move(pack.presets);
    }
    return registry;
}

Result<void> LookPresetRegistry::add(LookPreset preset) {
    if (!valid_name(preset.name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Look preset name must be 1-48 chars of [a-z0-9_]: " + preset.name);
    }
    if (find(preset.name)) {
        return make_error(ErrorCode::AlreadyExists, "Look preset already exists: " + preset.name);
    }
    if (auto r = validate_delta(preset.look); !r) {
        r.error().detail = preset.name + (r.error().detail.empty() ? "" : ": " + r.error().detail);
        return r;
    }
    presets_.push_back(std::move(preset));
    return {};
}

Result<usize> LookPresetRegistry::load_pack_json(std::string_view json) {
    if (json.size() > kMaxLookPackBytes) {
        return make_error(ErrorCode::InvalidArgument, "Look preset pack is larger than 256 KiB.");
    }
    LookPresetPack pack{};
    if (auto ec = glz::read_json(pack, json); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse the look preset pack.",
                          glz::format_error(ec, json));
    }
    if (pack.presets.size() > kMaxLookPackPresets) {
        return make_error(ErrorCode::InvalidArgument, "A look preset pack holds at most 64 presets.");
    }
    LookPresetRegistry staged = *this;
    const usize count = pack.presets.size();
    for (auto& preset : pack.presets) {
        if (auto r = staged.add(std::move(preset)); !r) {
            return std::unexpected(r.error());
        }
    }
    *this = std::move(staged);
    return count;
}

const LookPreset* LookPresetRegistry::find(std::string_view name) const noexcept {
    const auto it = std::ranges::find(presets_, name, &LookPreset::name);
    return it == presets_.end() ? nullptr : &*it;
}

Result<LookDelta> resolve_look(const LookPresetRegistry& registry,
                               std::string_view name,
                               std::string_view overrides_json) {
    const LookPreset* preset = registry.find(name);
    if (!preset) {
        return make_error(ErrorCode::NotFound, "Unknown look preset: " + std::string(name));
    }
    LookDelta merged = preset->look;
    const bool has_overrides = overrides_json.find_first_not_of(" \t\r\n") != std::string_view::npos;
    if (has_overrides) {
        LookDelta over{};
        if (auto ec = glz::read_json(over, overrides_json); ec) {
            return make_error(ErrorCode::InvalidArgument, "Invalid look_overrides.",
                              glz::format_error(ec, overrides_json));
        }
        if (over.sun_elevation_deg) {
            merged.sun_elevation_deg = over.sun_elevation_deg;
        }
        if (over.sun_azimuth_deg) {
            merged.sun_azimuth_deg = over.sun_azimuth_deg;
        }
        if (auto r = merge_raw(merged.post_process_volume, over.post_process_volume, "post_process_volume"); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = merge_raw(merged.sky_atmosphere, over.sky_atmosphere, "sky_atmosphere"); !r) {
            return std::unexpected(r.error());
        }
        if (auto r = merge_raw(merged.directional_light, over.directional_light, "directional_light"); !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = validate_delta(merged); !r) {
        return std::unexpected(r.error());
    }
    return merged;
}

namespace {

/// Component slots of one entity that exist (components block, then overrides block).
[[nodiscard]] std::vector<ecs::SceneComponents*> blocks_of(ecs::SceneEntityDesc& e) {
    std::vector<ecs::SceneComponents*> out;
    if (e.components) {
        out.push_back(&*e.components);
    }
    if (e.overrides) {
        out.push_back(&*e.overrides);
    }
    return out;
}

template <class T>
[[nodiscard]] Result<void> apply_component(ecs::SceneDocument& doc,
                                           std::optional<T> ecs::SceneComponents::*member,
                                           const std::optional<glz::raw_json>& delta,
                                           std::string_view type_name,
                                           std::string_view new_id,
                                           LookApplyReport& report) {
    if (!delta) {
        return {};
    }
    bool found = false;
    for (auto& entity : doc.entities) {
        for (auto* block : blocks_of(entity)) {
            if (!(block->*member)) {
                continue;
            }
            auto next = patched_component<T>(block->*member, *delta, type_name);
            if (!next) {
                return std::unexpected(next.error());
            }
            block->*member = std::move(*next);
            report.components_changed.push_back(entity.id + "/" + std::string(type_name));
            found = true;
        }
    }
    if (found) {
        return {};
    }
    auto created = patched_component<T>({}, *delta, type_name);
    if (!created) {
        return std::unexpected(created.error());
    }
    std::string id(new_id);
    for (u32 n = 2; id_taken(doc, id); ++n) {
        id = std::string(new_id) + "_" + std::to_string(n);
    }
    ecs::SceneEntityDesc entity{.id = id};
    entity.components = ecs::SceneComponents{};
    (*entity.components).*member = std::move(*created);
    doc.entities.push_back(std::move(entity));
    report.entities_created.push_back(id);
    report.components_changed.push_back(id + "/" + std::string(type_name));
    return {};
}

void apply_sun_angles(ecs::SceneDocument& doc, const LookDelta& delta) {
    if (!delta.sun_elevation_deg && !delta.sun_azimuth_deg) {
        return;
    }
    for (auto& entity : doc.entities) {
        for (auto* block : blocks_of(entity)) {
            if (!block->directional_light) {
                continue;
            }
            ecs::Transform t = block->transform.value_or(ecs::Transform{});
            if (delta.sun_elevation_deg) {
                t.rotation_euler_deg[0] = -*delta.sun_elevation_deg;
            }
            if (delta.sun_azimuth_deg) {
                t.rotation_euler_deg[1] = *delta.sun_azimuth_deg;
            }
            block->transform = t;
        }
    }
}

} // namespace

Result<LookApplyReport> apply_look(ecs::SceneDocument& doc, const LookDelta& delta) {
    if (auto r = validate_delta(delta); !r) {
        return std::unexpected(r.error());
    }
    ecs::SceneDocument staged = doc;
    LookApplyReport report;
    if (auto r = apply_component<ecs::PostProcessVolume>(staged, &ecs::SceneComponents::post_process_volume,
                                                         delta.post_process_volume, "PostProcessVolume",
                                                         "look_post_process", report); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = apply_component<ecs::SkyAtmosphere>(staged, &ecs::SceneComponents::sky_atmosphere,
                                                     delta.sky_atmosphere, "SkyAtmosphere", "look_sky",
                                                     report); !r) {
        return std::unexpected(r.error());
    }
    const bool wants_sun = delta.directional_light || delta.sun_elevation_deg || delta.sun_azimuth_deg;
    if (wants_sun) {
        const std::optional<glz::raw_json> light = delta.directional_light ? delta.directional_light
                                                                           : std::optional<glz::raw_json>{
                                                                                 glz::raw_json{"{}"}};
        if (auto r = apply_component<ecs::DirectionalLight>(staged, &ecs::SceneComponents::directional_light,
                                                            light, "DirectionalLight", "look_sun", report); !r) {
            return std::unexpected(r.error());
        }
        if (!report.entities_created.empty() && report.entities_created.back().starts_with("look_sun") &&
            !(staged.entities.back().components && staged.entities.back().components->transform)) {
            staged.entities.back().components->transform = ecs::Transform{.rotation_euler_deg = {-45.0f, 30.0f, 0.0f}};
        }
        apply_sun_angles(staged, delta);
    }
    doc = std::move(staged);
    return report;
}

} // namespace yr::scene
