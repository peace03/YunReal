#include "cmd_vt.hpp"

#include "runtime_terrain_vt.hpp"

#include "yunreal/asset/image_io.hpp"

#include <bit>
#include <charconv>
#include <glaze/glaze.hpp>
#include <iostream>
#include <string>

namespace yr::cli {

namespace {

constexpr const char* kUsage = "Error: usage: yunreal_cli vt build <image> --out <pack.yun.vt> [--size <128*2^k>]\n";

[[nodiscard]] std::filesystem::path path_from_arg(std::string_view s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

} // namespace

u32 default_vt_size(u32 w, u32 h) noexcept {
    u32 size = render::terrain_vt::kPageTexels;
    while (size < w || size < h) {
        if (size >= 32768u) break;
        size *= 2u;
    }
    return size;
}

Result<VtBuildReport> build_vt_from_image(const std::filesystem::path& image, const std::filesystem::path& out,
                                          u32 virtual_size) {
    const auto utf8 = image.u8string();
    auto img = asset::load_image_rgba8(std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size()));
    if (!img) return std::unexpected(img.error());
    VtBuildReport report{.source_width = img->width, .source_height = img->height};
    report.virtual_size = virtual_size != 0u ? virtual_size : default_vt_size(img->width, img->height);
    if (report.virtual_size < render::terrain_vt::kPageTexels || report.virtual_size > 32768u ||
        !std::has_single_bit(report.virtual_size)) {
        return make_error(ErrorCode::InvalidArgument, "VT virtual size must be 128 * 2^k <= 32768.");
    }
    // ponytail: the whole mip chain stays in memory (8192^2 ~ 340 MB); tile the source for 32768^2.
    if (img->width != report.virtual_size || img->height != report.virtual_size) {
        img = asset::resize_rgba8(*img, report.virtual_size, report.virtual_size);
    }
    const std::vector<asset::ImageRgba8> chain = asset::generate_mip_chain(*img, true);
    img->pixels = {};
    const auto texel = [&chain](u32 mip, u32 x, u32 y) {
        const auto& level = chain[mip];
        const u8* p = &level.pixels[(static_cast<usize>(y) * level.width + x) * 4u];
        return std::array<u8, 4>{p[0], p[1], p[2], p[3]};
    };
    if (auto r = runtime::vt::write_vt_pack_file(out, report.virtual_size, texel); !r) return std::unexpected(r.error());
    auto source = runtime::vt::VtPageSource::open_file(out);
    if (!source) return std::unexpected(source.error());
    report.mip_count = (*source)->header().mip_count;
    report.page_count = (*source)->header().page_count;
    report.bytes = std::filesystem::file_size(out);
    return report;
}

int handle_vt(std::span<std::string_view> args) {
    if (args.size() < 2u || args[0] != "build") {
        std::cerr << kUsage;
        return 1;
    }
    const std::string_view image = args[1];
    std::string_view out;
    u32 size = 0;
    for (size_t i = 2; i < args.size(); ++i) {
        if (i + 1 >= args.size()) {
            std::cerr << "Error: " << args[i] << " requires a value.\n" << kUsage;
            return 1;
        }
        const auto a = args[i];
        const auto v = args[++i];
        if (a == "--out") {
            out = v;
        } else if (a == "--size") {
            const auto r = std::from_chars(v.data(), v.data() + v.size(), size);
            if (r.ec != std::errc{} || r.ptr != v.data() + v.size()) {
                std::cerr << "Error: invalid number for --size: " << v << '\n';
                return 1;
            }
        } else {
            std::cerr << "Error: unknown argument for vt build: " << a << '\n' << kUsage;
            return 1;
        }
    }
    if (out.empty()) {
        std::cerr << kUsage;
        return 1;
    }
    auto res = build_vt_from_image(path_from_arg(image), path_from_arg(out), size);
    if (!res) {
        std::string msg;
        (void)glz::write_json(describe(res.error()), msg);
        std::cerr << "Error: vt build failed: " << describe(res.error()) << '\n';
        std::cout << "{\"ok\":false,\"error\":" << msg << "}\n";
        return 1;
    }
    std::string report;
    (void)glz::write_json(*res, report);
    std::cout << "{\"ok\":true,\"report\":" << report << "}\n";
    return 0;
}

} // namespace yr::cli
