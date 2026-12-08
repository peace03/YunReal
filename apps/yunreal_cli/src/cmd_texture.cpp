#include "cmd_texture.hpp"

#include "yunreal/asset/dds.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace yr::cli {

int handle_texture(std::span<std::string_view> args) {
    const auto usage = [] {
        std::cerr << "Usage: yunreal_cli texture compress <image> --out <file.dds> "
                     "--format bc7|bc7-srgb|bc5 [--no-mips]\n";
        return 1;
    };
    if (args.size() < 2 || args[0] != "compress") return usage();
    const std::string input(args[1]);
    std::string out;
    std::string_view format_name;
    bool mips = true;
    for (usize i = 2; i < args.size(); ++i) {
        if (args[i] == "--no-mips") {
            mips = false;
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out = args[++i];
        } else if (args[i] == "--format" && i + 1 < args.size()) {
            format_name = args[++i];
        } else {
            return usage();
        }
    }
    asset::BcFormat format{};
    if (format_name == "bc7") format = asset::BcFormat::BC7Unorm;
    else if (format_name == "bc7-srgb") format = asset::BcFormat::BC7Srgb;
    else if (format_name == "bc5") format = asset::BcFormat::BC5Unorm;
    else return usage();
    if (out.empty()) return usage();

    const auto image = asset::load_image_rgba8(input);
    if (!image) {
        std::cerr << "Error: " << image.error().message << "\n";
        return 1;
    }
    const auto bytes = asset::write_dds(asset::compress_bc(*image, format, mips));
    // argv is in the ANSI code page on Windows, so use the narrow path constructor.
    std::ofstream file(std::filesystem::path(out), std::ios::binary | std::ios::trunc);
    if (!file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        std::cerr << "Error: cannot write " << out << "\n";
        return 1;
    }
    std::cout << out << ": " << image->width << "x" << image->height << " " << format_name << ", "
              << bytes.size() << " bytes\n";
    return 0;
}

} // namespace yr::cli
