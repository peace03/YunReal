// Phase H-a: Asset Conditioner for PBR map sets and HDRI environments (license gate, range checks,
// provenance). Meshes go through condition_asset.

#include "yunreal/asset/asset_conditioner.hpp"

#include "yunreal/asset/image_io.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>

namespace yr::asset {

// Named namespace: glaze reflection needs external linkage.
namespace conditioner_images_detail {

struct Provenance {
    std::string format = "yun.provenance";
    std::string version = "1.0";
    std::string asset;
    std::string license;
    std::string author;
    std::string source_url;
    std::string title;
    std::string tool = "yr::asset::condition_images 1.0";
    std::vector<ConditionImage> images;
};

} // namespace conditioner_images_detail

namespace {

[[nodiscard]] std::filesystem::path path_of(const std::string& s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

} // namespace

Result<ImageSetReport> condition_images(const ImageSetConditionOptions& o) {
    if (!license_allowed(o.license.spdx)) {
        return make_error(ErrorCode::InvalidArgument, "license not in the allow list: '" + o.license.spdx + "'");
    }
    if (o.maps.empty() || o.name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "condition_images needs a name and at least one image.");
    }
    ImageSetReport rep;
    for (const auto& [role, file] : o.maps) {
        ConditionImage image{.role = role};
        if (role == "hdri") {
            auto hdr = load_hdr_rgba32f(path_of(file));
            if (!hdr) return std::unexpected(hdr.error());
            image.width = hdr->width;
            image.height = hdr->height;
            f64 sum = 0.0;
            for (usize i = 0; i + 3 < hdr->pixels.size(); i += 4) {
                const f32 y = 0.2126f * hdr->pixels[i] + 0.7152f * hdr->pixels[i + 1] + 0.0722f * hdr->pixels[i + 2];
                sum += y;
                image.max = (std::max)(image.max, y);
            }
            image.mean = static_cast<f32>(sum / static_cast<f64>((std::max)(hdr->pixels.size() / 4, usize{1})));
            if (image.width != image.height * 2u) rep.warnings.push_back("hdri is not a 2:1 equirectangular image");
            if (image.max <= 1.0f) rep.warnings.push_back("hdri has no value above 1: it lights like an LDR image");
        } else {
            auto ldr = load_image_rgba8(file);
            if (!ldr) return std::unexpected(ldr.error());
            image.width = ldr->width;
            image.height = ldr->height;
            if (role == "albedo") {
                u64 sum = 0;
                for (usize i = 0; i + 3 < ldr->pixels.size(); i += 4) {
                    sum += ldr->pixels[i] + ldr->pixels[i + 1] + ldr->pixels[i + 2];
                }
                image.mean = static_cast<f32>(static_cast<f64>(sum) / (3.0 * image.width * image.height));
                if (image.mean < 30.0f || image.mean > 240.0f) {
                    rep.warnings.push_back(std::format(
                        "albedo mean {:.0f} is outside the PBR range 30-240 (sRGB)", image.mean));
                }
            }
            if (!rep.images.empty() && (rep.images.front().width != image.width || rep.images.front().height != image.height)) {
                rep.warnings.push_back(role + " has another resolution than " + rep.images.front().role);
            }
        }
        rep.images.push_back(std::move(image));
    }

    const std::filesystem::path dir = path_of(o.output_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path out = dir / path_of(o.name + ".provenance.json");
    std::string json;
    if (glz::write<glz::opts{.prettify = true}>(
            conditioner_images_detail::Provenance{.asset = o.name,
                       .license = o.license.spdx,
                       .author = o.license.author,
                       .source_url = o.license.source_url,
                       .title = o.license.title,
                       .images = rep.images},
            json)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize provenance.");
    }
    std::ofstream stream(out, std::ios::binary | std::ios::trunc);
    stream << json;
    if (!stream) return make_error(ErrorCode::IoError, "Can not write the provenance file.");
    const std::u8string u8 = out.generic_u8string();
    rep.provenance_path.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
    return rep;
}

} // namespace yr::asset
