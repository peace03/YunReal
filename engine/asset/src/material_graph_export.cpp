// Item 214 (Phase E4): material bake export: PNG maps, preview GLB, provenance, Asset Conditioner,
// tile-seam dE check.

#include "yunreal/asset/asset_conditioner.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/material_graph.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_optimize.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

namespace yr::asset {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] f32 linear_to_srgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

[[nodiscard]] u8 to_byte(f32 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

/// Linear sRGB -> CIELAB (D65).
[[nodiscard]] std::array<f64, 3> to_lab(const std::array<f32, 3>& rgb) {
    const f64 r = std::clamp(static_cast<f64>(rgb[0]), 0.0, 1.0);
    const f64 g = std::clamp(static_cast<f64>(rgb[1]), 0.0, 1.0);
    const f64 b = std::clamp(static_cast<f64>(rgb[2]), 0.0, 1.0);
    const f64 x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047;
    const f64 y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b;
    const f64 z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883;
    const auto fn = [](f64 t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (24389.0 / 27.0 * t + 16.0) / 116.0; };
    const f64 fx = fn(x), fy = fn(y), fz = fn(z);
    return {116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)};
}

[[nodiscard]] Result<void> write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return make_error(ErrorCode::IoError, "Cannot write file.", path.string());
    out << text;
    return out ? Result<void>{} : make_error(ErrorCode::IoError, "Write failed.", path.string());
}

[[nodiscard]] std::string q(std::string_view s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        o += c;
    }
    return o + "\"";
}

[[nodiscard]] std::string utf8(const fs::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] std::string hex64(u64 v) {
    return std::format("{:016x}", v);
}

} // namespace

MatSeamStats material_seam_delta_e(std::span<const std::array<f32, 3>> rgb, u32 n) {
    MatSeamStats s;
    if (n < 2 || rgb.size() < usize{n} * n) return s;
    std::vector<std::array<f64, 3>> lab(usize{n} * n);
    for (usize i = 0; i < lab.size(); ++i) lab[i] = to_lab(rgb[i]);
    const auto de = [&](usize a, usize b) {
        const f64 dl = lab[a][0] - lab[b][0], da = lab[a][1] - lab[b][1], db = lab[a][2] - lab[b][2];
        return std::sqrt(dl * dl + da * da + db * db);
    };
    f64 seam = 0.0, inner = 0.0;
    u64 inner_pairs = 0;
    for (u32 y = 0; y < n; ++y) {
        for (u32 x = 0; x < n; ++x) {
            const usize i = usize{y} * n + x;
            const f64 h = de(i, usize{y} * n + (x + 1) % n);
            const f64 v = de(i, usize{(y + 1) % n} * n + x);
            for (const auto [d, wraps] : {std::pair{h, x + 1 == n}, std::pair{v, y + 1 == n}}) {
                if (wraps) {
                    seam += d;
                    s.seam_max = std::max(s.seam_max, d);
                } else {
                    inner += d;
                    ++inner_pairs;
                }
            }
        }
    }
    s.seam_mean = seam / (2.0 * n);
    s.interior_mean = inner / static_cast<f64>(std::max<u64>(inner_pairs, 1));
    s.excess = s.seam_mean - s.interior_mean;
    return s;
}

Result<MatExportReport> export_material_bake(const MatGraph& graph, const MatBakeMaps& m, const MatExportOptions& o) {
    const u32 n = m.size;
    const usize count = usize{n} * n;
    if (n == 0 || m.albedo.size() != count || o.output_dir.empty()) return make_error(ErrorCode::InvalidArgument, "Material export needs maps and an output_dir.");
    MatExportReport rep;
    rep.name = o.name.empty() ? graph.name : o.name;
    rep.graph_hash = graph.hash;
    const fs::path dir = fs::path(std::u8string(reinterpret_cast<const char8_t*>(o.output_dir.data()), o.output_dir.size()));
    std::error_code ec;
    fs::create_directories(dir, ec);

    // Maps -> RGBA8 PNG.
    const auto write_map = [&](std::string_view slot, auto&& texel) -> Result<void> {
        ImageRgba8 img{.width = n, .height = n, .pixels = std::vector<u8>(count * 4)};
        for (usize i = 0; i < count; ++i) {
            const std::array<u8, 4> px = texel(i);
            std::copy(px.begin(), px.end(), img.pixels.begin() + static_cast<std::ptrdiff_t>(i * 4));
        }
        const std::string file = rep.name + "_" + std::string(slot) + ".png";
        if (auto r = write_png_rgba8(utf8(dir / fs::path(file)), img); !r) return r;
        rep.textures.push_back(file);
        return {};
    };
    const auto grey = [](f32 v) { const u8 b = to_byte(v); return std::array<u8, 4>{b, b, b, 255}; };
    if (auto r = write_map("albedo", [&](usize i) {
            return std::array<u8, 4>{to_byte(linear_to_srgb(m.albedo[i][0])), to_byte(linear_to_srgb(m.albedo[i][1])), to_byte(linear_to_srgb(m.albedo[i][2])),
                                     to_byte(m.opacity[i])};
        }); !r) return std::unexpected(r.error());
    if (auto r = write_map("normal", [&](usize i) { return std::array<u8, 4>{to_byte(m.normal[i][0]), to_byte(m.normal[i][1]), to_byte(m.normal[i][2]), 255}; }); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = write_map("orm", [&](usize i) { return std::array<u8, 4>{to_byte(m.ao[i]), to_byte(m.roughness[i]), to_byte(m.metallic[i]), 255}; }); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = write_map("height", [&](usize i) { return grey(m.height[i]); }); !r) return std::unexpected(r.error());
    if (auto r = write_map("mask", [&](usize i) { return grey(m.opacity[i]); }); !r) return std::unexpected(r.error());

    // Seams (albedo and height as grey).
    rep.albedo_seam = material_seam_delta_e(m.albedo, n);
    std::vector<std::array<f32, 3>> h(count);
    for (usize i = 0; i < count; ++i) h[i] = {m.height[i], m.height[i], m.height[i]};
    rep.height_seam = material_seam_delta_e(h, n);
    const std::vector<f32> packed = pack_material_maps(m);
    u64 mh = 1469598103934665603ull;
    for (const f32 v : packed) {
        u32 b = 0;
        std::memcpy(&b, &v, 4);
        for (u32 k = 0; k < 4; ++k) mh = (mh ^ ((b >> (8 * k)) & 0xFFu)) * 1099511628211ull;
    }
    rep.maps_hash = mh;

    // Preview: 1 m plane (y up), one material. The conditioner clamps base colour factors to 0.9,
    // so the preview multiplies the baked albedo by 0.9 instead of being "fixed" by it.
    SceneAsset scene;
    MeshAsset plane{.name = rep.name + "_plane"};
    for (u32 k = 0; k < 4; ++k) {
        const f32 x = (k & 1u) ? 0.5f : -0.5f;
        const f32 z = (k & 2u) ? 0.5f : -0.5f;
        plane.vertices.push_back({.position = {x, 0.0f, z}, .normal = {0.0f, 1.0f, 0.0f}, .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
                                  .uv0 = {x + 0.5f, z + 0.5f}});
    }
    plane.indices = {0, 2, 1, 1, 2, 3};
    plane.submeshes.push_back({.first_index = 0, .index_count = 6, .material_index = 0});
    scene.meshes.push_back(std::move(plane));
    const f32 metal_max = *std::ranges::max_element(m.metallic);
    scene.materials.push_back({.name = rep.name, .base_color_factor = {0.9f, 0.9f, 0.9f, 1.0f}, .metallic_factor = metal_max > 0.0f ? 1.0f : 0.0f,
                               .roughness_factor = 1.0f, .base_color_texture = rep.name + "_albedo.png", .normal_texture = rep.name + "_normal.png",
                               .metallic_roughness_texture = rep.name + "_orm.png", .occlusion_texture = rep.name + "_orm.png"});
    scene.instances.push_back({});
    auto glb = encode_scene_glb(scene);
    if (!glb) return std::unexpected(glb.error());
    const fs::path glb_path = dir / fs::path(rep.name + ".glb");
    {
        std::ofstream out(glb_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(glb->data()), static_cast<std::streamsize>(glb->size()));
        if (!out) return make_error(ErrorCode::IoError, "Cannot write preview GLB.", utf8(glb_path));
    }
    rep.glb_path = utf8(glb_path);

    const std::string prov = std::format(
        "{{\n  \"format\": \"yun.material_provenance\",\n  \"version\": \"1.0\",\n  \"asset\": {},\n  \"generator\": \"yr::asset::bake_material_graph 1.0 "
        "(item 214; noise: FastNoise Lite v1.1.1 MIT)\",\n  \"license\": \"self-generated\",\n  \"graph\": {},\n  \"graph_format\": {},\n"
        "  \"graph_hash\": \"{}\",\n  \"seed\": {},\n  \"size\": {},\n  \"maps_hash\": \"{}\",\n  \"textures\": [{}],\n"
        "  \"external_assets\": []\n}}\n",
        q(rep.name), q(o.source_path), q(graph.source_format), hex64(graph.hash), graph.seed, n, hex64(rep.maps_hash),
        [&] {
            std::string t;
            for (const auto& f : rep.textures) t += (t.empty() ? "" : ", ") + q(f);
            return t;
        }());
    const fs::path prov_path = dir / fs::path(rep.name + ".material_provenance.json");
    if (auto r = write_text(prov_path, prov); !r) return std::unexpected(r.error());
    rep.provenance_path = utf8(prov_path);

    if (o.run_conditioner) {
        AssetConditionOptions co;
        co.source_path = rep.glb_path;
        co.output_dir = utf8(dir / "conditioned");
        co.name = rep.name;
        co.collider = "none";
        co.lods = false;
        co.license = {.spdx = "self-generated", .author = "YunReal E4 material graph", .source_url = o.source_path, .title = rep.name};
        auto cr = condition_asset(co);
        if (!cr) return std::unexpected(cr.error());
        rep.material_fixes = static_cast<u32>(cr->material_fixes.size());
        rep.condition_warnings = cr->warnings;
        rep.condition_report_path = utf8(dir / "conditioned" / fs::path(rep.name + ".condition_report.json"));
        rep.conditioner_passed = cr->material_fixes.empty() && cr->warnings.empty() && !cr->provenance_path.empty();
    }
    return rep;
}

std::string to_json(const MatExportReport& r) {
    std::string tex;
    for (const auto& t : r.textures) tex += (tex.empty() ? "" : ", ") + q(t);
    std::string warn;
    for (const auto& w : r.condition_warnings) warn += (warn.empty() ? "" : ", ") + q(w);
    const auto seam = [](const MatSeamStats& s) {
        return std::format("{{\"seam_mean\": {:.4f}, \"interior_mean\": {:.4f}, \"excess\": {:.4f}, \"seam_max\": {:.4f}}}", s.seam_mean, s.interior_mean,
                           s.excess, s.seam_max);
    };
    return std::format(
        "{{\"name\": {}, \"textures\": [{}], \"glb_path\": {}, \"provenance_path\": {}, \"condition_report_path\": {}, \"conditioner_passed\": {}, "
        "\"material_fixes\": {}, \"condition_warnings\": [{}], \"albedo_seam\": {}, \"height_seam\": {}, \"graph_hash\": \"{}\", \"maps_hash\": \"{}\"}}",
        q(r.name), tex, q(r.glb_path), q(r.provenance_path), q(r.condition_report_path), r.conditioner_passed ? "true" : "false", r.material_fixes, warn,
        seam(r.albedo_seam), seam(r.height_seam), hex64(r.graph_hash), hex64(r.maps_hash));
}

} // namespace yr::asset
