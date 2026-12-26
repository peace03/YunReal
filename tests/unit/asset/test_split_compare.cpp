// Offline comparison page: self-contained, escaped, and strict about its images.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/split_compare.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

[[nodiscard]] std::vector<yr::u8> png(yr::u32 w, yr::u32 h, yr::u8 value) {
    auto bytes = yr::asset::encode_png_rgba8({.width = w, .height = h, .pixels = std::vector<yr::u8>(std::size_t{w} * h * 4u, value)});
    REQUIRE(bytes.has_value());
    return *bytes;
}

} // namespace

TEST_CASE("Split compare page: self-contained HTML with escaped labels", "[asset][split_compare]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("yr_split_page_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto out = dir / u8"비교 폴더" / "page.html";
    const yr::asset::SplitComparePage page{.title = "숲 <오두막> & {{LEFT_IMAGE}}",
                                           .left = {.image = png(7, 4, 90), .label = "클레이"},
                                           .right = {.image = png(7, 4, 200), .label = "\"최종\""},
                                           .position = 0.25f};
    REQUIRE(yr::asset::write_split_compare_html(out, page).has_value());
    std::ifstream in(out, std::ios::binary);
    const std::string html{std::istreambuf_iterator<char>(in), {}};
    in.close();

    CHECK(html.find("<title>숲 &lt;오두막&gt; &amp; {{LEFT_IMAGE}}</title>") != std::string::npos); // text is never expanded again
    CHECK(html.find("&quot;최종&quot;") != std::string::npos);
    CHECK(html.find("start = 25.00;") != std::string::npos);
    CHECK(html.find("aspect-ratio: 7 / 4") != std::string::npos);
    CHECK(html.find("src: url(data:font/otf;base64,T1RUTw") != std::string::npos); // "OTTO"
    std::size_t images = 0;
    for (std::size_t at = 0; (at = html.find("data:image/png;base64,iVBORw0KGgo", at)) != std::string::npos; ++at) ++images;
    CHECK(images == 2u);
    for (const char* external : {"src=\"http", "href=", "url(http", "@import", "fetch("}) CHECK(html.find(external) == std::string::npos);

    yr::asset::SplitComparePage bad = page;
    bad.right.image = png(8, 4, 200);
    CHECK_FALSE(yr::asset::write_split_compare_html(dir / "bad.html", bad).has_value()); // sizes differ
    bad.right.image = {'n', 'o'};
    CHECK_FALSE(yr::asset::write_split_compare_html(dir / "bad.html", bad).has_value()); // not an image
    CHECK_FALSE(std::filesystem::exists(dir / "bad.html"));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
