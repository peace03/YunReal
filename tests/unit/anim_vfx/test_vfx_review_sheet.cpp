// yunreal_cli `vfx-review` pieces compiled in: GIF encoder and the end-to-end review sheet.
#include "gif_writer.hpp"
#include "vfx_review_sheet.hpp"
#include "test_temp.hpp"
#include "yunreal/core/source_path.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace yr;

namespace {

/// Reference GIF LZW decoder (spec algorithm, independent of the encoder's code tree).
std::vector<u8> lzw_decode(const std::vector<u8>& data) {
    constexpr u32 kClear = 256;
    constexpr u32 kEoi = 257;
    std::vector<std::vector<u8>> dict;
    const auto reset = [&] {
        dict.assign(258, {});
        for (u32 i = 0; i < 256; ++i) dict[i] = {static_cast<u8>(i)};
    };
    reset();
    u32 size = 9;
    usize bitpos = 0;
    const auto read = [&]() -> u32 {
        u32 code = 0;
        for (u32 b = 0; b < size; ++b, ++bitpos) {
            if ((data[bitpos / 8] >> (bitpos % 8)) & 1u) code |= 1u << b;
        }
        return code;
    };
    std::vector<u8> out;
    std::vector<u8> prev;
    while (bitpos + size <= data.size() * 8) {
        const u32 code = read();
        if (code == kClear) {
            reset();
            size = 9;
            prev.clear();
            continue;
        }
        if (code == kEoi) break;
        std::vector<u8> entry;
        if (code < dict.size()) {
            entry = dict[code];
        } else {
            REQUIRE(code == dict.size());
            REQUIRE_FALSE(prev.empty());
            entry = prev;
            entry.push_back(prev[0]);
        }
        out.insert(out.end(), entry.begin(), entry.end());
        if (!prev.empty() && dict.size() < 4096) {
            auto added = prev;
            added.push_back(entry[0]);
            dict.push_back(std::move(added));
        }
        if (dict.size() == (usize{1} << size) && size < 12) ++size;
        prev = std::move(entry);
    }
    return out;
}

std::string read_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::map<std::string, std::string> read_tree(const std::filesystem::path& dir) {
    std::map<std::string, std::string> files;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir)) {
        if (e.is_regular_file() && e.path().filename() != "gpu_cost.json") {
            files[std::filesystem::relative(e.path(), dir).generic_string()] = read_bytes(e.path());
        }
    }
    return files;
}

std::filesystem::path repo_root() {
    auto p = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !std::filesystem::exists(p / "schemas"); ++i) p = p.parent_path();
    return p;
}

} // namespace

TEST_CASE("GIF LZW stream round-trips through a reference decoder", "[vfx][gif]") {
    std::vector<u8> noise(200000);
    u32 state = 12345;
    for (auto& v : noise) {
        state = state * 1664525u + 1013904223u;
        v = static_cast<u8>((state >> 24) % 216u); // random data forces table resets at 4095
    }
    CHECK((lzw_decode(cli::gif_lzw_encode(noise)) == noise));
    const std::vector<u8> flat(50000, 7); // long runs grow codes to 12 bits
    CHECK((lzw_decode(cli::gif_lzw_encode(flat)) == flat));

    asset::ImageRgba8 img{.width = 3, .height = 2, .pixels = std::vector<u8>(24, 255)};
    const auto idx = cli::quantize_rgb666(img);
    CHECK((idx == std::vector<u8>(6, 215))); // white -> last cube entry
    auto gif = cli::encode_gif(std::span(&img, 1), 4);
    REQUIRE(gif.has_value());
    CHECK(std::string(gif->begin(), gif->begin() + 6) == "GIF89a");
    CHECK(gif->back() == 0x3B);
    asset::ImageRgba8 other{.width = 2, .height = 2, .pixels = std::vector<u8>(16, 0)};
    const std::array<asset::ImageRgba8, 2> mixed{img, other};
    CHECK_FALSE(cli::encode_gif(mixed, 4).has_value());
}

TEST_CASE("vfx-review renders the sample vortex sheet bit-identically for one seed", "[vfx][review][cli][vulkan]") {
    const auto tmp = yr::test::unique_temp_path("yr_vfx_review_test");
    std::filesystem::remove_all(tmp);
    const auto run = [&](const std::string& name, std::optional<u64> seed) {
        cli::VfxReviewOptions o{.recipe_path = (repo_root() / "samples" / "vfx" / "vortex.yun.vfx.json").string(),
                                .out_dir = (tmp / name).string(),
                                .width = 64,
                                .height = 36,
                                .fps = 10,
                                .seed = seed,
                                .cost_width = 0};
        auto r = cli::run_vfx_review(o);
        INFO((r ? std::string() : describe(r.error())));
        REQUIRE(r.has_value());
        return *r;
    };
    const auto a = run("a", std::nullopt);
    CHECK(a.stills.size() == 48u); // 2 backgrounds x 3 zooms x 8 directions
    CHECK(a.frames.size() == 30u); // 3 s at 10 fps
    CHECK(a.seed == 42u);
    run("b", std::nullopt);
    run("c", 7u);

    const auto fa = read_tree(tmp / "a");
    CHECK(fa.size() == 48u + 30u + 3u); // stills, frames, contact sheet, GIF, review.json
    CHECK((fa == read_tree(tmp / "b")));
    const auto fc = read_tree(tmp / "c");
    CHECK((fa.at("contact_sheet.png") != fc.at("contact_sheet.png")));
    CHECK((fa.at("review.gif") != fc.at("review.gif")));

    // Golden comparison reuses ai_bridge::compare_png_files.
    cli::VfxReviewOptions g{.recipe_path = (repo_root() / "samples" / "vfx" / "vortex.yun.vfx.json").string(),
                            .out_dir = (tmp / "g").string(), .width = 64, .height = 36, .fps = 10,
                            .cost_width = 0, .golden_dir = (tmp / "a").string()};
    auto golden = cli::run_vfx_review(g);
    REQUIRE(golden.has_value());
    REQUIRE(golden->golden.has_value());
    CHECK(golden->golden->ssim == 1.0);
    std::filesystem::remove_all(tmp);
}

TEST_CASE("vfx-review rejects a sheet whose stills and frames exceed the pixel budget", "[vfx][review][cli]") {
    // Checked before any GPU work: 3 s at 100 fps of 4096x4096 would hold ~60 GiB of frames.
    cli::VfxReviewOptions o{.recipe_path = (repo_root() / "samples" / "vfx" / "vortex.yun.vfx.json").string(),
                            .out_dir = (yr::test::unique_temp_path("yr_vfx_review_budget")).string(),
                            .width = 4096,
                            .height = 4096,
                            .fps = 100,
                            .cost_width = 0};
    auto r = cli::run_vfx_review(o);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);
    CHECK(r.error().message.find("too large") != std::string::npos);
    std::filesystem::remove_all(o.out_dir);
}


TEST_CASE("vfx-review --p2 gates minimum-zoom readability through the exit code", "[vfx][review][cli][p2][vulkan]") {
    const auto tmp = yr::test::unique_temp_path("yr_vfx_review_gate");
    std::filesystem::remove_all(tmp);
    const auto run = [&](const char* recipe, const char* out) {
        const std::string path = (repo_root() / "samples" / "vfx" / recipe).string();
        const std::string dir = (tmp / out).string();
        std::vector<std::string_view> args{path, "--out", dir, "--p2", "--fps", "5", "--cost-width", "0"};
        return cli::handle_vfx_review(args);
    };
    // P1 vortex: fine particles only, too small and faint at the far zoom.
    CHECK(run("vortex.yun.vfx.json", "p1") == 2);
    CHECK(std::filesystem::exists(tmp / "p1" / "overlap_sheet.png")); // the sheet is written even when gated
    // vortex_p2: a far-LOD silhouette layer passes.
    CHECK(run("vortex_p2.yun.vfx.json", "p2") == 0);
    const auto json = read_bytes(tmp / "p2" / "review.json");
    CHECK(json.find("\"gates_passed\": true") != std::string::npos);
    CHECK(json.find("funnel_silhouette") != std::string::npos);
    std::filesystem::remove_all(tmp);
}

TEST_CASE("vfx-review readability gates fail when no far still was measured", "[vfx][review][cli][p2]") {
    const auto gates = cli::readability_gates({}, {});
    REQUIRE(gates.size() == 2u);
    CHECK_FALSE(gates[0].passed);
    CHECK_FALSE(gates[1].passed);
    const auto ok = cli::readability_gates({{.file = "a", .coverage = 0.5, .contrast = 0.5}}, {});
    CHECK(ok[0].passed);
    CHECK(ok[1].passed);
}
