#include "hlod_baker.hpp"

#include <charconv>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>

namespace yr::cli {

namespace {

constexpr const char* kUsage = "Error: usage: yunreal_cli hlod bake --scene <scene.yun.scene.json> "
                               "[--tile-size 64] [--max-atlas 4096] [--ratio 0.25] [--masked-ratio 1.0]\n";

template <typename T>
[[nodiscard]] bool parse_number(std::string_view s, T& out) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

} // namespace

int handle_hlod(std::span<std::string_view> args) {
    if (args.empty() || args[0] != "bake") {
        std::cerr << kUsage;
        return 1;
    }
    HlodBakeOptions opts;
    std::string scene;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = args[i];
        if (i + 1 >= args.size()) {
            std::cerr << "Error: " << a << " requires a value.\n" << kUsage;
            return 1;
        }
        const auto v = args[++i];
        bool ok = true;
        if (a == "--scene") {
            scene = std::string(v);
        } else if (a == "--tile-size") {
            ok = parse_number(v, opts.tile_size);
        } else if (a == "--max-atlas") {
            ok = parse_number(v, opts.max_atlas_size);
        } else if (a == "--ratio") {
            ok = parse_number(v, opts.ratio);
        } else if (a == "--masked-ratio") {
            ok = parse_number(v, opts.masked_ratio);
        } else {
            std::cerr << "Error: unknown argument for hlod bake: " << a << '\n' << kUsage;
            return 1;
        }
        if (!ok) {
            std::cerr << "Error: invalid number for " << a << ": " << v << '\n';
            return 1;
        }
    }
    if (scene.empty()) {
        std::cerr << kUsage;
        return 1;
    }
    opts.scene = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(scene.data()), scene.size()));
    auto res = bake_hlod(opts);
    if (!res) {
        std::string msg;
        (void)glz::write_json(describe(res.error()), msg);
        std::cerr << "Error: hlod bake failed: " << describe(res.error()) << '\n';
        std::cout << "{\"ok\":false,\"error\":" << msg << "}\n";
        return 1;
    }
    for (const std::string& w : res->warnings) std::cerr << "Warning: hlod bake: " << w << '\n';
    std::string report;
    (void)glz::write_json(*res, report);
    std::cout << "{\"ok\":true,\"report\":" << report << "}\n";
    return 0;
}

} // namespace yr::cli
