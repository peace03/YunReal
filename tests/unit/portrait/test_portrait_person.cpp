// Identity files (.yhuman) and the pool file all persons share.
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

/// Same file with one string of its JSON header replaced.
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
    const auto bytes = file_bytes("adam58.yhuman");
    const auto package = PortraitPackage::parse(bytes, PackageKind::Person);
    REQUIRE(package.has_value());
    const auto person = read_person_settings(*package);
    REQUIRE(person.has_value());
    CHECK(person->seed == 1654333087u);
    CHECK(person->portrait_marks == 1.0f);
    CHECK(person->jaw_fold == 0.8f);
    CHECK(person->ear_glow == 1.0f);
    CHECK(person->shirt == 0.0f);

    const auto wrong = PortraitPackage::parse(renamed(bytes, "head_pose", "person_settings"), PackageKind::Person);
    REQUIRE(wrong.has_value());
    CHECK_FALSE(read_person_settings(*wrong).has_value()); // 16 words
}

TEST_CASE("Portrait identity files of the parametric persons carry their own numbers", "[portrait]") {
    const auto seorin = PortraitPackage::parse(file_bytes("seorin.yhuman"), PackageKind::Person);
    const auto kian = PortraitPackage::parse(file_bytes("kian.yhuman"), PackageKind::Person);
    REQUIRE((seorin.has_value() && kian.has_value()));
    CHECK(seorin->header().person.name == "seorin");
    CHECK(seorin->header().person.age == 27.0f);
    CHECK(kian->header().person.name == "kian");
    CHECK(seorin->header().maps == "compact");
    const auto a = read_person_settings(*seorin), b = read_person_settings(*kian);
    REQUIRE((a.has_value() && b.has_value()));
    CHECK(a->seed != b->seed);
    for (const auto* p : {&*a, &*b}) {
        CHECK(p->portrait_marks == 0.0f); // the constants of the 58-year-old are off
        CHECK(p->jaw_fold == 0.2f);
        CHECK(p->shirt == 0.0f); // the shirt is a mesh, not paint on the skin
    }
    // One layout for both, so no shader or table size differs between persons.
    for (const PackageEntry& e : seorin->entries()) {
        INFO(e.name);
        CHECK_FALSE(e.section.empty());
        const PackageEntry* same = kian->find(e.name);
        REQUIRE(same != nullptr);
        CHECK(same->type == e.type);
        CHECK(same->section == e.section);
        if (e.name == "control_offset" || e.name.starts_with("skin_") || e.name.starts_with("iris")) CHECK(same->shape == e.shape);
    }
    for (const char* name : {"mouth_open_shift", "extra_positions", "extra_shift", "extra_normals", "extra_material", "extra_indices"})
        CHECK(seorin->has(name));
}

TEST_CASE("Portrait persons read the GNM topology from their pool and reject another", "[portrait]") {
    const auto pool_bytes = file_bytes("gnm_pool.yhpool"), person_bytes = file_bytes("seorin.yhuman");
    const auto pool = PortraitPackage::parse(pool_bytes, PackageKind::Pool);
    const auto nobody_pool = PortraitPackage::parse(file_bytes("human_pool.yhpool"), PackageKind::Pool);
    auto person = PortraitPackage::parse(person_bytes, PackageKind::Person);
    REQUIRE((pool.has_value() && nobody_pool.has_value() && person.has_value()));
    CHECK_FALSE(PortraitPackage::parse(pool_bytes, PackageKind::Person).has_value());
    CHECK_FALSE(PortraitPackage::parse(person_bytes, PackageKind::Pool).has_value());

    CHECK_FALSE(build_portrait_mesh(*person).has_value()); // no base cage without the pool
    CHECK_FALSE(person->has("cage_quads"));
    auto other_topology = PortraitPackage::parse(person_bytes, PackageKind::Person);
    CHECK_FALSE(other_topology->attach(*nobody_pool).has_value());
    REQUIRE(person->attach(*pool).has_value());
    const auto mesh = build_portrait_mesh(*person);
    REQUIRE(mesh.has_value());
    CHECK(mesh->skin_triangles == 12'410 * 16 * 2); // two subdivision steps, not three
    CHECK_FALSE(mesh->mouth_shift.empty());
    // The pool holds nothing of a person.
    for (const PackageEntry& e : pool->entries()) {
        INFO(e.name);
        CHECK_FALSE(person->has(e.name));
    }
    const auto settings = read_person_settings(*person);
    REQUIRE(settings.has_value());
    // No table of the 58-year-old is left in the file.
    const auto constants = person->read("skin_constants");
    REQUIRE(constants.has_value());
    CHECK(std::ranges::all_of(constants->as<u8>(), [](u8 v) { return v == 0; }));
    const auto hair = load_hair(*person, mesh->skin_triangles);
    REQUIRE(hair.has_value());
    CHECK(hair->strand_count > 20'000);
    CHECK(hair->lash_count > 100);

    auto stranger = PortraitPackage::parse(renamed(person_bytes, pool->header().pool, "0000000000000000"), PackageKind::Person);
    REQUIRE(stranger.has_value());
    CHECK_FALSE(stranger->attach(*pool).has_value());
    CHECK_FALSE(PortraitPackage::parse(renamed(person_bytes, "compact", "someday"), PackageKind::Person).has_value());
}
