// Phase H-a: Poly Haven search / download / cache cleanup from the command line. Scene placement is
// the MCP tool asset.fetch_polyhaven.

#include "cmd_polyhaven.hpp"

#include "yunreal/asset/polyhaven.hpp"

#include <glaze/glaze.hpp>

#include <charconv>
#include <iostream>

namespace yr::cli {

namespace {

namespace polyhaven = yr::asset::polyhaven;

int usage() {
    std::cout << "yunreal_cli polyhaven search [--type models|textures|hdris] [--query <words>] "
                 "[--category <name>] [--limit <n>]\n"
                 "yunreal_cli polyhaven fetch <id> [--res 1k|2k|4k] [--format hdr|exr]\n"
                 "yunreal_cli polyhaven --clean-cache\n"
                 "Cache: %LOCALAPPDATA%\\YunReal\\polyhaven-cache (or YR_POLYHAVEN_CACHE).\n"
              << polyhaven::kAttribution << " (assets: CC0)\n";
    return 2;
}

template <class T>
int print(const Result<T>& result) {
    if (!result) {
        std::cerr << "polyhaven: " << result.error().message << "\n";
        return 1;
    }
    std::string out;
    if (glz::write<glz::opts{.prettify = true}>(*result, out)) return 1;
    std::cout << out << "\n";
    return 0;
}

} // namespace

int handle_polyhaven(std::span<std::string_view> args) {
    if (args.empty()) return usage();
    if (args[0] == "--clean-cache") return args.size() == 1 ? print(polyhaven::clean_cache()) : usage();

    polyhaven::SearchRequest search;
    polyhaven::FetchRequest fetch;
    const bool searching = args[0] == "search";
    if (!searching && args[0] != "fetch") return usage();
    usize i = 1;
    if (!searching) {
        if (args.size() < 2) return usage();
        fetch.id = args[i++];
    }
    for (; i < args.size(); i += 2) {
        if (i + 1 >= args.size()) return usage();
        const std::string_view key = args[i];
        const std::string_view value = args[i + 1];
        if (searching && key == "--type") search.type = value;
        else if (searching && key == "--query") search.query = value;
        else if (searching && key == "--category") search.category = value;
        else if (searching && key == "--limit") {
            if (std::from_chars(value.data(), value.data() + value.size(), search.limit).ec != std::errc{}) return usage();
        } else if (!searching && key == "--res") fetch.resolution = value;
        else if (!searching && key == "--format") fetch.hdri_format = value;
        else return usage();
    }
    polyhaven::Client client;
    if (searching) return print(client.search(search));
    return print(client.fetch(fetch));
}

} // namespace yr::cli
