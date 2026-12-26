#include "cmd_compare.hpp"

#include "yunreal/asset/split_compare.hpp"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace yr::cli {

namespace {

// argv is UTF-8 (the executable's manifest sets the code page).
[[nodiscard]] std::filesystem::path utf8_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

} // namespace

int handle_compare_html(std::span<std::string_view> args) {
    const auto usage = [] {
        std::cerr << "Usage: yunreal_cli compare-html <left.png> <right.png> --out <page.html> [--title <text>]\n"
                     "       [--left-label <text>] [--right-label <text>] [--position <0..100>]\n";
        return 1;
    };
    if (args.size() < 2) return usage();
    std::string_view out;
    asset::SplitComparePage page{.title = "렌더 비교", .left = {.label = "클레이"}, .right = {.label = "최종 렌더"}};
    for (usize i = 2; i < args.size(); i += 2) {
        if (i + 1 >= args.size()) return usage();
        const std::string_view value = args[i + 1];
        if (args[i] == "--out") out = value;
        else if (args[i] == "--title") page.title = value;
        else if (args[i] == "--left-label") page.left.label = value;
        else if (args[i] == "--right-label") page.right.label = value;
        else if (args[i] == "--position") {
            f32 percent = 0.0f;
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), percent);
            if (ec != std::errc{} || end != value.data() + value.size() || !(percent >= 0.0f && percent <= 100.0f)) return usage();
            page.position = percent / 100.0f;
        } else {
            return usage();
        }
    }
    if (out.empty()) return usage();
    for (auto [side, path] : {std::pair{&page.left, args[0]}, std::pair{&page.right, args[1]}}) {
        std::ifstream in(utf8_path(path), std::ios::binary);
        if (!in) {
            std::cerr << "Error: cannot read " << path << "\n";
            return 1;
        }
        side->image.assign(std::istreambuf_iterator<char>(in), {});
    }
    if (auto r = asset::write_split_compare_html(utf8_path(out), page); !r) {
        std::cerr << "Error: " << r.error().message << "\n";
        return 1;
    }
    std::cout << out << "\n";
    return 0;
}

} // namespace yr::cli
