#include "cmd_trellis.hpp"

#include "yunreal/asset/generated_asset.hpp"

#include <charconv>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>

namespace yr::cli {

namespace {

int usage() {
    std::cerr << "Usage: yunreal_cli trellis import <model.glb> --out <dir> [--name <id>] "
                 "[--max-triangles <n>] [--albedo|--normal|--metallic-roughness|--emissive|--occlusion <png|jpg>] "
                 "[--target-height <m>] [--no-prefab] [--overwrite]\n";
    return 1;
}

template <class T>
bool parse_number(std::string_view text, T& out) {
    const auto r = std::from_chars(text.data(), text.data() + text.size(), out);
    return r.ec == std::errc{} && r.ptr == text.data() + text.size();
}

/// argv is in the ANSI code page on Windows; the asset API takes UTF-8.
std::string utf8_arg(std::string_view arg) {
    const std::u8string u8 = std::filesystem::path(arg).u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

} // namespace

int handle_trellis(std::span<std::string_view> args) {
    if (args.empty() || args[0] != "import") {
        return usage();
    }
    asset::GeneratedAssetOptions options;
    for (usize i = 1; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (a == "--overwrite") {
            options.overwrite = true;
            continue;
        }
        if (a == "--no-prefab") {
            options.generate_prefab = false;
            continue;
        }
        if (!a.starts_with("--")) {
            if (!options.source_glb.empty()) {
                return usage();
            }
            options.source_glb = utf8_arg(a);
            continue;
        }
        if (i + 1 >= args.size()) {
            return usage();
        }
        const std::string_view value = args[++i];
        if (a == "--out") options.output_dir = utf8_arg(value);
        else if (a == "--name") options.name = utf8_arg(value);
        else if (a == "--albedo") options.albedo = utf8_arg(value);
        else if (a == "--normal") options.normal = utf8_arg(value);
        else if (a == "--metallic-roughness") options.metallic_roughness = utf8_arg(value);
        else if (a == "--emissive") options.emissive = utf8_arg(value);
        else if (a == "--occlusion") options.occlusion = utf8_arg(value);
        else if (a == "--max-triangles") {
            if (!parse_number(value, options.max_triangles)) return usage();
        } else if (a == "--target-height") {
            if (!parse_number(value, options.target_height_meters)) return usage();
        } else {
            return usage();
        }
    }
    if (options.source_glb.empty() || options.output_dir.empty()) {
        return usage();
    }
    const auto report = asset::convert_generated_asset(options);
    if (!report) {
        std::string message;
        (void)glz::write_json(report.error().message, message);
        std::cerr << "Error: " << report.error().message << '\n';
        std::cout << "{\"ok\":false,\"error\":" << message << "}\n";
        return 1;
    }
    std::cout << "{\"ok\":true,\"report\":" << asset::to_json(*report) << "}\n";
    return 0;
}

} // namespace yr::cli
