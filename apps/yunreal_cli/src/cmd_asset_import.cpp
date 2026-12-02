#include "cmd_asset_import.hpp"

#include "yunreal/asset/asset_importer.hpp"

#include <charconv>
#include <cmath>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>

namespace yr::cli {

int handle_asset(std::span<std::string_view> args) {
    if (args.empty() || args[0] != "import") {
        std::cerr << "Error: usage: yunreal_cli asset import <gltf_path> --out <dir> "
                     "[--name <id>] [--target-height <m>] [--no-bottom-pivot] [--no-collider]\n";
        return 1;
    }
    yr::asset::AssetImportOptions opts;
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
