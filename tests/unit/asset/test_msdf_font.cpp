// Item 195 (Phase C2): MSDF atlas vs single-channel SDF corner fidelity. Both atlases are built
// at a small cell height and magnified 8x against a high-resolution true-distance reference; the
// multi-channel median must keep corners that the SDF rounds off.
#include "yunreal/asset/msdf_font.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace yr;
using namespace yr::asset;

namespace {

std::vector<u8> read_font() {
    for (const char* p : {"C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/cour.ttf",
                          "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"}) {
        std::ifstream f(p, std::ios::binary);
        if (f) return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    }
    return {};
}

f32 texel(const MsdfAtlas& a, i32 x, i32 y, u32 c) {
    x = std::clamp(x, 0, static_cast<i32>(a.width) - 1);
    y = std::clamp(y, 0, static_cast<i32>(a.height) - 1);
    return a.rgba[(static_cast<usize>(y) * a.width + static_cast<usize>(x)) * 4 + c] / 255.0f;
}

/// Bilinear sample of glyph `gi` at line-height-normalised (u, v), median of RGB or channel R.
f32 sample(const MsdfAtlas& a, i32 gi, f32 u, f32 v, bool median) {
    const f32 inner = static_cast<f32>(a.cell_height_px - 2 * a.pad_px);
    const f32 ox = static_cast<f32>((static_cast<u32>(gi) % a.columns) * a.cell_width_px + a.pad_px);
    const f32 oy = static_cast<f32>((static_cast<u32>(gi) / a.columns) * a.cell_height_px + a.pad_px);
    const f32 x = ox + u * inner - 0.5f;
    const f32 y = oy + v * inner - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(x));
    const i32 y0 = static_cast<i32>(std::floor(y));
    const f32 fx = x - static_cast<f32>(x0);
    const f32 fy = y - static_cast<f32>(y0);
    f32 ch[3];
    for (u32 c = 0; c < 3; ++c) {
        const f32 t = texel(a, x0, y0, c) * (1 - fx) + texel(a, x0 + 1, y0, c) * fx;
        const f32 b = texel(a, x0, y0 + 1, c) * (1 - fx) + texel(a, x0 + 1, y0 + 1, c) * fx;
        ch[c] = t * (1 - fy) + b * fy;
    }
    if (!median) return ch[0];
    return (std::max)((std::min)(ch[0], ch[1]), (std::min)((std::max)(ch[0], ch[1]), ch[2]));
}

} // namespace

TEST_CASE("MSDF keeps glyph corners that a single-channel SDF rounds", "[asset][c2][msdf]") {
    const std::vector<u8> ttf = read_font();
    if (ttf.empty()) SKIP("no monospace system font");
    const std::u32string glyphs = U"MEW#4\u25B6";
    const std::vector<char32_t> cps(glyphs.begin(), glyphs.end());
    auto ref = build_msdf_atlas(ttf, cps, {.cell_height_px = 256, .multichannel = false});
    auto msdf = build_msdf_atlas(ttf, cps, {.cell_height_px = 24});
    auto sdf = build_msdf_atlas(ttf, cps, {.cell_height_px = 24, .multichannel = false});
    REQUIRE(ref.has_value());
    REQUIRE(msdf.has_value());
    REQUIRE(sdf.has_value());
    u64 total = 0, err_msdf = 0, err_sdf = 0;
    const u32 n = ref->cell_height_px - 2 * ref->pad_px; // reference pixels per line height
    const f32 aspect = ref->advance_over_height;
    for (i32 gi = 0; gi < static_cast<i32>(cps.size()); ++gi) {
        for (u32 py = 0; py < n; ++py) {
            for (u32 px = 0; px < static_cast<u32>(aspect * static_cast<f32>(n)); ++px) {
                const f32 u = (static_cast<f32>(px) + 0.5f) / static_cast<f32>(n);
                const f32 v = (static_cast<f32>(py) + 0.5f) / static_cast<f32>(n);
                const bool truth = sample(*ref, gi, u, v, false) > 0.5f;
                err_msdf += (sample(*msdf, gi, u, v, true) > 0.5f) != truth ? 1u : 0u;
                err_sdf += (sample(*sdf, gi, u, v, false) > 0.5f) != truth ? 1u : 0u;
                ++total;
            }
        }
    }
    std::printf("C2METRIC msdf_vs_sdf cell=24px mag~10.7x mismatch_msdf=%.5f mismatch_sdf=%.5f corrected=%u build_ms=%.2f\n",
                static_cast<f64>(err_msdf) / static_cast<f64>(total), static_cast<f64>(err_sdf) / static_cast<f64>(total),
                msdf->corrected_texels, msdf->build_ms);
    CHECK(err_msdf < err_sdf);
    CHECK(static_cast<f64>(err_msdf) / static_cast<f64>(total) < 0.01);
}

TEST_CASE("MSDF atlas layout and charset", "[asset][c2][msdf]") {
    const auto cs = msdf_terminal_charset();
    CHECK(cs.size() >= 95 + 9);
    CHECK(utf8_to_codepoints("A\xE2\x96\x88").size() == 2);
    CHECK(utf8_to_codepoints("\xE2\x96").size() <= 2); // truncated sequence: replacement only, no over-read
    CHECK_FALSE(build_msdf_atlas({}, cs, {}).has_value());
}
