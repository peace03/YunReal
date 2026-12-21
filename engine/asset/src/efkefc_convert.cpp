#include "yunreal/asset/efkefc_convert.hpp"

#include <glaze/glaze.hpp>
#include <stb_image.h> // stbi_zlib_decode_malloc (implementation in image_io.cpp)

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <numbers>

namespace yr::asset {

const EfkElement* EfkElement::child(std::string_view n) const noexcept {
    for (const auto& c : children) {
        if (c.name == n) return &c;
    }
    return nullptr;
}

const EfkElement* EfkElement::find(std::string_view path) const noexcept {
    const EfkElement* e = this;
    while (e && !path.empty()) {
        const usize slash = path.find('/');
        e = e->child(path.substr(0, slash));
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return e;
}

namespace {

struct Reader {
    std::span<const u8> d;
    usize p = 0;
    bool ok = true;
    template <typename T>
    T get() {
        T v{};
        if (p + sizeof(T) > d.size()) {
            ok = false;
            return v;
        }
        std::memcpy(&v, d.data() + p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        const u16 n = get<u16>();
        if (!ok || p + n > d.size()) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(d.data() + p), n);
        p += n;
        return s;
    }
};

[[nodiscard]] bool read_tree(Reader& r, const std::vector<std::string>& keys, const std::vector<std::string>& values,
                             std::vector<EfkElement>& out, int depth) {
    if (depth > 64) return false;
    const i16 count = r.get<i16>();
    for (i16 i = 0; r.ok && i < count; ++i) {
        EfkElement e;
        const i16 k = r.get<i16>();
        if (k < 0 || static_cast<usize>(k) >= keys.size()) return false;
        e.name = keys[static_cast<usize>(k)];
        if (r.get<i32>() != 0) {
            const i16 v = r.get<i16>();
            if (v < 0 || static_cast<usize>(v) >= values.size()) return false;
            e.value = values[static_cast<usize>(v)];
        }
        if (r.get<i32>() != 0 && !read_tree(r, keys, values, e.children, depth + 1)) return false;
        out.push_back(std::move(e));
    }
    return r.ok;
}

/// Dictionary: i16 count, then (u16-length UTF-8 string, i16 id) pairs.
[[nodiscard]] bool read_dict(Reader& r, std::vector<std::string>& out) {
    const i16 count = r.get<i16>();
    for (i16 i = 0; r.ok && i < count; ++i) {
        std::string s = r.str();
        const i16 id = r.get<i16>();
        if (id < 0 || id > 8192) return false;
        if (out.size() <= static_cast<usize>(id)) out.resize(static_cast<usize>(id) + 1);
        out[static_cast<usize>(id)] = std::move(s);
    }
    return r.ok;
}

// ---- value helpers (Effekseer editor defaults when an element is omitted) ----

[[nodiscard]] f64 num(const EfkElement* e, f64 fallback) {
    if (!e || e->value.empty()) return fallback;
    char* end = nullptr;
    const f64 v = std::strtod(e->value.c_str(), &end);
    return end != e->value.c_str() ? v : fallback;
}

[[nodiscard]] bool flag(const EfkElement* e) { return e && (e->value == "True" || e->value == "true" || e->value == "1"); }

struct Range {
    f64 lo = 0.0;
    f64 hi = 0.0;
    [[nodiscard]] f64 mid() const { return 0.5 * (lo + hi); }
    [[nodiscard]] f64 half() const { return 0.5 * std::abs(hi - lo); }
};

/// FloatWithRandom / IntWithRandom: Max / Min (Center when only it is set), default `d`.
[[nodiscard]] Range range(const EfkElement* e, f64 d) {
    if (!e) return {d, d};
    const f64 c = num(e->child("Center"), d);
    return {num(e->child("Min"), c), num(e->child("Max"), c)};
}

[[nodiscard]] std::array<Range, 3> vec_range(const EfkElement* e, f64 d) {
    if (!e) return {Range{d, d}, Range{d, d}, Range{d, d}};
    return {range(e->child("X"), d), range(e->child("Y"), d), range(e->child("Z"), d)};
}

[[nodiscard]] f64 srgb_to_linear(f64 c) {
    c = std::clamp(c, 0.0, 1.0);
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

/// Value.Color (R/G/B/A ints, default 255) or ColorWithRandom (channel ranges) -> linear RGBA.
[[nodiscard]] std::array<f64, 4> color(const EfkElement* e) {
    std::array<f64, 4> c{};
    static constexpr std::array<std::string_view, 4> kCh{"R", "G", "B", "A"};
    for (usize i = 0; i < 4; ++i) {
        const EfkElement* ch = e ? e->child(kCh[i]) : nullptr;
        const f64 v = (ch && !ch->children.empty() ? range(ch, 255.0).mid() : num(ch, 255.0)) / 255.0;
        c[i] = i < 3 ? srgb_to_linear(v) : std::clamp(v, 0.0, 1.0);
    }
    return c;
}

[[nodiscard]] std::string fmt(f64 v) { return std::format("{:.6g}", std::isfinite(v) ? v : 0.0); }
[[nodiscard]] std::string fmt3(const std::array<f64, 3>& v) { return std::format("[{}, {}, {}]", fmt(v[0]), fmt(v[1]), fmt(v[2])); }
[[nodiscard]] std::string fmt4(const std::array<f64, 4>& v) {
    return std::format("[{}, {}, {}, {}]", fmt(v[0]), fmt(v[1]), fmt(v[2]), fmt(v[3]));
}

struct Walk {
    EfkConvertReport& rep;
    std::vector<std::string> layers_json;
    f64 extent = 0.5;

    /// `parent_alive`: instances of the parent node alive at steady state; `parent_moves`: an
    /// ancestor has its own motion (spin / velocity) that the layer cannot inherit.
    void node(const EfkElement& n, const std::string& path, f64 parent_alive, bool parent_moves) {
        ++rep.nodes;
        const EfkElement* cv = n.child("CommonValues");
        const Range life = range(cv ? cv->child("Life") : nullptr, 100.0);
        const EfkElement* gen_el = cv ? cv->find("Generation/GenerationTime") : nullptr;
        if (!gen_el && cv) gen_el = cv->child("GenerationTime"); // legacy (pre-1.70) projects
        const Range gen = range(gen_el, 1.0);
        const bool infinite = flag(cv ? cv->find("MaxGeneration/Infinite") : nullptr);
        const f64 max_gen = num(cv ? cv->find("MaxGeneration/Value") : nullptr, 1.0);
        const f64 per_parent = std::min(infinite ? 1e9 : max_gen, life.mid() / std::max(gen.mid(), 1e-3));
        const f64 alive = parent_alive * std::max(per_parent, 1.0);

        const EfkElement* loc = n.child("LocationValues");
        const f64 loc_type = num(loc ? loc->child("Type") : nullptr, 0.0);
        const EfkElement* rot = n.child("RotationValues");
        const bool spins = rot && num(rot->child("Type"), 0.0) != 0.0;
        const bool own_motion = spins || (loc_type == 1.0 && loc->find("PVA/Velocity") != nullptr);

        const EfkElement* dv = n.child("DrawingValues");
        const i32 type = static_cast<i32>(num(dv ? dv->child("Type") : nullptr, 2.0));
        const std::string name = n.child("Name") ? n.child("Name")->value : std::string("node");
        const std::string my_path = path.empty() ? name : path + "/" + name;
        if (type == 2 || type == 3 || type == 6) emit(n, my_path, type, life, gen, infinite, max_gen, parent_alive, alive, parent_moves);
        else if (type != 0) rep.warnings.push_back(std::format("node '{}': drawing type {} (ring / model) not converted", my_path, type));
        if (const EfkElement* ch = n.child("Children")) {
            for (const EfkElement& c : ch->children) {
                if (c.name == "Node") node(c, my_path, alive, parent_moves || own_motion);
            }
        }
    }

    void emit(const EfkElement& n, const std::string& path, i32 type, Range life, Range gen, bool infinite, f64 max_gen,
              f64 parent_alive, f64 alive, bool parent_moves) {
        ++rep.drawing_nodes;
        EfkLayerReport lr;
        lr.node = path;
        lr.drawing = type == 2 ? "sprite" : (type == 3 ? "ribbon" : "track");
        const bool trail = type != 2;
        const f64 life_s = life.mid() / 60.0;
        lr.lifetime_sec = std::clamp(life_s, 0.01, 60.0);
        lr.alive_estimate = alive;
        const f64 jitter = life.hi > 0.0 ? std::clamp(1.0 - life.lo / life.hi, 0.0, 1.0) : 0.0;

        // Emitter from the position / velocity / acceleration of the node (per 60 Hz frame).
        const EfkElement* loc = n.child("LocationValues");
        const f64 loc_type = num(loc ? loc->child("Type") : nullptr, 0.0);
        std::array<Range, 3> p{}, v{}, a{};
        if (loc_type == 0.0) {
            static constexpr std::array<std::string_view, 3> kAxis{"Fixed/Location/X", "Fixed/Location/Y", "Fixed/Location/Z"};
            for (usize i = 0; i < 3; ++i) {
                const f64 x = num(loc ? loc->find(kAxis[i]) : nullptr, 0.0);
                p[i] = {x, x};
            }
        } else if (loc_type == 1.0) {
            p = vec_range(loc->find("PVA/Location"), 0.0);
            v = vec_range(loc->find("PVA/Velocity"), 0.0);
            a = vec_range(loc->find("PVA/Acceleration"), 0.0);
        } else {
            lr.dropped.push_back(std::format("LocationValues type {} (easing / curve / NURBS / view offset)", loc_type));
        }
        if (n.find("LocationAbsValues/Type") || n.find("LocationAbsValues/LocalForceField1")) lr.dropped.push_back("LocationAbsValues (gravity / force fields)");
        if (n.find("GenerationLocationValues/Type")) lr.dropped.push_back("GenerationLocationValues (spawn shape)");
        if (parent_moves) lr.dropped.push_back("motion inherited from moving / spinning parent nodes (the layer emits from a fixed point)");
        if (n.find("RotationValues/Type")) lr.dropped.push_back("RotationValues (particle rotation)");

        std::array<f64, 3> pos{p[0].mid(), p[1].mid(), p[2].mid()};
        const f64 radius = std::max({p[0].half(), p[1].half(), p[2].half()});
        std::array<f64, 3> vel{v[0].mid() * 60.0, v[1].mid() * 60.0, v[2].mid() * 60.0};
        const f64 vlen = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
        std::array<f64, 3> dir{0.0, 1.0, 0.0};
        if (vlen > 1e-6) dir = {vel[0] / vlen, vel[1] / vlen, vel[2] / vlen};
        // Velocity box -> speed range along dir and a cone spread from the lateral half-ranges.
        const f64 along = (std::abs(dir[0]) * v[0].half() + std::abs(dir[1]) * v[1].half() + std::abs(dir[2]) * v[2].half()) * 60.0;
        const f64 lateral = std::sqrt(std::max(0.0, (v[0].half() * v[0].half() + v[1].half() * v[1].half() + v[2].half() * v[2].half()) * 3600.0 - along * along));
        const f64 spread = vlen > 1e-6 ? std::clamp(std::atan2(lateral, vlen) / (0.5 * std::numbers::pi), 0.0, 2.0) : (lateral > 0.0 ? 2.0 : 0.0);
        const f64 smin = std::max(0.0, vlen - along);
        const f64 smax = std::max(smin, vlen > 1e-6 ? vlen + along : lateral);
        const std::array<f64, 3> gravity{a[0].mid() * 3600.0, a[1].mid() * 3600.0, a[2].mid() * 3600.0};

        // Size: sprite edge = scale (unit quad), ribbon / track width.
        const EfkElement* sc = n.child("ScalingValues");
        const f64 sc_type = num(sc ? sc->child("Type") : nullptr, 0.0);
        f64 scale = 1.0;
        if (sc_type == 3.0) scale = range(sc->find("SinglePVA/Scale"), 1.0).mid();
        else if (sc_type == 0.0) scale = num(sc ? sc->find("Fixed/Scale/X") : nullptr, 1.0);
        else lr.dropped.push_back(std::format("ScalingValues type {} (scale animation)", sc_type));
        const EfkElement* dv = n.child("DrawingValues");
        f64 width = scale;
        if (type == 3) {
            const f64 l = num(dv ? dv->find("Ribbon/Position_Fixed_L") : nullptr, -0.5);
            const f64 r = num(dv ? dv->find("Ribbon/Position_Fixed_R") : nullptr, 0.5);
            width = std::abs(r - l) * scale;
        } else if (type == 6) {
            width = num(dv ? dv->find("Track/TrackSizeMiddle_Fixed") : nullptr, 1.0) * scale;
            lr.dropped.push_back("track front / back widths (constant middle width used)");
        }

        // Colour: sprite / ribbon ColorAll, track the centre colour.
        const EfkElement* col = dv ? dv->child(type == 6 ? "TrailColorCenter" : "ColorAll") : nullptr;
        const f64 ctype = num(col ? col->child("Type") : nullptr, 0.0);
        std::array<f64, 4> c0 = color(col ? col->child("Fixed") : nullptr);
        std::array<f64, 4> c1 = c0;
        if (ctype == 2.0) {
            c0 = color(col->find("Easing/Start"));
            c1 = color(col->find("Easing/End"));
        } else if (ctype == 1.0) {
            c0 = c1 = color(col->child("Random"));
            lr.dropped.push_back("random colour (mid value used)");
        } else if (ctype != 0.0) {
            lr.dropped.push_back("colour curve / gradient (white used)");
            c0 = c1 = {1.0, 1.0, 1.0, 1.0};
        }
        if (type == 6) {
            c1[3] = 0.0; // tail end of a track fades out
            lr.dropped.push_back("track edge colours (left / right / middle)");
        }
        const EfkElement* rc = n.child("RendererCommonValues");
        const f64 blend = num(rc ? rc->child("AlphaBlend") : nullptr, 1.0);
        if (blend != 1.0 && blend != 2.0) lr.dropped.push_back(std::format("alpha blend {} (alpha used)", blend));
        const f64 emissive = num(rc ? rc->child("EmissiveScaling") : nullptr, 1.0);
        if (const EfkElement* tex = rc ? rc->child("ColorTexture") : nullptr; tex && !tex->value.empty()) {
            lr.dropped.push_back("texture '" + tex->value + "' (procedural soft mask used)");
        }
        if (rc && (rc->child("FadeInType") || rc->child("FadeOutType"))) lr.dropped.push_back("fade in / out frames");
        if (rc && rc->child("Material")) lr.dropped.push_back("custom material");

        const bool burst = !infinite && max_gen * gen.mid() < life.mid();
        const f64 count_f = trail ? std::max(parent_alive, 1.0) : alive;
        lr.count = static_cast<u32>(std::clamp(std::round(count_f), 1.0, 262144.0));
        if (trail && lr.count == 1) {
            // Engine runtime VFX draws nothing for a ribbon layer with count 1 (item 214 LOG, remaining issue).
            lr.count = 2;
            lr.dropped.push_back("single ribbon raised to 2 (engine ribbon layers with count 1 do not draw)");
        }
        lr.color_start = c0;
        lr.color_end = c1;
        lr.layer = std::format("l{}_{}", rep.layers, n.child("Name") ? n.child("Name")->value : std::string("node"));
        for (char& ch : lr.layer) {
            if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_') ch = '_';
        }
        const u32 points = static_cast<u32>(std::clamp(std::round(life.mid() / std::max(gen.mid(), 1e-3)), 2.0, 64.0));
        std::string j = std::format(
            "    {{ \"name\": \"{}\", \"renderer\": \"{}\", \"count\": {}, \"lifetime_sec\": {}, \"lifetime_jitter\": {},\n"
            "      \"emission\": \"{}\", \"blend\": \"{}\", \"intensity\": {}, \"mask\": \"soft\",\n"
            "      \"emitter\": {{ \"shape\": \"{}\", \"position\": {}, \"radius\": {}, \"direction\": {}, \"spread\": {}, \"speed\": [{}, {}] }},\n"
            "      \"forces\": {{ \"gravity\": {} }},\n"
            "      \"size\": [{}, {}], \"color_start\": {}, \"color_end\": {}",
            lr.layer, trail ? "ribbon" : "sprite", lr.count, fmt(lr.lifetime_sec), fmt(jitter), burst ? "burst" : "continuous",
            blend == 2.0 ? "additive" : "alpha", fmt(std::clamp(emissive, 0.0, 64.0)), radius > 0.0 ? "sphere" : "point", fmt3(pos), fmt(radius),
            fmt3(dir), fmt(spread), fmt(smin), fmt(smax), fmt3(gravity), fmt(width), fmt(width), fmt4(c0), fmt4(c1));
        if (trail) j += std::format(", \"ribbon_points\": {}", points);
        j += " }";
        layers_json.push_back(std::move(j));
        extent = std::max({extent, smax * lr.lifetime_sec * 0.6, std::abs(pos[0]) + radius, std::abs(pos[2]) + radius});
        ++rep.layers;
        rep.layer_reports.push_back(std::move(lr));
    }
};

} // namespace

Result<EfkefcFile> read_efkefc(std::span<const u8> bytes) {
    if (bytes.size() < 8 || std::memcmp(bytes.data(), "EFKE", 4) != 0) {
        return make_error(ErrorCode::ParseError, "Not an .efkefc file (missing EFKE header).");
    }
    EfkefcFile f;
    Reader r{bytes, 4};
    f.version = r.get<i32>();
    std::span<const u8> edit;
    while (r.ok && r.p + 8 <= bytes.size()) {
        std::string tag(reinterpret_cast<const char*>(bytes.data() + r.p), 4);
        r.p += 4;
        const i32 n = r.get<i32>();
        if (n < 0 || r.p + static_cast<usize>(n) > bytes.size()) return make_error(ErrorCode::ParseError, ".efkefc chunk overruns the file", tag);
        if (tag == "EDIT") edit = bytes.subspan(r.p, static_cast<usize>(n));
        f.chunks.push_back(std::move(tag));
        r.p += static_cast<usize>(n);
    }
    if (edit.empty()) return make_error(ErrorCode::UnsupportedFeature, ".efkefc has no EDIT chunk (runtime-only file): nothing to convert.");
    int out_len = 0;
    char* raw = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(edit.data()), static_cast<int>(edit.size()), &out_len);
    if (!raw) return make_error(ErrorCode::ParseError, ".efkefc EDIT chunk is not valid zlib data.");
    const std::vector<u8> xml(reinterpret_cast<const u8*>(raw), reinterpret_cast<const u8*>(raw) + out_len);
    std::free(raw);
    Reader t{xml};
    std::vector<std::string> keys, values;
    std::vector<EfkElement> roots;
    if (!read_dict(t, keys) || !read_dict(t, values) || !read_tree(t, keys, values, roots, 0) || roots.empty()) {
        return make_error(ErrorCode::ParseError, ".efkefc EDIT tree is malformed.");
    }
    f.project = std::move(roots.front());
    return f;
}

Result<EfkefcFile> load_efkefc(const std::string& path) {
    const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Cannot open .efkefc file.", path);
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return read_efkefc(bytes);
}

Result<EfkConvertResult> convert_efkefc_to_vfx_recipe(const EfkefcFile& file, std::string_view name) {
    EfkConvertResult out;
    out.report.name = std::string(name);
    Walk w{out.report, {}};
    const EfkElement* root_children = file.project.find("Root/Children");
    if (!root_children) return make_error(ErrorCode::ParseError, ".efkefc project has no Root/Children.");
    for (const EfkElement& c : root_children->children) {
        if (c.name == "Node") w.node(c, "", 1.0, false);
    }
    if (w.layers_json.empty()) return make_error(ErrorCode::UnsupportedFeature, "No sprite / ribbon / track node to convert.", std::string(name));
    if (file.project.find("Root/Children/Node/CommonValues/Generation/Trigger")) out.report.warnings.push_back("generation triggers ignored");
    const f64 e = std::clamp(w.extent, 0.5, 50.0);
    std::string j = std::format("{{\n  \"version\": \"0\",\n  \"name\": \"{}\",\n"
                                "  \"prewarm_sec\": 2.0,\n  \"bounds\": {{ \"min\": [{}, 0, {}], \"max\": [{}, {}, {}] }},\n  \"layers\": [\n",
                                std::string(name), fmt(-e), fmt(-e), fmt(e), fmt(2.0 * e), fmt(e));
    for (usize i = 0; i < w.layers_json.size(); ++i) j += w.layers_json[i] + (i + 1 < w.layers_json.size() ? ",\n" : "\n");
    j += "  ]\n}\n";
    out.recipe_json = std::move(j);
    return out;
}

std::string to_json(const EfkConvertReport& report) {
    std::string s;
    if (glz::write_json(report, s)) return "{}";
    return s;
}

} // namespace yr::asset
