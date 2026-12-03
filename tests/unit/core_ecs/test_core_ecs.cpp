#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/rng.hpp"
#include "yunreal/core/vfs.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <glaze/glaze.hpp>

TEST_CASE("Vfs mounts, relative paths, and I/O", "[core][vfs]") {
    const auto temp_dir = std::filesystem::temp_directory_path() / "yunreal_test_vfs";
    std::filesystem::remove_all(temp_dir);
    std::filesystem::create_directories(temp_dir / "assets");

    yr::Vfs vfs(temp_dir);
    REQUIRE(vfs.project_root() == temp_dir);

    vfs.mount("assets://", "assets");
    vfs.mount("data:/", "data");

    // Invalid / empty
    auto err_empty = vfs.resolve("");
    REQUIRE_FALSE(err_empty.has_value());
    REQUIRE(err_empty.error().code == yr::ErrorCode::InvalidArgument);

    // Unknown mount alias
    auto err_unknown = vfs.resolve("unknown://foo/bar");
    REQUIRE_FALSE(err_unknown.has_value());
    REQUIRE(err_unknown.error().code == yr::ErrorCode::NotFound);

    // Mount resolution
    auto res_asset = vfs.resolve("assets://models/sphere.glb");
    REQUIRE(res_asset.has_value());
    REQUIRE(*res_asset == (temp_dir / "assets" / "models" / "sphere.glb").lexically_normal());

    auto res_data = vfs.resolve("data:/items.json");
    REQUIRE(res_data.has_value());
    REQUIRE(*res_data == (temp_dir / "data" / "items.json").lexically_normal());

    // Relative path resolution
    auto res_rel = vfs.resolve("scenes/level01.json");
    REQUIRE(res_rel.has_value());
    REQUIRE(*res_rel == (temp_dir / "scenes" / "level01.json").lexically_normal());

    // Text read/write roundtrip
    const std::string test_text = "{\"name\": \"YunReal\", \"active\": true}";
    auto write_res = vfs.write_text("assets://test.json", test_text);
    REQUIRE(write_res.has_value());
    REQUIRE(vfs.exists("assets://test.json"));

    auto read_res = vfs.read_text("assets://test.json");
    REQUIRE(read_res.has_value());
    REQUIRE(*read_res == test_text);

    // Binary read/write roundtrip
    const std::vector<yr::u8> binary_data{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    auto write_bin = vfs.write_binary("assets://image.png", binary_data);
    REQUIRE(write_bin.has_value());
    REQUIRE(vfs.exists("assets://image.png"));

    auto read_bin = vfs.read_binary("assets://image.png");
    REQUIRE(read_bin.has_value());
    REQUIRE(*read_bin == binary_data);

    std::filesystem::remove_all(temp_dir);
}

TEST_CASE("Rng determinism and range bounds", "[core][rng]") {
    yr::Rng rng1(1337);
    yr::Rng rng2(1337);

    // Same seed generates identical sequence
    for (int i = 0; i < 500; ++i) {
        REQUIRE(rng1.next_u64() == rng2.next_u64());
    }

    // Re-seeding restores identical sequence
    rng1.seed(42);
    rng2.seed(42);
    for (int i = 0; i < 500; ++i) {
        REQUIRE(rng1.next_u64() == rng2.next_u64());
    }

    // Different seeds produce different sequences
    yr::Rng rng_diff(9999);
    REQUIRE(rng1.next_u64() != rng_diff.next_u64());

    // next_f32 bounds [0.0f, 1.0f)
    for (int i = 0; i < 10000; ++i) {
        const float val = rng1.next_f32();
        REQUIRE(val >= 0.0f);
        REQUIRE(val < 1.0f);
    }

    // range_f32 bounds [min_val, max_val)
    const float min_v = -12.5f;
    const float max_v = 45.2f;
    for (int i = 0; i < 10000; ++i) {
        const float val = rng1.range_f32(min_v, max_v);
        REQUIRE(val >= min_v);
        REQUIRE(val < max_v);
    }
}

TEST_CASE("Scene codec load, save, patch, and inspect", "[ecs][scene]") {
    std::filesystem::path sample_scene = "samples/01_pbr_gallery/pbr_spheres.yun.scene.json";
    if (!std::filesystem::exists(sample_scene)) {
        auto cur = std::filesystem::current_path();
        while (true) {
            if (std::filesystem::exists(cur / "samples/01_pbr_gallery/pbr_spheres.yun.scene.json")) {
                sample_scene = (cur / "samples/01_pbr_gallery/pbr_spheres.yun.scene.json").lexically_normal();
                break;
            }
            if (!cur.has_parent_path() || cur == cur.parent_path()) {
                break;
            }
            cur = cur.parent_path();
        }
    }
    REQUIRE(std::filesystem::exists(sample_scene));

    yr::ecs::World world;
    auto load_res = yr::ecs::load_scene_file(world, sample_scene);
    REQUIRE(load_res.has_value());

    const auto& doc = *load_res;
    REQUIRE(doc.version == "1.0");
    REQUIRE(doc.entities.size() == 6);

    // Verify main_camera
    auto cam_ent = world.raw().lookup("main_camera");
    REQUIRE(cam_ent.is_valid());
    REQUIRE(cam_ent.has<yr::ecs::Transform>());
    REQUIRE(cam_ent.has<yr::ecs::Camera>());
    const auto& cam_tr = cam_ent.get<yr::ecs::Transform>();
    REQUIRE(cam_tr.position[1] == 1.2f);
    const auto& cam_c = cam_ent.get<yr::ecs::Camera>();
    REQUIRE(cam_c.fov_deg == 55.0f);
    REQUIRE(cam_c.primary == true);

    // Verify sun_main
    auto sun_ent = world.raw().lookup("sun_main");
    REQUIRE(sun_ent.is_valid());
    REQUIRE(sun_ent.has<yr::ecs::DirectionalLight>());
    const auto& sun_l = sun_ent.get<yr::ecs::DirectionalLight>();
    REQUIRE(sun_l.intensity_lux == 95000.0f);
    REQUIRE(sun_l.cast_shadows == true);

    // Verify fill_light
    auto fill_ent = world.raw().lookup("fill_light");
    REQUIRE(fill_ent.is_valid());
    REQUIRE(fill_ent.has<yr::ecs::PointLight>());
    const auto& fill_l = fill_ent.get<yr::ecs::PointLight>();
    REQUIRE(fill_l.intensity_lumens == 1800.0f);
    REQUIRE(fill_l.radius == 12.0f);

    // Verify spheres
    auto gold_ent = world.raw().lookup("sphere_gold");
    REQUIRE(gold_ent.is_valid());
    REQUIRE(gold_ent.has<yr::ecs::MeshRenderer>());
    const auto& gold_mr = gold_ent.get<yr::ecs::MeshRenderer>();
    REQUIRE(gold_mr.mesh == "procedural://uv_sphere");
    REQUIRE(gold_mr.material == "materials/gold.yun.mat.json");

    auto ceramic_ent = world.raw().lookup("sphere_ceramic");
    REQUIRE(ceramic_ent.is_valid());
    REQUIRE(ceramic_ent.has<yr::ecs::MeshRenderer>());
    const auto& ceramic_mr = ceramic_ent.get<yr::ecs::MeshRenderer>();
    REQUIRE(ceramic_mr.material == "materials/ceramic.yun.mat.json");

    auto chrome_ent = world.raw().lookup("sphere_chrome");
    REQUIRE(chrome_ent.is_valid());
    REQUIRE(chrome_ent.has<yr::ecs::MeshRenderer>());
    const auto& chrome_mr = chrome_ent.get<yr::ecs::MeshRenderer>();
    REQUIRE(chrome_mr.material == "materials/chrome.yun.mat.json");

    // Save scene JSON roundtrip
    auto saved_json = yr::ecs::save_scene_json(world, doc.settings.value_or(yr::ecs::SceneSettings{}));
    REQUIRE(saved_json.has_value());
    REQUIRE(saved_json->find("main_camera") != std::string::npos);
    REQUIRE(saved_json->find("GoldSphere") != std::string::npos);

    // Load saved JSON into a fresh world and check parity
    yr::ecs::World world2;
    auto reload_res = yr::ecs::load_scene_json(world2, *saved_json);
    REQUIRE(reload_res.has_value());
    REQUIRE(reload_res->entities.size() == 6);

    auto cam2 = world2.raw().lookup("main_camera");
    REQUIRE(cam2.is_valid());
    REQUIRE(cam2.has<yr::ecs::Camera>());
    REQUIRE(cam2.get<yr::ecs::Camera>().fov_deg == 55.0f);

    // Save and load scene file roundtrip
    const auto temp_scene_path = std::filesystem::temp_directory_path() / "test_roundtrip.yun.scene.json";
    auto save_file_res = yr::ecs::save_scene_file(world, temp_scene_path, doc.settings.value_or(yr::ecs::SceneSettings{}));
    REQUIRE(save_file_res.has_value());
    REQUIRE(std::filesystem::exists(temp_scene_path));

    yr::ecs::World world3;
    auto load_file_res = yr::ecs::load_scene_file(world3, temp_scene_path);
    REQUIRE(load_file_res.has_value());
    REQUIRE(world3.raw().lookup("sphere_gold").is_valid());
    std::filesystem::remove(temp_scene_path);

    // RFC 6902 Patch tests
    const std::string valid_patch = R"([
        {"op": "replace", "path": "/settings/seed", "value": 777},
        {"op": "replace", "path": "/entities/0/name", "value": "CustomCamera"}
    ])";
    auto patch_res = yr::ecs::apply_scene_patch_json(*saved_json, valid_patch);
    REQUIRE(patch_res.has_value());
    REQUIRE(patch_res->find("777") != std::string::npos);
    REQUIRE(patch_res->find("CustomCamera") != std::string::npos);

    // Failed patch test op (rollback / atomic fail)
    const std::string failing_test_patch = R"([
        {"op": "test", "path": "/version", "value": "9.9"},
        {"op": "replace", "path": "/settings/seed", "value": 111}
    ])";
    auto fail_patch = yr::ecs::apply_scene_patch_json(*saved_json, failing_test_patch);
    REQUIRE_FALSE(fail_patch.has_value());

    // Schema validation fail on patch (invalid version)
    const std::string schema_fail_patch = R"([
        {"op": "replace", "path": "/version", "value": "2.0"}
    ])";
    auto schema_fail = yr::ecs::apply_scene_patch_json(*saved_json, schema_fail_patch);
    REQUIRE_FALSE(schema_fail.has_value());
    REQUIRE(schema_fail.error().code == yr::ErrorCode::SchemaValidationError);

    // Inspect world tests
    auto inspect_all = yr::ecs::inspect_world_json(world);
    REQUIRE(inspect_all.has_value());
    REQUIRE(inspect_all->find("main_camera") != std::string::npos);
    REQUIRE(inspect_all->find("sphere_gold") != std::string::npos);

    auto inspect_camera = yr::ecs::inspect_world_json(world, "camera");
    REQUIRE(inspect_camera.has_value());
    REQUIRE(inspect_camera->find("main_camera") != std::string::npos);
    REQUIRE(inspect_camera->find("sphere_gold") == std::string::npos);

    auto inspect_light = yr::ecs::inspect_world_json(world, "light");
    REQUIRE(inspect_light.has_value());
    REQUIRE(inspect_light->find("sun_main") != std::string::npos);
    REQUIRE(inspect_light->find("fill_light") != std::string::npos);
    REQUIRE(inspect_light->find("sphere_gold") == std::string::npos);

    auto inspect_none = yr::ecs::inspect_world_json(world, "non_existent_entity");
    REQUIRE(inspect_none.has_value());
    REQUIRE(inspect_none->find("main_camera") == std::string::npos);
}

TEST_CASE("VFS sandbox traversal rejection and directory read guard", "[core][vfs][regression]") {
    const auto temp_dir = std::filesystem::temp_directory_path() / "yunreal_test_vfs_sandbox";
    std::filesystem::remove_all(temp_dir);
    std::filesystem::create_directories(temp_dir / "assets" / "sub");

    yr::Vfs vfs(temp_dir);
    vfs.mount("assets://", "assets");

    auto esc1 = vfs.resolve("assets://../secret.txt");
    REQUIRE_FALSE(esc1.has_value());
    REQUIRE(esc1.error().code == yr::ErrorCode::InvalidArgument);

    auto esc2 = vfs.resolve("assets://sub/../../secret.txt");
    REQUIRE_FALSE(esc2.has_value());
    REQUIRE(esc2.error().code == yr::ErrorCode::InvalidArgument);

    auto esc_drive = vfs.resolve("assets://C:/Windows/win.ini");
    REQUIRE_FALSE(esc_drive.has_value());
    REQUIRE(esc_drive.error().code == yr::ErrorCode::InvalidArgument);

    auto esc_root = vfs.resolve("../../outside.txt");
    REQUIRE_FALSE(esc_root.has_value());
    REQUIRE(esc_root.error().code == yr::ErrorCode::InvalidArgument);

    auto dir_read = vfs.read_binary("assets://sub");
    REQUIRE_FALSE(dir_read.has_value());

    std::filesystem::remove_all(temp_dir);
}

TEST_CASE("Scene codec rejects reserved IDs, parent cycles, and missing prefabs", "[ecs][scene][regression]") {
    SECTION("Reserved and delimiter entity IDs") {
        yr::ecs::World world;
        const std::string reserved_json = R"({"version":"1.0","entities":[{"id":"flecs"}]})";
        auto res1 = yr::ecs::load_scene_json(world, reserved_json);
        REQUIRE_FALSE(res1.has_value());
        REQUIRE(res1.error().code == yr::ErrorCode::SchemaValidationError);

        const std::string dotted_json = R"({"version":"1.0","entities":[{"id":"a.b"}]})";
        auto res2 = yr::ecs::load_scene_json(world, dotted_json);
        REQUIRE_FALSE(res2.has_value());
        REQUIRE(res2.error().code == yr::ErrorCode::SchemaValidationError);
        REQUIRE_FALSE(world.raw().lookup("a").is_valid());
    }

    SECTION("Two-node parent cycle does not mutate world") {
        yr::ecs::World world;
        const std::string cycle_json = R"({
            "version": "1.0",
            "entities": [
                {"id": "node_a", "parent": "node_b"},
                {"id": "node_b", "parent": "node_a"}
            ]
        })";
        auto res = yr::ecs::load_scene_json(world, cycle_json);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
        REQUIRE_FALSE(world.raw().lookup("node_a").is_valid());
        REQUIRE_FALSE(world.raw().lookup("node_b").is_valid());
    }

    SECTION("Self-parent cycle is rejected") {
        yr::ecs::World world;
        const std::string self_cycle = R"({
            "version": "1.0",
            "entities": [{"id": "self_node", "parent": "self_node"}]
        })";
        auto res = yr::ecs::load_scene_json(world, self_cycle);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::SchemaValidationError);
        REQUIRE_FALSE(world.raw().lookup("self_node").is_valid());
    }

    SECTION("Missing prefab is rejected before mutating world") {
        yr::ecs::World world;
        const std::string bad_prefab = R"({
            "version": "1.0",
            "entities": [{"id": "inst_node", "prefab": "missing_prefab"}]
        })";
        auto res = yr::ecs::load_scene_json(world, bad_prefab);
        REQUIRE_FALSE(res.has_value());
        REQUIRE(res.error().code == yr::ErrorCode::NotFound);
        REQUIRE_FALSE(world.raw().lookup("inst_node").is_valid());
    }
}

TEST_CASE("Scene JSON loader accepts a UTF-8 BOM", "[ecs][scene][regression]") {
    // PowerShell 5.1 `Set-Content -Encoding utf8` and many Windows editors prepend a BOM.
    const std::string bom_scene = std::string("\xEF\xBB\xBF") + R"({
  "version": "1.0",
  "entities": [ { "id": "bom_entity", "components": { "Transform": { "position": [1.0, 2.0, 3.0] } } } ]
})";
    yr::ecs::World world;
    auto doc = yr::ecs::load_scene_json(world, bom_scene);
    REQUIRE(doc.has_value());
    CHECK(world.raw().lookup("bom_entity").is_valid());
}

TEST_CASE("validate_path_within_roots confines paths to allowed roots", "[core][vfs][security]") {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "yr_path_guard_core";
    fs::remove_all(base);
    const fs::path root = base / "root";
    const fs::path other = base / "root_sibling"; // shares a name prefix with root
    fs::create_directories(root / "sub");
    fs::create_directories(other);
    const std::array<fs::path, 1> roots{root};
    const auto check = [&](const fs::path& p) { return yr::validate_path_within_roots(p, roots); };

    SECTION("inside the root, existing or not") {
        REQUIRE(check(root).has_value());
        REQUIRE(check(root / "sub").has_value());
        auto missing = check("sub/new/file.png");
        REQUIRE(missing.has_value());
        REQUIRE(*missing == fs::canonical(root) / "sub" / "new" / "file.png");
        REQUIRE(check("sub/../file.png").has_value());
    }
    SECTION("escapes are rejected") {
        REQUIRE_FALSE(check("..").has_value());
        REQUIRE_FALSE(check("../root_sibling/x").has_value());
        REQUIRE_FALSE(check("sub/missing/../../../x").has_value());
        REQUIRE_FALSE(check(other / "x").has_value());
        REQUIRE_FALSE(check(base).has_value());
        REQUIRE_FALSE(check(base.root_path() / "yr_nope").has_value());
        REQUIRE_FALSE(check(fs::path{}).has_value());
#ifdef _WIN32
        REQUIRE_FALSE(check("\\Windows\\win.ini").has_value());
        REQUIRE_FALSE(check("Q:relative.txt").has_value());
#endif
    }
    SECTION("symlink or junction pointing outside is rejected") {
        const fs::path link = root / "link";
#ifdef _WIN32
        // Junctions need no privilege, unlike directory symlinks.
        const std::string cmd =
            "cmd /c mklink /J \"" + link.string() + "\" \"" + other.string() + "\" >nul";
        REQUIRE(std::system(cmd.c_str()) == 0);
#else
        fs::create_directory_symlink(other, link);
#endif
        REQUIRE_FALSE(check("link").has_value());
        REQUIRE_FALSE(check("link/new.txt").has_value());
        fs::remove(other); // a dangling link must fail closed
        REQUIRE_FALSE(check("link/new.txt").has_value());
        fs::remove(link);
    }
    SECTION("multiple roots and relative_base") {
        const std::array<fs::path, 2> two{root, other};
        REQUIRE(yr::validate_path_within_roots(other / "x", two).has_value());
        REQUIRE(yr::validate_path_within_roots("x", two, other).has_value());
        REQUIRE_FALSE(yr::validate_path_within_roots("x", roots, other).has_value());
    }
    SECTION("empty roots leave paths unrestricted") {
        auto res = yr::validate_path_within_roots("a/../../b", {});
        REQUIRE(res.has_value());
        REQUIRE(*res == fs::path("a/../../b").lexically_normal());
    }
    fs::remove_all(base);
}

TEST_CASE("PostProcessVolume fog/tonemap fields round-trip and legacy JSON keeps defaults",
          "[ecs][scene][postfx]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[{"id":"vol","components":{"PostProcessVolume":{
        "fog_max_distance":1500.0,"fog_height_falloff":0.01,"fog_base_height":12.5,
        "aerial_perspective_strength":2.5,"tonemap_contrast":1.2,"tonemap_saturation":0.9,"tonemap_look":1}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    auto vol = world.raw().lookup("vol");
    REQUIRE(vol.is_valid());
    const auto& pp = vol.get<yr::ecs::PostProcessVolume>();
    REQUIRE(pp.fog_max_distance == 1500.0f);
    REQUIRE(pp.fog_base_height == 12.5f);
    REQUIRE(pp.aerial_perspective_strength == 2.5f);
    REQUIRE(pp.tonemap_look == 1u);

    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    const auto& pp2 = world2.raw().lookup("vol").get<yr::ecs::PostProcessVolume>();
    REQUIRE(pp2.fog_max_distance == 1500.0f);
    REQUIRE(pp2.fog_height_falloff == 0.01f);
    REQUIRE(pp2.fog_base_height == 12.5f);
    REQUIRE(pp2.aerial_perspective_strength == 2.5f);
    REQUIRE(pp2.tonemap_contrast == 1.2f);
    REQUIRE(pp2.tonemap_saturation == 0.9f);
    REQUIRE(pp2.tonemap_look == 1u);

    // Legacy scene: new keys missing -> Phase 0 defaults (identical to the previous look).
    yr::ecs::World legacy;
    const std::string old_json = R"({"version":"1.0","entities":[{"id":"vol","components":{"PostProcessVolume":{
        "bloom_enabled":true,"fog_density":0.014}}}]})";
    REQUIRE(yr::ecs::load_scene_json(legacy, old_json).has_value());
    const auto& pp3 = legacy.raw().lookup("vol").get<yr::ecs::PostProcessVolume>();
    REQUIRE(pp3.fog_density == 0.014f);
    REQUIRE(pp3.fog_max_distance == 200.0f);
    REQUIRE(pp3.fog_height_falloff == 0.035f);
    REQUIRE(pp3.fog_base_height == 0.0f);
    REQUIRE(pp3.aerial_perspective_strength == 1.0f);
    REQUIRE(pp3.tonemap_contrast == 1.0f);
    REQUIRE(pp3.tonemap_saturation == 1.0f);
    REQUIRE(pp3.tonemap_look == 0u);
}

TEST_CASE("perspective_reversed_z maps near to 1, far to 0 and resolves distant depth", "[ecs][math][reversed_z]") {
    constexpr yr::f32 kNear = 0.15f;
    constexpr yr::f32 kFar = 3200.0f;
    const yr::Mat4 rev = yr::ecs::perspective_reversed_z(glm::radians(60.0f), 16.0f / 9.0f, kNear, kFar);
    const yr::Mat4 std_z = glm::perspectiveRH_ZO(glm::radians(60.0f), 16.0f / 9.0f, kNear, kFar);
    const auto ndc_z = [](const yr::Mat4& proj, yr::f32 dist) {
        const yr::Vec4 clip = proj * yr::Vec4(0.0f, 0.0f, -dist, 1.0f);
        return clip.z / clip.w;
    };

    REQUIRE(std::abs(ndc_z(rev, kNear) - 1.0f) < 1e-6f);
    REQUIRE(std::abs(ndc_z(rev, kFar)) < 1e-6f);
    // Same RH perspective divide as GLM: TAA jitter on proj[2][0]/[2][1] keeps its sign.
    REQUIRE(rev[2][3] == -1.0f);
    REQUIRE(rev[0][0] == std_z[0][0]);
    REQUIRE(rev[1][1] == std_z[1][1]);
    // Monotonic: closer = larger depth.
    REQUIRE(ndc_z(rev, 1.0f) > ndc_z(rev, 10.0f));
    REQUIRE(ndc_z(rev, 10.0f) > ndc_z(rev, 1000.0f));

    // 1000 m vs 1000.5 m: positive f32 bit patterns are ordered, so their difference counts ULPs.
    const auto ulps = [](yr::f32 a, yr::f32 b) {
        return std::abs(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(a)) -
                        static_cast<std::int64_t>(std::bit_cast<std::int32_t>(b)));
    };
    const yr::f32 rev_a = ndc_z(rev, 1000.0f);
    const yr::f32 rev_b = ndc_z(rev, 1000.5f);
    const yr::f32 std_a = ndc_z(std_z, 1000.0f);
    const yr::f32 std_b = ndc_z(std_z, 1000.5f);
    const std::int64_t rev_ulps = ulps(rev_a, rev_b);
    const std::int64_t std_ulps = ulps(std_a, std_b);
    INFO("reversed " << rev_a << " vs " << rev_b << " (" << rev_ulps << " ulps), standard " << std_a << " vs "
                     << std_b << " (" << std_ulps << " ulps)");
    REQUIRE(rev_a > rev_b);
    REQUIRE(rev_b > 0.0f);
    REQUIRE(rev_ulps > 1000);
    REQUIRE(rev_ulps > 100 * std_ulps);
}
