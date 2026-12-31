// Experiment E3: packages of other people than the 58-year-old the renderer was ported with.
#include <catch2/catch_test_macros.hpp>

#include "portrait_hair.hpp"
#include "portrait_mesh.hpp"
#include "portrait_package.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

using namespace yr;
using namespace yr::render::portrait;

namespace {

const std::string kFolder = YR_REPO_ROOT "/assets/third_party/nobody/";

std::vector<u8> file_bytes(const std::string& name) {
    std::ifstream in(kFolder + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Same package with one entry under another name.
std::vector<u8> renamed(const std::vector<u8>& bytes, const std::string& from, const std::string& to) {
    u32 size = 0;
    std::memcpy(&size, bytes.data() + 8, 4);
    std::string header(bytes.begin() + 12, bytes.begin() + 12 + size);
    header.replace(header.find('"' + from + '"'), from.size() + 2, '"' + to + '"');
    std::vector<u8> out(bytes.begin(), bytes.begin() + 8);
    const u32 changed = static_cast<u32>(header.size());
    out.resize(12);
    std::memcpy(out.data() + 8, &changed, 4);
    out.insert(out.end(), header.begin(), header.end());
    out.insert(out.end(), bytes.begin() + 12 + size, bytes.end());
    return out;
}

} // namespace

TEST_CASE("Portrait package without person settings means the 58-year-old", "[portrait]") {
    const auto bytes = file_bytes("adam58.yrnb");
    const auto package = PortraitPackage::parse(bytes);
    REQUIRE(package.has_value());
    const auto person = read_person_settings(*package);
    REQUIRE(person.has_value());
    CHECK(person->seed == 1654333087u);
    CHECK(person->portrait_marks == 1.0f);
    CHECK(person->jaw_fold == 0.8f);
    CHECK(person->ear_glow == 1.0f);
    CHECK(person->shirt == 0.0f);

    const auto wrong = PortraitPackage::parse(renamed(bytes, "head_pose", "person_settings"));
    REQUIRE(wrong.has_value());
    CHECK_FALSE(read_person_settings(*wrong).has_value()); // 16 words
}

TEST_CASE("Portrait package of a new person carries that person's numbers", "[portrait]") {
    const auto package = PortraitPackage::parse(file_bytes("virtual29.yrnb"));
    const auto old = PortraitPackage::parse(file_bytes("adam58.yrnb"));
    REQUIRE((package.has_value() && old.has_value()));
    const auto person = read_person_settings(*package);
    REQUIRE(person.has_value());
    CHECK(person->seed != PersonSettings{}.seed);
    CHECK(person->portrait_marks == 0.0f);
    CHECK(person->jaw_fold == 0.0f);
    CHECK(person->shirt == 1.0f);
    CHECK(std::ranges::all_of(person->neckline, [](f32 v) { return v > 0.1f && v < 0.35f; }));
    // Everything the renderer reads has the layout of the first person, so no shader or table size changes.
    for (const PackageEntry& e : old->entries()) {
        INFO(e.name);
        const auto same = std::ranges::find(package->entries(), e.name, &PackageEntry::name);
        REQUIRE(same != package->entries().end());
        CHECK(same->type == e.type);
        if (e.name.starts_with("cage") || e.name.starts_with("skin_") || e.name.starts_with("iris")) CHECK(same->shape == e.shape);
    }
    const auto hair_package = PortraitPackage::parse(file_bytes("virtual29_hair.yrnb"));
    REQUIRE(hair_package.has_value());
    const auto hair = load_hair(*hair_package, 329'984);
    REQUIRE(hair.has_value());
    CHECK(hair->strand_count > 20'000);
    CHECK(hair->lash_count > 100);
}
