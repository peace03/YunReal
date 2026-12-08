// Operation-tree nodes -> manifold::Manifold: primitives, transforms and CSG booleans, with the
// node / depth / segment / triangle budgets of MeshRecipeLimits.

#include "mesh_recipe_internal.hpp"

namespace yr::asset::recipe_detail {

namespace {

[[nodiscard]] Result<void> spend(Ctx& ctx, u64 triangles, const std::string& path) {
    ctx.triangles += triangles;
    if (ctx.triangles > ctx.limits.max_triangles) {
        return bad(path, std::format("the recipe exceeds {} primitive triangles",
                                     ctx.limits.max_triangles));
    }
    return {};
}

[[nodiscard]] Result<int> segments_of(const Object& obj, const std::string& path, Ctx& ctx) {
    auto s = number(obj, "segments", path, ctx.segments, 3, ctx.limits.max_segments);
    if (!s) {
        return std::unexpected(s.error());
    }
    return static_cast<int>(*s);
}

[[nodiscard]] Result<std::vector<Manifold>> eval_children(const Object& obj, const std::string& path,
                                                          u32 depth, Ctx& ctx) {
    std::vector<const Json*> nodes;
    if (const auto it = obj.find("child"); it != obj.end()) {
        nodes.push_back(&it->second);
    }
    if (const auto it = obj.find("children"); it != obj.end()) {
        if (!it->second.is_array()) {
            return bad(path + ".children", "must be an array");
        }
        for (const Json& c : it->second.get_array()) {
            nodes.push_back(&c);
        }
    }
    if (nodes.empty()) {
        return bad(path, "needs \"children\" (or \"child\")");
    }
    std::vector<Manifold> out;
    out.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto m = eval(*nodes[i], std::format("{}.children[{}]", path, i), depth + 1, ctx);
        if (!m) {
            return std::unexpected(m.error());
        }
        out.push_back(std::move(*m));
    }
    return out;
}

[[nodiscard]] Manifold union_all(const std::vector<Manifold>& solids) {
    return solids.size() == 1 ? solids.front()
                              : Manifold::BatchBoolean(solids, manifold::OpType::Add);
}

} // namespace

Result<Manifold> eval(const Json& node, const std::string& path, u32 depth, Ctx& ctx) {
    if (depth > ctx.limits.max_depth) {
        return bad(path, std::format("nesting deeper than {}", ctx.limits.max_depth));
    }
    if (++ctx.nodes > ctx.limits.max_nodes) {
        return bad(path, std::format("more than {} nodes", ctx.limits.max_nodes));
    }
    if (!node.is_object()) {
        return bad(path, "a node must be an object");
    }
    const Object& obj = node.get_object();
    const auto op_it = obj.find("op");
    if (op_it == obj.end() || !op_it->second.is_string()) {
        return bad(path, "\"op\" (string) is required");
    }
    const std::string& op = op_it->second.get_string();
    const std::string here = path + "(" + op + ")";
    auto center = boolean(obj, "center", here, true);
    if (!center) {
        return std::unexpected(center.error());
    }

    if (op == "box") {
        if (auto r = only_keys(obj, {"op", "size", "center"}, here); !r) return std::unexpected(r.error());
        auto size = vec3(obj, "size", here, 1e-5, kMaxLength);
        if (!size) return std::unexpected(size.error());
        if (auto r = spend(ctx, 12, here); !r) return std::unexpected(r.error());
        return Manifold::Cube(*size, *center);
    }
    if (op == "cylinder" || op == "cone") {
        if (auto r = only_keys(obj, {"op", "radius", "height", "radius_top", "segments", "center"}, here);
            !r) {
            return std::unexpected(r.error());
        }
        auto radius = number(obj, "radius", here, 0, 1e-5, kMaxLength, true);
        auto height = number(obj, "height", here, 0, 1e-5, kMaxLength, true);
        if (!radius) return std::unexpected(radius.error());
        if (!height) return std::unexpected(height.error());
        auto top = number(obj, "radius_top", here, op == "cone" ? 0.0 : *radius, 0.0, kMaxLength);
        auto seg = segments_of(obj, here, ctx);
        if (!top) return std::unexpected(top.error());
        if (!seg) return std::unexpected(seg.error());
        if (auto r = spend(ctx, 4u * static_cast<u64>(*seg), here); !r) return std::unexpected(r.error());
        // manifold builds along +Z; -90 deg about X turns +Z into +Y.
        return Manifold::Cylinder(*height, *radius, *top, *seg, *center).Rotate(-90.0, 0.0, 0.0);
    }
    if (op == "sphere") {
        if (auto r = only_keys(obj, {"op", "radius", "segments", "center"}, here); !r) {
            return std::unexpected(r.error());
        }
        auto radius = number(obj, "radius", here, 0, 1e-5, kMaxLength, true);
        auto seg = segments_of(obj, here, ctx);
        if (!radius) return std::unexpected(radius.error());
        if (!seg) return std::unexpected(seg.error());
        const u64 n = static_cast<u64>(*seg) + 4u;
        if (auto r = spend(ctx, n * n / 2u + 8u, here); !r) return std::unexpected(r.error());
        const Manifold sphere = Manifold::Sphere(*radius, *seg);
        return *center ? sphere : sphere.Translate({0.0, *radius, 0.0});
    }

    const bool transform = op == "translate" || op == "rotate" || op == "scale";
    const bool boolean_op = op == "union" || op == "difference" || op == "intersection";
    if (!transform && !boolean_op) {
        return bad(here, "unknown op (box, cylinder, cone, sphere, translate, rotate, scale, union, "
                         "difference, intersection)");
    }
    const std::string_view param = op == "translate" ? "offset" : op == "rotate" ? "degrees" : "factor";
    if (transform) {
        if (auto r = only_keys(obj, {"op", param, "children", "child"}, here); !r) {
            return std::unexpected(r.error());
        }
    } else if (auto r = only_keys(obj, {"op", "children", "child"}, here); !r) {
        return std::unexpected(r.error());
    }
    auto children = eval_children(obj, here, depth, ctx);
    if (!children) {
        return std::unexpected(children.error());
    }
    if (op == "translate") {
        auto offset = vec3(obj, "offset", here, -kMaxOffset, kMaxOffset);
        if (!offset) return std::unexpected(offset.error());
        return union_all(*children).Translate(*offset);
    }
    if (op == "rotate") {
        auto deg = vec3(obj, "degrees", here, -3600.0, 3600.0);
        if (!deg) return std::unexpected(deg.error());
        return union_all(*children).Rotate(deg->x, deg->y, deg->z);
    }
    if (op == "scale") {
        auto factor = vec3(obj, "factor", here, -1e4, 1e4, true);
        if (!factor) return std::unexpected(factor.error());
        if (std::abs(factor->x) < 1e-4 || std::abs(factor->y) < 1e-4 || std::abs(factor->z) < 1e-4) {
            return bad(here + ".factor", "components must not be near zero");
        }
        return union_all(*children).Scale(*factor);
    }
    if (op == "union") {
        return union_all(*children);
    }
    if (children->size() == 1) {
        return children->front();
    }
    return Manifold::BatchBoolean(*children, op == "difference" ? manifold::OpType::Subtract
                                                                : manifold::OpType::Intersect);
}

} // namespace yr::asset::recipe_detail
