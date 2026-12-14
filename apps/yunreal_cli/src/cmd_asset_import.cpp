#include "cmd_asset_import.hpp"

#include "yunreal/asset/asset_importer.hpp"

#include <charconv>
#include <cmath>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>

namespace yr::cli {

int handle_asset(std::span<std::string_view> args) {
    if (args.empty() || args[0] != "import") {
        std::cerr << "Error: usage: yunreal_cli asset import <gltf_path> --out <dir> "
                     "[--name <id>] [--target-height <m>] [--no-bottom-pivot] [--no-collider] [--node <name>]... "
                     "[--card-keep <0..1>] [--card-count <n>] [--card-grow <s>] [--card-seed <n>] "
                     "[--card-material <name>]... [--simplify <0..1>] [--exclude-material <name>]... "
                     "[--vertex-colors keep|drop|wind_tree|wind_plant] [--alpha-to-mask] [--alpha-cutoff <c>] "
                     "[--alpha-map <material>=<path>]... [--auto-alpha-maps] "
                     "[--alpha-mode <material>=OPAQUE|MASK|BLEND]... "
                     "[--uv-transform <material>=<offset_u>,<offset_v>,<scale_u>,<scale_v>[,<rotation_rad>]]...\n";
        return 1;
    }
    yr::asset::AssetImportOptions opts;
    auto& po = opts.process;
    const auto number = [](std::string_view flag, const std::string& v, auto& out) {
        const auto r = std::from_chars(v.data(), v.data() + v.size(), out);
        if (r.ec != std::errc{} || r.ptr != v.data() + v.size()) {
            std::cerr << "Error: " << flag << " needs a number.\n";
            return false;
        }
        return true;
    };
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = args[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: " << a << " requires a value.\n";
                return false;
            }
            out = std::string(args[++i]);
            return true;
        };
        if (a == "--out") {
            if (!value(opts.output_dir)) return 1;
        } else if (a == "--name") {
            if (!value(opts.prefab_name)) return 1;
        } else if (a == "--target-height") {
            std::string v;
            if (!value(v)) return 1;
            f32 h = 0.0f;
            const auto r = std::from_chars(v.data(), v.data() + v.size(), h);
            if (r.ec != std::errc{} || r.ptr != v.data() + v.size() || !std::isfinite(h) || h < 0.0f) {
                std::cerr << "Error: --target-height must be a finite number >= 0.\n";
                return 1;
            }
            opts.target_height_meters = h;
        } else if (a == "--no-bottom-pivot") {
            opts.align_bottom_pivot = false;
        } else if (a == "--no-collider") {
            opts.generate_collider = false;
        } else if (a == "--card-keep" || a == "--card-count" || a == "--card-grow" || a == "--card-seed" ||
                   a == "--simplify" || a == "--alpha-cutoff") {
            std::string v;
            if (!value(v)) return 1;
            const bool ok = a == "--card-keep"    ? number(a, v, po.card_keep_ratio)
                            : a == "--card-count" ? number(a, v, po.card_target_count)
                            : a == "--card-grow"  ? number(a, v, po.card_grow)
                            : a == "--card-seed"  ? number(a, v, po.card_seed)
                            : a == "--simplify"   ? number(a, v, po.simplify_ratio)
                                                  : number(a, v, po.alpha_cutoff);
            if (!ok) return 1;
        } else if (a == "--card-material" || a == "--exclude-material" || a == "--node") {
            std::string v;
            if (!value(v)) return 1;
            (a == "--card-material" ? po.card_materials
             : a == "--node"        ? po.include_nodes
                                    : po.exclude_materials).push_back(v);
        } else if (a == "--vertex-colors") {
            std::string v;
            if (!value(v)) return 1;
            auto mode = yr::asset::parse_vertex_color_mode(v);
            if (!mode) {
                std::cerr << "Error: " << mode.error().message << '\n';
                return 1;
            }
            po.vertex_colors = *mode;
        } else if (a == "--alpha-to-mask") {
            po.alpha_to_mask = true;
        } else if (a == "--auto-alpha-maps") {
            po.auto_alpha_maps = true;
        } else if (a == "--alpha-map") {
            std::string v;
            if (!value(v)) return 1;
            const auto eq = v.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 == v.size()) {
                std::cerr << "Error: --alpha-map needs <material>=<path>.\n";
                return 1;
            }
            po.alpha_maps[v.substr(0, eq)] = v.substr(eq + 1);
        } else if (a == "--alpha-mode") {
            std::string v;
            if (!value(v)) return 1;
            const auto eq = v.find('=');
            const std::string mode = eq == std::string::npos ? std::string() : v.substr(eq + 1);
            if (eq == 0 || (mode != "OPAQUE" && mode != "MASK" && mode != "BLEND")) {
                std::cerr << "Error: --alpha-mode needs <material>=OPAQUE|MASK|BLEND.\n";
                return 1;
            }
            po.material_alpha_modes[v.substr(0, eq)] = mode;
        } else if (a == "--uv-transform") {
            std::string v;
            if (!value(v)) return 1;
            const auto eq = v.find('=');
            std::vector<f32> n;
            for (size_t at = eq == std::string::npos ? v.size() : eq + 1; at < v.size();) {
                const size_t comma = std::min(v.find(',', at), v.size());
                f32 x = 0.0f;
                const auto r = std::from_chars(v.data() + at, v.data() + comma, x);
                if (r.ec != std::errc{} || r.ptr != v.data() + comma) {
                    n.clear();
                    break;
                }
                n.push_back(x);
                at = comma + 1;
            }
            if (eq == 0 || eq == std::string::npos || (n.size() != 4u && n.size() != 5u)) {
                std::cerr << "Error: --uv-transform needs <material>=<ou>,<ov>,<su>,<sv>[,<rotation_rad>].\n";
                return 1;
            }
            const yr::asset::MaterialUvTransform t{.offset = {n[0], n[1]}, .scale = {n[2], n[3]},
                                                   .rotation = n.size() == 5u ? n[4] : 0.0f};
            if (auto m = yr::asset::uv_transform_matrix(t); !m) {
                std::cerr << "Error: --uv-transform: " << m.error().message << '\n';
                return 1;
            }
            po.material_uv_transforms[v.substr(0, eq)] = t;
        } else if (!a.starts_with("--") && opts.source_gltf_path.empty()) {
            opts.source_gltf_path = std::string(a);
        } else {
            std::cerr << "Error: unknown argument for asset import: " << a << '\n';
            return 1;
        }
    }
    if (opts.source_gltf_path.empty() || opts.output_dir.empty()) {
        std::cerr << "Error: <gltf_path> and --out <dir> are required for asset import.\n";
        return 1;
    }

    auto res = yr::asset::import_gltf_asset(opts);
    if (!res) {
        std::string err_msg;
        (void)glz::write_json(res.error().message, err_msg);
        std::cerr << "Error: asset import failed: " << res.error().message << '\n';
        std::cout << "{\"ok\":false,\"error\":" << err_msg << "}\n";
        return 1;
    }
    std::cout << "{\"ok\":true,\"report\":" << yr::asset::to_json(*res) << "}\n";
    return 0;
}

} // namespace yr::cli
