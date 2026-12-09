// AI VFX P4: named palette colours and sRGB hex colours in recipes. Agents think in hex and in a
// handful of named colours; the renderer wants linear RGBA. The rewrite happens on the JSON before
// schema validation, so the schema, VfxRecipe and every later stage only ever see arrays.
#include "vfx_palette.hpp"

#include "yunreal/render/vfx_recipe.hpp"

#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <system_error>

namespace yr::render {

namespace {

[[nodiscard]] f32 srgb_to_linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

Result<std::array<f32, 4>> parse_vfx_hex_color(std::string_view hex) {
    if ((hex.size() != 7 && hex.size() != 9) || hex[0] != '#') {
        return make_error(ErrorCode::InvalidArgument, "\"" + std::string(hex) + "\" is not #rrggbb or #rrggbbaa.");
    }
    std::array<f32, 4> out{0.0f, 0.0f, 0.0f, 1.0f};
    for (usize i = 0; i * 2 + 1 < hex.size(); ++i) {
        const int hi = hex_digit(hex[1 + i * 2]);
        const int lo = hex_digit(hex[2 + i * 2]);
        if (hi < 0 || lo < 0) {
            return make_error(ErrorCode::InvalidArgument, "\"" + std::string(hex) + "\" has a non-hex digit.");
        }
        const f32 v = static_cast<f32>(hi * 16 + lo) / 255.0f;
        out[i] = i < 3 ? srgb_to_linear(v) : v;
    }
    return out;
}

} // namespace yr::render

namespace yr::render::vfx_detail {

namespace {

using Json = glz::generic;
using Palette = std::map<std::string, std::array<f32, 4>, std::less<>>;

[[nodiscard]] std::unexpected<Error> fail(const std::string& path, const std::string& msg) {
    return std::unexpected(Error{ErrorCode::SchemaValidationError, "VFX recipe " + path + ": " + msg, {}});
}

[[nodiscard]] std::string names(const Palette& palette) {
    std::string out;
    for (const auto& [k, v] : palette) out += (out.empty() ? "$" : ", $") + k;
    return out.empty() ? std::string("(palette is empty)") : out;
}

[[nodiscard]] bool valid_name(std::string_view name) {
    if (name.empty()) return false;
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

[[nodiscard]] Result<Palette> read_palette(const Json& value) {
    Palette out;
    const auto* obj = value.get_if<Json::object_t>();
    if (!obj) return fail("$.palette", "must be an object of name -> colour. Fix: e.g. {\"ember\": \"#ff8a2a\"}");
    for (const auto& [name, color] : *obj) {
        const std::string path = "$.palette." + name;
        if (!valid_name(name)) return fail(path, "name must use a-z, 0-9 and _ only. Fix: rename it, e.g. \"sea_foam\"");
        if (const auto* hex = color.get_if<std::string>()) {
            auto c = parse_vfx_hex_color(*hex);
            if (!c) return fail(path, c.error().message + " Fix: write sRGB hex like \"#ffaa33\" (optionally \"#ffaa3380\")");
            out[name] = *c;
            continue;
        }
        const auto* arr = color.get_if<Json::array_t>();
        if (!arr || arr->size() != 4) return fail(path, "must be \"#rrggbb[aa]\" or a linear RGBA array of 4 numbers. Fix: e.g. \"#ff8a2a\"");
        std::array<f32, 4> c{};
        for (usize i = 0; i < 4; ++i) {
            const auto* d = (*arr)[i].get_if<double>();
            const double hi = i < 3 ? 64.0 : 1.0;
            if (!d || !std::isfinite(*d) || *d < 0.0 || *d > hi) {
                return fail(path + "[" + std::to_string(i) + "]", "must be a number in [0, " + std::to_string(static_cast<int>(hi)) +
                                                                       "]. Fix: rgb 0..64 (linear, HDR), alpha 0..1");
            }
            c[i] = static_cast<f32>(*d);
        }
        out[name] = c;
    }
    return out;
}

/// "$name", "$name@a", "#hex", "#hex@a" -> linear RGBA.
[[nodiscard]] Result<std::array<f32, 4>> resolve(std::string_view text, const Palette& palette, const std::string& path) {
    std::string_view base = text;
    std::optional<f32> alpha;
    if (const auto at = text.find('@'); at != std::string_view::npos) {
        base = text.substr(0, at);
        const std::string_view a = text.substr(at + 1);
        f32 v = -1.0f;
        const auto [end, ec] = std::from_chars(a.data(), a.data() + a.size(), v);
        if (ec != std::errc{} || end != a.data() + a.size() || !std::isfinite(v) || v < 0.0f || v > 1.0f) {
            return fail(path, "alpha after '@' in \"" + std::string(text) + "\" must be a number in [0, 1]. Fix: e.g. \"$smoke@0.4\"");
        }
        alpha = v;
    }
    std::array<f32, 4> c{};
    if (base.starts_with('$')) {
        const auto it = palette.find(base.substr(1));
        if (it == palette.end()) {
            return fail(path, "palette colour \"" + std::string(base) + "\" is not defined. Fix: add it to \"palette\" or use one of " + names(palette));
        }
        c = it->second;
    } else if (base.starts_with('#')) {
        auto hex = parse_vfx_hex_color(base);
        if (!hex) return fail(path, hex.error().message + " Fix: write sRGB hex like \"#ffaa33\"");
        c = *hex;
    } else {
        return fail(path, "\"" + std::string(text) + "\" is not a colour. Fix: use [r, g, b, a] (linear), \"#rrggbb\", \"$name\" or \"$name@alpha\"");
    }
    if (alpha) c[3] = *alpha;
    return c;
}

[[nodiscard]] Json to_json(const std::array<f32, 4>& c) {
    Json::array_t arr;
    for (const f32 v : c) arr.emplace_back(static_cast<double>(v));
    Json out;
    out = arr;
    return out;
}

} // namespace

Result<bool> expand_vfx_palette(Json& doc) {
    auto* root = doc.get_if<Json::object_t>();
    if (!root) return false;
    Palette palette;
    bool changed = false;
    if (auto it = root->find("palette"); it != root->end()) {
        auto p = read_palette(it->second);
        if (!p) return std::unexpected(p.error());
        palette = std::move(*p);
        root->erase(it);
        changed = true;
    }
    auto layers = root->find("layers");
    auto* arr = layers != root->end() ? layers->second.get_if<Json::array_t>() : nullptr;
    if (!arr) return changed;
    for (usize i = 0; i < arr->size(); ++i) {
        auto* layer = (*arr)[i].get_if<Json::object_t>();
        if (!layer) continue;
        for (const char* key : {"color_start", "color_end"}) {
            auto it = layer->find(key);
            if (it == layer->end()) continue;
            const auto* text = it->second.get_if<std::string>();
            if (!text) continue; // arrays are validated by the schema
            auto c = resolve(*text, palette, "$.layers[" + std::to_string(i) + "]." + key);
            if (!c) return std::unexpected(c.error());
            it->second = to_json(*c);
            changed = true;
        }
    }
    return changed;
}

} // namespace yr::render::vfx_detail
