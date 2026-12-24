#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/vfs/release_gate.hpp"
#include "yunreal/vfs/asset_cooker.hpp"
#include "yunreal/vfs/compression.hpp"
#include "yunreal/vfs/gpu_gdeflate.hpp"
#include "yunreal/vfs/pak_crypto.hpp"
#include "yunreal/vfs/pak_vfs.hpp"

#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace yr;
using namespace yr::vfs;

void write_file(const std::filesystem::path& path, std::span<const u8> data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    REQUIRE(out.good());
}

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    write_file(path, std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
}

std::vector<u8> make_bc7_like_payload(usize size_bytes, u32 seed) {
    std::mt19937 rng(seed);
    std::vector<u8> buf(size_bytes);
    // Simulate realistic BC7 texture blocks: repeating local palettes + smooth gradients + noise.
    for (usize i = 0; i < size_bytes; i += 16u) {
        const u8 mode = static_cast<u8>((i / 64u) % 4u);
        const u8 base = static_cast<u8>((i / 128u + seed) & 0xFFu);
        for (usize j = 0; j < 16u && i + j < size_bytes; ++j) {
            if (j < 6u) {
                buf[i + j] = static_cast<u8>(base + mode * 17u + j * 3u);
            } else if ((i / 16u) % 5u == 0u) {
                buf[i + j] = static_cast<u8>(rng() & 0xFFu);
            } else {
                buf[i + j] = static_cast<u8>((base ^ (j * 29u)) & 0xFFu);
            }
        }
    }
    return buf;
}

std::vector<u8> make_incompressible_payload(usize size_bytes, u32 seed) {
    std::mt19937 rng(seed);
    std::vector<u8> buf(size_bytes);
    for (usize i = 0; i < size_bytes; ++i) {
        buf[i] = static_cast<u8>(rng() & 0xFFu);
    }
    return buf;
}

std::vector<u8> make_repetitive_payload(usize size_bytes) {
    std::vector<u8> buf(size_bytes);
    const std::string pattern = "YunReal-Terrain-Heightmap-Block-0123456789ABCDEF-";
    for (usize i = 0; i < size_bytes; ++i) {
        buf[i] = static_cast<u8>(pattern[i % pattern.size()]);
    }
    return buf;
}

} // namespace

TEST_CASE("Zstd version is pinned >= 1.6.0 and CMake refuses older versions (CVE-2026-124851)",
          "[vfs][zstd][cve]") {
    const ZstdVersion ver = zstd_runtime_version();
    REQUIRE(ver.version_number >= 10600u);
    REQUIRE(ver.major >= 1u);
    REQUIRE((ver.major > 1u || ver.minor >= 6u));

    const auto tmp = yr::test::unique_temp_path("zstd_cmake_guard");
    const auto old_h = tmp / "old_zstd.h";
    const auto new_h = tmp / "new_zstd.h";
    write_text_file(old_h,
                    "#define ZSTD_VERSION_MAJOR 1\n"
                    "#define ZSTD_VERSION_MINOR 5\n"
                    "#define ZSTD_VERSION_RELEASE 7\n");
    write_text_file(new_h,
                    "#define ZSTD_VERSION_MAJOR 1\n"
                    "#define ZSTD_VERSION_MINOR 6\n"
                    "#define ZSTD_VERSION_RELEASE 0\n");

    const std::filesystem::path script =
        std::filesystem::path(YR_REPO_ROOT) / "cmake" / "CheckZstdVersion.cmake";
    REQUIRE(std::filesystem::exists(script));

    const std::string cmd_old = std::string("\"\"") + YR_CMAKE_COMMAND + "\" -DYR_TEST_ZSTD_HEADER=\"" +
                                old_h.string() + "\" -P \"" + script.string() + "\" >nul 2>&1\"";
    const std::string cmd_new = std::string("\"\"") + YR_CMAKE_COMMAND + "\" -DYR_TEST_ZSTD_HEADER=\"" +
                                new_h.string() + "\" -P \"" + script.string() + "\" >nul 2>&1\"";
    REQUIRE(std::system(cmd_old.c_str()) != 0);
    REQUIRE(std::system(cmd_new.c_str()) == 0);
}

TEST_CASE("Zstd 1.6.0 compression roundtrip and corruption rejection", "[vfs][zstd]") {
    const auto payload = make_repetitive_payload(128u * 1024u + 37u);
    auto compressed = zstd_compress(payload, 3);
    REQUIRE(compressed.has_value());
    REQUIRE(compressed->size() < payload.size() / 4u);

    auto restored = zstd_decompress(*compressed, payload.size());
    REQUIRE(restored.has_value());
    REQUIRE(*restored == payload);

    // Wrong expected size is rejected.
    REQUIRE_FALSE(zstd_decompress(*compressed, payload.size() + 1u).has_value());

    // Corrupted payload is rejected.
    auto bad = *compressed;
    bad[bad.size() / 2u] ^= 0xFFu;
    REQUIRE_FALSE(zstd_decompress(bad, payload.size()).has_value());
}

TEST_CASE("GDeflate TileStream CPU roundtrip across small, exact-tile, multi-tile, and random data",
          "[vfs][gdeflate]") {
    const std::vector<std::vector<u8>> cases = {
        make_repetitive_payload(19u),
        make_bc7_like_payload(65536u, 11u),
        make_bc7_like_payload(65536u * 3u + 137u, 22u),
        make_incompressible_payload(70000u, 33u), // triggers stored/uncompressed blocks
    };

    for (const auto& orig : cases) {
        auto comp = gdeflate_compress(orig, 6);
        REQUIRE(comp.has_value());

        auto info = gdeflate_parse_tiles(*comp);
        REQUIRE(info.has_value());
        REQUIRE(info->uncompressed_size == orig.size());
        const u32 expected_tiles = static_cast<u32>((orig.size() + kGDeflateTileSize - 1u) / kGDeflateTileSize);
        REQUIRE(info->num_tiles == expected_tiles);

        auto decomp = gdeflate_decompress_cpu(*comp, orig.size());
        REQUIRE(decomp.has_value());
        REQUIRE(*decomp == orig);
    }
}

TEST_CASE("Dependency-graph cooking, signed manifest tamper blocking, and Patch > Dlc > Base priority",
          "[vfs][pak][security]") {
    const auto tmp = yr::test::unique_temp_path("pak_dag_security");
    const auto root = tmp / "assets";

    // Create a multi-level asset graph: scene -> gltf -> (bin + shared BC7 DDS) + terrain + script.
    const auto dds_bytes = make_bc7_like_payload(96u * 1024u, 101u);
    const auto bin_bytes = make_bc7_like_payload(80u * 1024u, 202u);
    const auto terrain_bytes = make_repetitive_payload(131072u);
    const std::string script_base = "export function version() { return 'base'; }\n";
    const std::string script_dlc = "export function version() { return 'dlc'; }\n";
    const std::string script_patch = "export function version() { return 'patch'; }\n";

    write_file(root / "textures" / "albedo_bc7.dds", dds_bytes);
    write_file(root / "meshes" / "crate.bin", bin_bytes);
    write_text_file(root / "meshes" / "crate.gltf",
                    R"({"asset":{"version":"2.0"},"buffers":[{"uri":"crate.bin"}],"images":[{"uri":"../textures/albedo_bc7.dds"}]})");
    write_file(root / "terrain" / "heightmap.r16", terrain_bytes);
    write_text_file(root / "scripts" / "game.ts", script_base);
    write_text_file(root / "scenes" / "level1.yun.scene.json",
                    R"({"version":"1.0","entities":[{"id":"m","components":{"MeshRenderer":{"mesh":"../meshes/crate.gltf"},"Terrain":{"heightmap":"../terrain/heightmap.r16"},"ScriptComponent":{"module_path":"../scripts/game.ts"}}}]})");

    // Generate ephemeral test keypairs (never committed to repository).
    auto kp = generate_signing_keypair(KeySeed{1, 2, 3, 4, 5});
    auto other_kp = generate_signing_keypair(KeySeed{9, 8, 7, 6, 5});
    REQUIRE(kp.has_value());
    REQUIRE(other_kp.has_value());

    const auto base_pak = tmp / "base.pak";
    auto base_rep = cook_pak(CookRequest{
        .pack_name = "base",
        .layer = MountLayer::Base,
        .asset_root = root,
        .scene_paths = {root / "scenes" / "level1.yun.scene.json"},
        .output_pak_path = base_pak,
        .signing_key = kp->secret_key,
    });
    REQUIRE(base_rep.has_value());
    REQUIRE(base_rep->entry_count == 6u);
    REQUIRE(base_rep->dependency_edges >= 5u);
    REQUIRE(base_rep->gdeflate_entries >= 3u); // dds + bin + terrain
    REQUIRE(base_rep->zstd_entries >= 1u);     // scene / gltf / script

    // Cook DLC and Patch override paks.
    write_text_file(tmp / "dlc_game.ts", script_dlc);
    write_text_file(tmp / "dlc_only.txt", "dlc_only_payload");
    write_text_file(tmp / "patch_game.ts", script_patch);

    const auto dlc_pak = tmp / "dlc.pak";
    REQUIRE(cook_pak(CookRequest{
                .pack_name = "dlc1",
                .layer = MountLayer::Dlc,
                .extra_entries = {
                    CookSourceEntry{"scripts/game.ts", tmp / "dlc_game.ts", AssetCategory::General},
                    CookSourceEntry{"dlc/info.txt", tmp / "dlc_only.txt", AssetCategory::General},
                },
                .output_pak_path = dlc_pak,
                .signing_key = kp->secret_key,
            })
                .has_value());

    const auto patch_pak = tmp / "patch.pak";
    REQUIRE(cook_pak(CookRequest{
                .pack_name = "patch1",
                .layer = MountLayer::Patch,
                .extra_entries = {
                    CookSourceEntry{"scripts/game.ts", tmp / "patch_game.ts", AssetCategory::General},
                },
                .output_pak_path = patch_pak,
                .signing_key = kp->secret_key,
            })
                .has_value());

    // Mount in scrambled order (Patch, Base, Dlc) and verify Patch > Dlc > Base priority!
    PakVfs vfs;
    REQUIRE(vfs.mount_pak(patch_pak, MountLayer::Patch, kp->public_key).has_value());
    REQUIRE(vfs.mount_pak(base_pak, MountLayer::Base, kp->public_key).has_value());
    REQUIRE(vfs.mount_pak(dlc_pak, MountLayer::Dlc, kp->public_key).has_value());

    auto resolved_script = vfs.resolve_entry("scripts/game.ts");
    REQUIRE(resolved_script.has_value());
    REQUIRE(resolved_script->layer == MountLayer::Patch);
    auto text_patch = vfs.read_text("scripts/game.ts");
    REQUIRE(text_patch.has_value());
    REQUIRE(*text_patch == script_patch);

    // Unmount patch -> DLC must win over Base!
    REQUIRE(vfs.unmount_pak("patch1"));
    auto text_dlc = vfs.read_text("scripts/game.ts");
    REQUIRE(text_dlc.has_value());
    REQUIRE(*text_dlc == script_dlc);

    // Unmount DLC -> Base must win!
    REQUIRE(vfs.unmount_pak("dlc1"));
    auto text_base = vfs.read_text("scripts/game.ts");
    REQUIRE(text_base.has_value());
    REQUIRE(*text_base == script_base);

    // Verify full roundtrip of binary assets from Base.
    auto read_dds = vfs.read_binary("textures/albedo_bc7.dds");
    REQUIRE(read_dds.has_value());
    REQUIRE(*read_dds == dds_bytes);

    // ---- Tamper resistance checks ----
    // 1) Untrusted public key must be blocked.
    REQUIRE_FALSE(PakArchive::open_verified(base_pak, other_kp->public_key).has_value());

    // Helper to copy base.pak and mutate bytes.
    auto load_raw_file = [](const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::vector<u8>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    const std::vector<u8> good_bytes = load_raw_file(base_pak);

    // 2) Flip 1 bit in signature (header[64..128)) -> blocked on mount.
    {
        auto mutated = good_bytes;
        mutated[70] ^= 0x01u;
        const auto p = tmp / "tampered_sig.pak";
        write_file(p, mutated);
        REQUIRE_FALSE(PakArchive::open_verified(p, kp->public_key).has_value());
    }

    // 3) Flip 1 bit in manifest JSON at end of file -> blocked on mount.
    {
        auto mutated = good_bytes;
        mutated[mutated.size() - 10u] ^= 0x01u;
        const auto p = tmp / "tampered_manifest.pak";
        write_file(p, mutated);
        REQUIRE_FALSE(PakArchive::open_verified(p, kp->public_key).has_value());
    }

    // 4) Flip 1 bit inside compressed payload -> blocked by verify_full AND on read!
    {
        auto mutated = good_bytes;
        mutated[kPakHeaderSize + 16u] ^= 0x80u;
        const auto p = tmp / "tampered_payload.pak";
        write_file(p, mutated);
        const auto rep = PakArchive::verify_full(p, kp->public_key);
        REQUIRE_FALSE(rep.valid);
        REQUIRE(rep.payload_hash_mismatches >= 1u);

        PakVfs tampered_vfs;
        REQUIRE(tampered_vfs.mount_pak(p, MountLayer::Base, kp->public_key).has_value());
        bool any_blocked = false;
        for (const auto& info : tampered_vfs.list_entries()) {
            if (!tampered_vfs.read_binary(info.entry.virtual_path).has_value()) {
                any_blocked = true;
                break;
            }
        }
        REQUIRE(any_blocked);
    }

    // 5) Appending trailing byte -> blocked on mount.
    {
        auto mutated = good_bytes;
        mutated.push_back(0x42u);
        const auto p = tmp / "tampered_trailing.pak";
        write_file(p, mutated);
        REQUIRE_FALSE(PakArchive::open_verified(p, kp->public_key).has_value());
    }
}

TEST_CASE("GPU GDeflate hardware (VK_NV_memory_decompression) and compute fallback are bit-identical",
          "[vfs][gpu][gdeflate]") {
    auto dev_res = rhi::create_rhi_device(rhi::RhiDeviceDesc{
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
        .prefer_memory_decompression = true,
    });
    REQUIRE(dev_res.has_value());
    auto& device = **dev_res;

    auto compiler = asset::create_slang_compiler();
    REQUIRE(compiler.has_value());
    const auto shader_path =
        std::filesystem::path(YR_REPO_ROOT) / "shaders" / "vfs" / "gdeflate_decompress.slang";
    auto compiled = (*compiler)->compile(asset::ShaderCompileDesc{
        .source_path = shader_path.string(),
        .entry_point = "main",
        .target = asset::ShaderTarget::SpirV,
    });
    REQUIRE(compiled.has_value());
    REQUIRE_FALSE(compiled->bytecode.empty());

    GpuGDeflateDecompressor gpu;
    REQUIRE(gpu.initialize(device, compiled->bytecode).has_value());
    REQUIRE(gpu.compute_fallback_ready());

    // Mixed batch: tiny asset, medium asset, exact 64 KiB tile, multi-tile BC7, incompressible random,
    // and large terrain buffer — deliberately unsorted to exercise descending-size batch sorting.
    const std::vector<std::vector<u8>> originals = {
        make_repetitive_payload(37u),
        make_bc7_like_payload(4096u, 7u),
        make_bc7_like_payload(65536u, 13u),
        make_bc7_like_payload(256u * 1024u + 519u, 29u),
        make_incompressible_payload(70000u, 41u),
        make_repetitive_payload(512u * 1024u + 13u),
    };

    std::vector<std::vector<u8>> compressed_blobs;
    std::vector<GDeflateBatchItem> batch;
    compressed_blobs.reserve(originals.size());
    batch.reserve(originals.size());
    for (const auto& orig : originals) {
        auto c = gdeflate_compress(orig, 6);
        REQUIRE(c.has_value());
        compressed_blobs.push_back(std::move(*c));
    }
    for (usize i = 0; i < originals.size(); ++i) {
        batch.push_back(GDeflateBatchItem{
            .compressed_blob = compressed_blobs[i],
            .uncompressed_size = originals[i].size(),
        });
    }

    // 1) Vendor-neutral Vulkan compute fallback (single batched dispatch, sorted descending).
    auto comp_res = gpu.decompress_batch_to_cpu(batch, GpuDecompressBackend::ComputeFallback);
    REQUIRE(comp_res.has_value());
    REQUIRE(comp_res->backend_used == GpuDecompressBackend::ComputeFallback);
    REQUIRE(comp_res->dispatch_count == 1u);
    REQUIRE(comp_res->sorted_descending);
    REQUIRE(comp_res->outputs.size() == originals.size());
    for (usize i = 0; i < originals.size(); ++i) {
        REQUIRE(comp_res->outputs[i] == originals[i]);
    }

    // 2) Hardware VK_NV_memory_decompression path (when supported on NVIDIA GPU).
    if (gpu.hardware_nv_supported()) {
        auto hw_res = gpu.decompress_batch_to_cpu(batch, GpuDecompressBackend::HardwareNv);
        REQUIRE(hw_res.has_value());
        REQUIRE(hw_res->backend_used == GpuDecompressBackend::HardwareNv);
        REQUIRE(hw_res->dispatch_count == 1u);
        REQUIRE(hw_res->sorted_descending);
        REQUIRE(hw_res->outputs.size() == originals.size());
        for (usize i = 0; i < originals.size(); ++i) {
            REQUIRE(hw_res->outputs[i] == originals[i]);
            REQUIRE(hw_res->outputs[i] == comp_res->outputs[i]); // Bit-identical HW == Compute!
        }
    }

    // 3) End-to-end signed .pak -> PakVfs::read_gdeflate_batch_gpu on both paths.
    const auto tmp = yr::test::unique_temp_path("pak_gpu_e2e");
    auto kp = generate_signing_keypair(KeySeed{42, 43, 44});
    REQUIRE(kp.has_value());

    std::vector<CookSourceEntry> entries;
    std::vector<std::string> vpaths;
    for (usize i = 0; i < originals.size(); ++i) {
        const std::string vp = "gpu_assets/blob_" + std::to_string(i) + ".dds";
        const auto p = tmp / ("blob_" + std::to_string(i) + ".dds");
        write_file(p, originals[i]);
        entries.push_back(CookSourceEntry{vp, p, AssetCategory::TextureBc7});
        vpaths.push_back(vp);
    }
    const auto pak_path = tmp / "gpu_batch.pak";
    auto cook_rep = cook_pak(CookRequest{
        .pack_name = "gpu_batch",
        .layer = MountLayer::Base,
        .extra_entries = entries,
        .output_pak_path = pak_path,
        .signing_key = kp->secret_key,
        .policy = CookPolicy{.force_codec = CompressionCodec::GDeflate},
    });
    REQUIRE(cook_rep.has_value());

    PakVfs vfs;
    REQUIRE(vfs.mount_pak(pak_path, MountLayer::Base, kp->public_key).has_value());

    auto pak_comp = vfs.read_gdeflate_batch_gpu(gpu, vpaths, GpuDecompressBackend::ComputeFallback, true);
    REQUIRE(pak_comp.has_value());
    REQUIRE(pak_comp->outputs == originals);

    if (gpu.hardware_nv_supported()) {
        auto pak_hw = vfs.read_gdeflate_batch_gpu(gpu, vpaths, GpuDecompressBackend::HardwareNv, true);
        REQUIRE(pak_hw.has_value());
        REQUIRE(pak_hw->outputs == originals);
        REQUIRE(pak_hw->outputs == pak_comp->outputs);
    }

    gpu.shutdown();
    REQUIRE(device.validation_error_count() == 0u);
}

TEST_CASE("AI SBOM release gate fails closed when cooking", "[vfs][release-gate]") {
    const auto tmp = yr::test::unique_temp_path("release_gate");
    const auto root = tmp / "assets";
    auto kp = generate_signing_keypair(KeySeed{4, 4, 4});
    REQUIRE(kp.has_value());
    write_text_file(root / "scene.yun.scene.json", R"({"version":"1.0","entities":[]})");
    write_text_file(root / "weights.onnx", "abc"); // SHA-256 of "abc" below
    write_text_file(root / "clip.glb", "glb");

    const std::string lic =
        R"({"spdx":"MIT","version":"1","url":"https://example.invalid/l","verified":"2026-01-01"})";
    const auto pack = [&](std::string_view id, std::string_view tier, std::string_view base, bool redistributable) {
        return "\"" + std::string(id) + "\":{\"redistributable\":" + (redistributable ? "true" : "false") +
               ",\"code_license\":" + lic + ",\"weights_license\":" + lic + ",\"base_model\":" + std::string(base) +
               ",\"distilled_from\":[],\"commercial_tier\":\"" + std::string(tier) +
               "\",\"files\":[{\"size\":3,\"sha256\":"
               "\"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\"}]}";
    };
    const auto manifest = tmp / "packs.json";
    const auto cook = [&](const std::string& packs, const char* extra) {
        write_text_file(manifest, "{\"packs\":{" + packs + "}}");
        CookRequest req{.pack_name = "gate",
                        .asset_root = root,
                        .scene_paths = {root / "scene.yun.scene.json"},
                        .output_pak_path = tmp / "out.pak",
                        .signing_key = kp->secret_key,
                        .pack_manifest_path = manifest};
        if (extra != nullptr) {
            req.extra_entries = {{.virtual_path = extra, .source_path = root / extra}};
        }
        std::filesystem::remove(tmp / "out.pak");
        const bool ok = cook_pak(req).has_value();
        REQUIRE(std::filesystem::exists(tmp / "out.pak") == ok);
        return ok;
    };

    const std::string good = pack("good", "production", "[]", true);
    CHECK(cook(good, "weights.onnx"));
    CHECK_FALSE(cook(pack("exp", "experimental_only", "[]", true), "weights.onnx"));
    CHECK_FALSE(cook(pack("unv", "production", "\"unverified\"", true), "weights.onnx"));
    CHECK_FALSE(cook(pack("local", "production", "[]", false), "weights.onnx"));
    CHECK_FALSE(cook(pack("odd", "beta", "[]", true), nullptr));    // unknown tier: manifest rejected
    CHECK_FALSE(cook(pack("odd", "production", "null", true), nullptr)); // unknown field value
    CHECK_FALSE(cook(R"("bare":{})", nullptr));                     // missing fields
    write_text_file(root / "other.safetensors", "not registered");
    CHECK_FALSE(cook(good, "other.safetensors"));

    // Generated outputs carry their pack in a sidecar.
    const std::string exp = good + "," + pack("exp", "experimental_only", "[]", true);
    write_text_file(root / "clip.glb.ai.json", R"({"ai_packs":["good"]})");
    CHECK(cook(exp, "clip.glb"));
    write_text_file(root / "clip.glb.ai.json", R"({"ai_packs":["exp"]})");
    CHECK_FALSE(cook(exp, "clip.glb"));
    write_text_file(root / "clip.glb.ai.json", R"({"ai_packs":["nobody"]})");
    CHECK_FALSE(cook(exp, "clip.glb"));
    write_text_file(root / "clip.glb.ai.json", "{}");
    CHECK_FALSE(cook(exp, "clip.glb"));

    // The repository manifest itself parses.
    const auto real = ReleaseGate::load(std::filesystem::path(YR_REPO_ROOT) / "packs" / "packs.json");
    REQUIRE(real.has_value());
    CHECK(real->packs().size() >= 9u);
    std::filesystem::remove_all(tmp);
}
