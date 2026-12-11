#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/core/source_path.hpp"

#include "vfx_palette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <glaze/glaze.hpp>
#include <set>
#include <sstream>
#include <system_error>

namespace yr::render {

namespace {

using Json = glz::generic;

[[nodiscard]] const Json* member(const Json& obj, std::string_view key) {
    const auto* o = obj.get_if<Json::object_t>();
    if (!o) return nullptr;
    for (const auto& [k, v] : *o) {
        if (k == key) return &v;
    }
    return nullptr;
}

[[nodiscard]] std::unexpected<Error> fail(const std::string& path, const std::string& msg) {
    return std::unexpected(Error{ErrorCode::SchemaValidationError, "VFX recipe " + path + ": " + msg, {}});
}

[[nodiscard]] std::string dump(const Json& v) {
    auto s = v.dump();
    return s ? *s : std::string("?");
}

[[nodiscard]] bool type_matches(const Json& v, std::string_view type) {
    if (type == "object") return v.holds<Json::object_t>();
    if (type == "array") return v.holds<Json::array_t>();
    if (type == "string") return v.holds<std::string>();
    if (type == "boolean") return v.holds<bool>();
    if (type == "number") return v.holds<double>();
    if (type == "integer") {
        const auto* d = v.get_if<double>();
        return d && std::isfinite(*d) && std::floor(*d) == *d;
    }
    return false;
}

/// The schema is read from disk at run time (or passed in), so a malformed keyword must fail
/// instead of silently disabling its check.
[[nodiscard]] Result<void> check_schema_node(const Json& s, const std::string& path) {
    const auto bad = [&](std::string_view key, std::string_view want) {
        return fail(path, "schema keyword \"" + std::string(key) + "\" must be " + std::string(want));
    };
    const auto* node = s.get_if<Json::object_t>();
    if (!node) return fail(path, "schema node must be an object");
    constexpr std::array<std::string_view, 18> kKeywords{
        "$schema", "$id", "title", "description", "default", "$defs", "$ref", "type", "minimum", "maximum",
        "minLength", "minItems", "maxItems", "items", "enum", "properties", "required", "additionalProperties"};
    for (const auto& [key, value] : *node) {
        if (std::ranges::find(kKeywords, key) == kKeywords.end()) return fail(path, "schema keyword \"" + key + "\" is not supported");
    }
    if (const Json* t = member(s, "type")) {
        constexpr std::array<std::string_view, 6> kTypes{"object", "array", "string", "boolean", "number", "integer"};
        const auto* type = t->get_if<std::string>();
        if (!type || std::ranges::find(kTypes, *type) == kTypes.end()) return bad("type", "one of object|array|string|boolean|number|integer");
    }
    for (const std::string_view key : {"minimum", "maximum", "minLength", "minItems", "maxItems"}) {
        const Json* k = member(s, key);
        if (k && (!k->holds<double>() || !std::isfinite(k->get<double>()))) return bad(key, "a finite number");
    }
    for (const std::string_view key : {"properties", "items", "$defs"}) {
        const Json* k = member(s, key);
        if (k && !k->holds<Json::object_t>()) return bad(key, "an object");
    }
    if (const Json* e = member(s, "enum"); e && !e->holds<Json::array_t>()) return bad("enum", "an array");
    if (const Json* r = member(s, "required")) {
        const auto* arr = r->get_if<Json::array_t>();
        if (!arr || std::ranges::any_of(*arr, [](const Json& k) { return !k.holds<std::string>(); })) return bad("required", "an array of strings");
    }
    if (const Json* a = member(s, "additionalProperties"); a && !a->holds<bool>()) return bad("additionalProperties", "a boolean");
    return {};
}

[[nodiscard]] std::string key_list(const Json& props) {
    std::string out;
    if (const auto* o = props.get_if<Json::object_t>()) {
        for (const auto& [k, v] : *o) {
            if (k != "$schema") out += (out.empty() ? "" : ", ") + k;
        }
    }
    return out;
}

// ponytail: JSON Schema subset the recipe schema uses; add keywords here when the schema needs them.
[[nodiscard]] Result<void> validate(const Json& v, const Json& s, const Json& root, const std::string& path) {
    if (auto r = check_schema_node(s, path); !r) return r;
    if (const Json* ref = member(s, "$ref")) {
        constexpr std::string_view kPrefix = "#/$defs/";
        const auto* str = ref->get_if<std::string>();
        if (!str || !str->starts_with(kPrefix)) return fail(path, "schema uses an unsupported $ref");
        const Json* defs = member(root, "$defs");
        const Json* target = defs ? member(*defs, std::string_view(*str).substr(kPrefix.size())) : nullptr;
        if (!target) return fail(path, "schema $ref does not resolve: " + *str);
        return validate(v, *target, root, path);
    }
    if (const Json* t = member(s, "type")) {
        const auto* type = t->get_if<std::string>();
        if (type && !type_matches(v, *type)) return fail(path, "expected " + *type + ", got " + dump(v) + ". Fix: write a JSON " + *type + " here");
    }
    if (const Json* e = member(s, "enum")) {
        const auto* items = e->get_if<Json::array_t>();
        bool found = false;
        std::string allowed;
        for (const auto& item : items ? *items : Json::array_t{}) {
            found = found || dump(item) == dump(v);
            allowed += (allowed.empty() ? "" : ", ") + dump(item);
        }
        if (!found) return fail(path, dump(v) + " is not one of [" + allowed + "]. Fix: use one of [" + allowed + "]");
    }
    if (const auto* d = v.get_if<double>()) {
        if (!std::isfinite(*d)) return fail(path, "must be finite. Fix: write a finite number");
        const Json* lo = member(s, "minimum");
        const Json* hi = member(s, "maximum");
        const std::string range = " Fix: keep it within [" + (lo ? dump(*lo) : std::string("-inf")) + ", " + (hi ? dump(*hi) : std::string("inf")) + "]";
        if (lo && lo->holds<double>() && *d < lo->get<double>()) return fail(path, dump(v) + " < minimum " + dump(*lo) + "." + range);
        if (hi && hi->holds<double>() && *d > hi->get<double>()) return fail(path, dump(v) + " > maximum " + dump(*hi) + "." + range);
    }
    if (const auto* str = v.get_if<std::string>()) {
        const Json* min_len = member(s, "minLength");
        if (min_len && min_len->holds<double>() && static_cast<double>(str->size()) < min_len->get<double>()) {
            return fail(path, "string is shorter than minLength " + dump(*min_len) + ". Fix: write a non-empty name");
        }
    }
    if (const auto* arr = v.get_if<Json::array_t>()) {
        const Json* lo = member(s, "minItems");
        const Json* hi = member(s, "maxItems");
        const auto n = static_cast<double>(arr->size());
        if (lo && lo->holds<double>() && n < lo->get<double>()) return fail(path, "needs at least " + dump(*lo) + " items. Fix: add items");
        if (hi && hi->holds<double>() && n > hi->get<double>()) return fail(path, "allows at most " + dump(*hi) + " items. Fix: remove items (layers: merge or drop one)");
        if (const Json* items = member(s, "items")) {
            for (usize i = 0; i < arr->size(); ++i) {
                if (auto r = validate((*arr)[i], *items, root, path + "[" + std::to_string(i) + "]"); !r) return r;
            }
        }
    }
    if (const auto* obj = v.get_if<Json::object_t>()) {
        if (const Json* req = member(s, "required"); req && req->holds<Json::array_t>()) {
            for (const auto& key : req->get<Json::array_t>()) {
                const auto* k = key.get_if<std::string>();
                if (k && !member(v, *k)) return fail(path, "missing required key \"" + *k + "\". Fix: add \"" + *k + "\", or a \"motif\" that supplies it");
            }
        }
        const Json* props = member(s, "properties");
        const Json* extra = member(s, "additionalProperties");
        const bool closed = extra && extra->holds<bool>() && !extra->get<bool>();
        for (const auto& [key, value] : *obj) {
            const Json* sub = props ? member(*props, key) : nullptr;
            if (!sub) {
                if (closed) return fail(path, "unknown key \"" + key + "\". Fix: remove it or use one of: " + key_list(*props));
                continue;
            }
            if (auto r = validate(value, *sub, root, path + "." + key); !r) return r;
        }
    }
    return {};
}

[[nodiscard]] f32 length3(const std::array<f32, 3>& v) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

/// Cross-field rules the schema cannot express.
[[nodiscard]] Result<void> check_semantics(const VfxRecipe& r) {
    for (usize i = 0; i < 3; ++i) {
        if (r.bounds.max[i] < r.bounds.min[i]) return fail("$.bounds", "max must be >= min on every axis. Fix: swap the offending min/max values");
    }
    std::set<std::string> names;
    u64 slots = 0;
    u64 ribbon_points = 0;
    for (usize i = 0; i < r.layers.size(); ++i) {
        const auto& l = r.layers[i];
        const std::string path = "$.layers[" + std::to_string(i) + "]";
        if (!names.insert(l.name).second) return fail(path + ".name", "duplicate layer name \"" + l.name + "\". Fix: give every layer a unique name");
        if (l.emitter.speed[0] > l.emitter.speed[1]) return fail(path + ".emitter.speed", "min must be <= max. Fix: write [min, max]");
        if (length3(l.emitter.direction) < 1e-6f) return fail(path + ".emitter.direction", "must be non-zero. Fix: e.g. [0, 1, 0] (up)");
        if (length3(l.forces.vortex.axis) < 1e-6f) return fail(path + ".forces.vortex.axis", "must be non-zero. Fix: e.g. [0, 1, 0] (up)");
        if (l.color_start[3] > 1.0f || l.color_end[3] > 1.0f) return fail(path, "color alpha must be <= 1. Fix: alpha (4th value) in 0..1; brightness goes in rgb or intensity");
        if (!parse_vfx_tier(l.min_tier)) return fail(path + ".min_tier", "must be low | medium | high. Fix: use low | medium | high");
        if (std::set<std::string>(l.lods.begin(), l.lods.end()).size() != l.lods.size()) return fail(path + ".lods", "duplicate LOD. Fix: list each of near | combat | far once");
        slots += l.count;
        if (l.renderer == "ribbon") ribbon_points += u64{l.count} * l.ribbon_points;
    }
    if (slots > kVfxMaxSlots) {
        return fail("$.layers", "total count " + std::to_string(slots) + " exceeds " + std::to_string(kVfxMaxSlots) +
                                    ". Fix: lower layer counts or knobs.density");
    }
    if (ribbon_points > u64{kVfxMaxSlots} * 4u) {
        return fail("$.layers", "ribbon count x ribbon_points exceeds " + std::to_string(u64{kVfxMaxSlots} * 4u) +
                                    ". Fix: fewer ribbons or ribbon_points");
    }
    return {};
}

/// `over` wins; nested objects merge key by key.
void merge_into(Json& base, const Json& over) {
    auto* b = base.get_if<Json::object_t>();
    const auto* o = over.get_if<Json::object_t>();
    if (!b || !o) {
        base = over;
        return;
    }
    for (const auto& [k, v] : *o) {
        auto it = b->find(k);
        if (it == b->end()) {
            (*b)[k] = v;
        } else {
            merge_into(it->second, v);
        }
    }
}

/// P3: every layer with a "motif" becomes preset <- layer (deep merge, layer keys win). True when
/// any layer was expanded.
[[nodiscard]] Result<bool> expand_motifs(Json& doc) {
    Json* layers = nullptr;
    if (auto* o = doc.get_if<Json::object_t>()) {
        if (auto it = o->find("layers"); it != o->end()) layers = &it->second;
    }
    auto* arr = layers ? layers->get_if<Json::array_t>() : nullptr;
    if (!arr) return false;
    bool expanded = false;
    std::string names;
    for (const auto m : kVfxMotifNames) names += (names.empty() ? "" : " | ") + std::string(m);
    for (usize i = 0; i < arr->size(); ++i) {
        const Json* motif = member((*arr)[i], "motif");
        if (!motif) continue;
        const std::string path = "$.layers[" + std::to_string(i) + "].motif";
        const auto* name = motif->get_if<std::string>();
        if (name && name->empty()) { // a serialised VfxLayerDesc writes "motif": "" = no motif
            (*arr)[i].get<Json::object_t>().erase("motif");
            continue;
        }
        const std::string_view preset = name ? vfx_motif_preset(*name) : std::string_view{};
        if (preset.empty()) {
            const std::string got = name ? *name : dump(*motif);
            const bool planned = got == "screen" || got == "decal" || got == "dissolve";
            return fail(path, "\"" + got + "\" is not a motif" +
                                  (planned ? std::string(" yet (needs a screen/decal renderer plugin, P6)") : std::string()) +
                                  ". Fix: use one of " + names);
        }
        Json merged;
        if (auto ec = glz::read_json(merged, preset); ec) return fail(path, "motif preset is not valid JSON");
        merge_into(merged, (*arr)[i]);
        (*arr)[i] = std::move(merged);
        expanded = true;
    }
    return expanded;
}

[[nodiscard]] Result<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot open file.", path.string());
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

Result<VfxRecipe> parse_vfx_recipe(std::string_view json, std::string_view schema_json, std::string_view style) {
    Json doc;
    if (auto ec = glz::read_json(doc, json); ec) {
        return make_error(ErrorCode::ParseError, "VFX recipe is not valid JSON: " + glz::format_error(ec, json));
    }
    Json schema;
    if (auto ec = glz::read_json(schema, schema_json); ec) {
        return make_error(ErrorCode::ParseError, "VFX recipe schema is not valid JSON: " + glz::format_error(ec, schema_json));
    }
    auto motifs = expand_motifs(doc);
    if (!motifs) return std::unexpected(motifs.error());
    auto palette = vfx_detail::expand_vfx_palette(doc); // P4: after motifs, so presets may use hex colours
    if (!palette) return std::unexpected(palette.error());
    if (auto r = validate(doc, schema, schema, "$"); !r) return std::unexpected(r.error());
    // Recipes without motifs or colour strings are read from the original text (exact u64 seeds, no
    // double round trip).
    std::string expanded(json);
    if (*motifs || *palette) {
        auto text = doc.dump();
        if (!text) return make_error(ErrorCode::Unknown, "VFX recipe: cannot re-serialise the expanded recipe.");
        expanded = std::move(*text);
    }

    VfxRecipe recipe;
    // Unknown keys were already rejected by the schema; "$schema" is the only one left to skip.
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(recipe, expanded); ec) {
        return make_error(ErrorCode::SchemaValidationError, "VFX recipe: " + glz::format_error(ec, expanded));
    }
    if (auto r = check_semantics(recipe); !r) return std::unexpected(r.error());
    bake_vfx_knobs(recipe);
    if (auto r = apply_vfx_style(recipe, style.empty() ? std::string_view(recipe.style) : style); !r) {
        return make_error(ErrorCode::SchemaValidationError, "VFX recipe $.style: " + r.error().message);
    }
    if (auto r = check_semantics(recipe); !r) { // knobs can push counts over the limits
        return make_error(ErrorCode::SchemaValidationError, r.error().message + " (after knobs)");
    }
    return recipe;
}

Result<std::filesystem::path> find_vfx_recipe_schema() {
    const auto search = [](std::filesystem::path base) -> std::filesystem::path {
        for (int i = 0; i < 8; ++i) {
            std::error_code ec;
            const auto candidate = base / "schemas" / "yun.vfx.schema.json";
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate.lexically_normal();
            if (!base.has_parent_path() || base.parent_path() == base) break;
            base = base.parent_path();
        }
        return {};
    };
    std::error_code ec;
    if (const auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto p = search(cwd); !p.empty()) return p;
    }
    if (auto p = search(yr::source_path(__FILE__).parent_path()); !p.empty()) return p;
    return make_error(ErrorCode::NotFound, "Unable to locate schemas/yun.vfx.schema.json.");
}

u32 vfx_lod_for_screen_fraction(f32 s) noexcept {
    return s >= kVfxLodScreenThresholds[0] ? 0u : s >= kVfxLodScreenThresholds[1] ? 1u : 2u;
}

bool vfx_layer_in_lod(const VfxLayerDesc& layer, u32 lod) noexcept {
    return lod < kVfxLodNames.size() && std::ranges::find(layer.lods, kVfxLodNames[lod]) != layer.lods.end();
}

Result<VfxTier> parse_vfx_tier(std::string_view name) {
    for (u32 t = 0; t < kVfxTierNames.size(); ++t) {
        if (kVfxTierNames[t] == name) return static_cast<VfxTier>(t);
    }
    return make_error(ErrorCode::InvalidArgument, "Unknown VFX tier \"" + std::string(name) + "\" (low | medium | high).");
}

Result<VfxRecipe> apply_vfx_tier(const VfxRecipe& recipe, VfxTier tier) {
    const u32 t = static_cast<u32>(tier);
    VfxRecipe out = recipe;
    out.layers.clear();
    u64 total = 0;
    for (const auto& l : recipe.layers) {
        auto min_tier = parse_vfx_tier(l.min_tier);
        if (!min_tier) return std::unexpected(min_tier.error());
        if (static_cast<u32>(*min_tier) > t) continue;
        VfxLayerDesc scaled = l;
        if (kVfxTierCountScale[t] != 1.0f) {
            scaled.count = (std::max)(1u, static_cast<u32>(std::lround(static_cast<f64>(l.count) * kVfxTierCountScale[t])));
        }
        total += scaled.count;
        out.layers.push_back(std::move(scaled));
    }
    if (out.layers.empty()) {
        return make_error(ErrorCode::InvalidArgument, "VFX recipe has no layer at tier " + std::string(kVfxTierNames[t]) + ".");
    }
    const std::array<u32, 3> budgets{recipe.budget.low, recipe.budget.medium, recipe.budget.high};
    const u64 budget = budgets[t];
    const u64 layers = out.layers.size();
    if (budget < layers) {
        return make_error(ErrorCode::InvalidArgument, "VFX budget " + std::to_string(budget) + " at tier " + std::string(kVfxTierNames[t]) +
                                                          " is below its " + std::to_string(layers) + " active layers (each needs >= 1 particle).");
    }
    if (total > budget) {
        // One particle per layer first, the rest split in proportion to (count - 1): the sum never
        // exceeds the budget (total > budget >= layers keeps the denominator positive).
        const u64 rest = budget - layers;
        const u64 spare = total - layers;
        for (auto& l : out.layers) l.count = 1u + static_cast<u32>((u64{l.count} - 1u) * rest / spare);
    }
    return out;
}

Result<VfxRecipe> load_vfx_recipe(const std::filesystem::path& path, std::string_view style) {
    auto json = read_text(path);
    if (!json) return std::unexpected(json.error());
    auto schema_path = find_vfx_recipe_schema();
    if (!schema_path) return std::unexpected(schema_path.error());
    auto schema = read_text(*schema_path);
    if (!schema) return std::unexpected(schema.error());
    return parse_vfx_recipe(*json, *schema, style);
}

} // namespace yr::render
