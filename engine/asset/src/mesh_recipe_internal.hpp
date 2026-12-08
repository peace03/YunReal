#pragma once

// Shared by the recipe parser (mesh_recipe.cpp) and the node evaluator (mesh_recipe_eval.cpp).

#include "yunreal/asset/mesh_recipe.hpp"

#include "mesh_csg_internal.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>

namespace yr::asset::recipe_detail {

using Json = glz::generic;
using Object = Json::object_t;
using manifold::Manifold;

inline constexpr f64 kMaxLength = 1000.0;  // meters, any primitive dimension
inline constexpr f64 kMaxOffset = 10000.0; // meters, any translation

struct Ctx {
    const MeshRecipeLimits& limits;
    u32 segments = 32;
    u32 nodes = 0;
    u64 triangles = 0;
};

[[nodiscard]] inline std::unexpected<Error> bad(const std::string& path, const std::string& what) {
    return make_error(ErrorCode::InvalidArgument, "Invalid mesh recipe at " + path + ": " + what);
}

[[nodiscard]] inline Result<void> only_keys(const Object& obj, std::initializer_list<std::string_view> keys,
                                     const std::string& path) {
    for (const auto& [key, value] : obj) {
        if (std::ranges::find(keys, std::string_view(key)) == keys.end()) {
            return bad(path, "unknown key \"" + key + "\"");
        }
    }
    return {};
}

[[nodiscard]] inline Result<f64> number(const Object& obj, const std::string& key, const std::string& path,
                                 f64 fallback, f64 lo, f64 hi, bool required = false) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        if (required) {
            return bad(path, "\"" + key + "\" is required");
        }
        return fallback;
    }
    if (!it->second.is_number() || !std::isfinite(it->second.get_number())) {
        return bad(path + "." + key, "must be a finite number");
    }
    const f64 v = it->second.get_number();
    if (v < lo || v > hi) {
        return bad(path + "." + key, std::format("must be within [{}, {}]", lo, hi));
    }
    return v;
}

/// [x, y, z]; a single number s means [s, s, s] when `allow_scalar`.
[[nodiscard]] inline Result<manifold::vec3> vec3(const Object& obj, const std::string& key,
                                          const std::string& path, f64 lo, f64 hi,
                                          bool allow_scalar = false) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return bad(path, "\"" + key + "\" is required");
    }
    const std::string where = path + "." + key;
    std::array<f64, 3> v{};
    if (allow_scalar && it->second.is_number()) {
        v.fill(it->second.get_number());
    } else if (it->second.is_array() && it->second.get_array().size() == 3) {
        for (std::size_t i = 0; i < 3; ++i) {
            const Json& e = it->second.get_array()[i];
            if (!e.is_number()) {
                return bad(where, "must hold numbers");
            }
            v[i] = e.get_number();
        }
    } else {
        return bad(where, allow_scalar ? "must be a number or [x, y, z]" : "must be [x, y, z]");
    }
    for (const f64 c : v) {
        if (!std::isfinite(c) || c < lo || c > hi) {
            return bad(where, std::format("components must be finite within [{}, {}]", lo, hi));
        }
    }
    return manifold::vec3(v[0], v[1], v[2]);
}

[[nodiscard]] inline Result<bool> boolean(const Object& obj, const std::string& key, const std::string& path,
                                   bool fallback) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return fallback;
    }
    if (!it->second.is_boolean()) {
        return bad(path + "." + key, "must be true or false");
    }
    return it->second.get_boolean();
}

/// Evaluates one operation-tree node (and its children) into a solid.
[[nodiscard]] Result<Manifold> eval(const Json& node, const std::string& path, u32 depth, Ctx& ctx);

} // namespace yr::asset::recipe_detail
