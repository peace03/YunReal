#include "yunreal/ecs/grass_biome.hpp"

#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <optional>
#include <system_error>

namespace yr::ecs {

namespace grass_biome_detail {

struct BiomeFile {
    std::string name;
    std::string description;
    glz::raw_json params;
};

} // namespace grass_biome_detail

namespace {

constexpr std::string_view kSuffix = ".yun.grass.json";

[[nodiscard]] std::filesystem::path search_up(std::filesystem::path cur) {
    std::error_code ec;
    for (int i = 0; i < 10 && !cur.empty(); ++i) {
        auto dir = cur / "samples" / "grass" / "biomes";
        if (std::filesystem::is_directory(dir, ec)) return dir;
        if (cur.parent_path() == cur) break;
        cur = cur.parent_path();
    }
    return {};
}

struct Range {
    const char* key;
    f32 GrassField::*member;
    f32 lo;
    f32 hi;
};

constexpr f32 kBig = 1.0e6f;
constexpr Range kRanges[] = {
    {"density_per_m2", &GrassField::density_per_m2, 0.0f, 400.0f},
    {"radius_m", &GrassField::radius_m, 0.1f, 200.0f},
    {"fade_m", &GrassField::fade_m, 0.0f, 200.0f},
    {"lod_distance_m", &GrassField::lod_distance_m, 0.0f, 200.0f},
    {"far_keep", &GrassField::far_keep, 0.01f, 1.0f},
    {"min_height_m", &GrassField::min_height_m, 0.001f, 10.0f},
    {"max_height_m", &GrassField::max_height_m, 0.001f, 10.0f},
    {"width_m", &GrassField::width_m, 0.0005f, 0.5f},
    {"bend", &GrassField::bend, 0.0f, 1.0f},
    {"color_variation", &GrassField::color_variation, 0.0f, 1.0f},
    {"ground_blend", &GrassField::ground_blend, 0.0f, 1.0f},
    {"root_ao", &GrassField::root_ao, 0.0f, 1.0f},
    {"roughness", &GrassField::roughness, 0.04f, 1.0f},
    {"translucency", &GrassField::translucency, 0.0f, 1.0f},
    {"clump_size_m", &GrassField::clump_size_m, 0.01f, 100.0f},
    {"clump_strength", &GrassField::clump_strength, 0.0f, 1.0f},
    {"patch_size_m", &GrassField::patch_size_m, 0.01f, 1000.0f},
    {"patch_coverage", &GrassField::patch_coverage, 0.0f, 1.0f},
    {"min_normal_y", &GrassField::min_normal_y, 0.0f, 1.0f},
    {"min_altitude_m", &GrassField::min_altitude_m, -kBig, kBig},
    {"max_altitude_m", &GrassField::max_altitude_m, -kBig, kBig},
    {"wind_response", &GrassField::wind_response, 0.0f, 10.0f},
    {"recover_time_s", &GrassField::recover_time_s, 0.001f, 1000.0f},
    {"tip_taper", &GrassField::tip_taper, 0.05f, 4.0f},
    {"rest_lean", &GrassField::rest_lean, 0.0f, 1.0f},
    {"clump_tightness", &GrassField::clump_tightness, 0.0f, 1.0f},
    {"root_ground_inherit", &GrassField::root_ground_inherit, 0.0f, 1.0f},
    {"macro_strength", &GrassField::macro_strength, 0.0f, 1.0f},
    {"macro_scale_m", &GrassField::macro_scale_m, 0.1f, 1000.0f},
    {"backlight", &GrassField::backlight, 0.0f, 2.0f},
};

struct ColorField {
    const char* key;
    std::array<f32, 3> GrassField::*member;
};
constexpr ColorField kColors[] = {
    {"base_color", &GrassField::base_color},   {"tip_color", &GrassField::tip_color},
    {"root_color", &GrassField::root_color},   {"macro_color", &GrassField::macro_color},
    {"backlight_color", &GrassField::backlight_color},
};

} // namespace

std::filesystem::path grass_biome_dir() {
    std::error_code ec;
    if (auto d = search_up(std::filesystem::current_path(ec)); !d.empty()) return d;
    return search_up(yr::source_path(__FILE__).parent_path());
}

Result<GrassBiome> load_grass_biome(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    const std::string shown(reinterpret_cast<const char*>(u8.data()), u8.size());
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Grass biome preset not found.", shown);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    grass_biome_detail::BiomeFile file;
    if (const auto e = glz::read<glz::opts{.error_on_unknown_keys = false}>(file, text)) {
        return make_error(ErrorCode::ParseError, "Grass biome preset: " + glz::format_error(e, text), shown);
    }
    GrassField probe{};
    if (auto r = apply_grass_params(probe, file.params.str); !r) return std::unexpected(r.error());
    return GrassBiome{.name = std::move(file.name), .description = std::move(file.description),
                      .params_json = std::move(file.params.str), .path = path};
}

std::vector<GrassBiome> list_grass_biomes(const std::filesystem::path& dir) {
    std::vector<GrassBiome> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->path().filename().string().ends_with(kSuffix)) continue;
        if (auto b = load_grass_biome(it->path())) out.push_back(std::move(*b));
    }
    std::ranges::sort(out, {}, &GrassBiome::name);
    return out;
}

Result<void> validate_grass_field(const GrassField& f) {
    for (const Range& r : kRanges) {
        const f32 v = f.*r.member;
        if (!std::isfinite(v) || v < r.lo || v > r.hi) {
            return make_error(ErrorCode::InvalidArgument, std::string("GrassField.") + r.key + " must be " +
                                                              std::to_string(r.lo) + " to " + std::to_string(r.hi) + ".");
        }
    }
    for (const ColorField& c : kColors) {
        for (const f32 v : f.*c.member) {
            if (!std::isfinite(v) || v < 0.0f) {
                return make_error(ErrorCode::InvalidArgument, std::string("GrassField.") + c.key + " must be >= 0.");
            }
        }
    }
    if (f.min_height_m > f.max_height_m) {
        return make_error(ErrorCode::InvalidArgument, "GrassField.min_height_m must not exceed max_height_m.");
    }
    return {};
}

Result<void> apply_grass_params(GrassField& field, std::string_view params_json) {
    GrassField next = field;
    const std::string text(params_json);
    if (const auto e = glz::read_json(next, text)) {
        return make_error(ErrorCode::ParseError, "Grass parameters: " + glz::format_error(e, text));
    }
    if (auto r = validate_grass_field(next); !r) return r;
    field = next;
    return {};
}

} // namespace yr::ecs
