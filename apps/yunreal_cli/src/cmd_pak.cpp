#include "cmd_pak.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/source_path.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/vfs/asset_cooker.hpp"
#include "yunreal/vfs/compression.hpp"
#include "yunreal/vfs/gpu_gdeflate.hpp"
#include "yunreal/vfs/pak_crypto.hpp"
#include "yunreal/vfs/pak_vfs.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace yr::cli {

struct PakBenchReport {
    std::string adapter_name;
    std::string zstd_version;
    bool nv_hw_supported = false;
    bool ext_mem_decomp_available = false;
    u32 total_entries = 0;
    u32 zstd_entries = 0;
    u32 gdeflate_entries = 0;
    u32 gdeflate_tiles = 0;
    u64 gdeflate_compressed_bytes = 0;
    u64 gdeflate_uncompressed_bytes = 0;
    u64 zstd_compressed_bytes = 0;
    u64 zstd_uncompressed_bytes = 0;
    u32 runs = 0;
    f64 zstd_cpu_median_ms = 0.0;
    f64 gdeflate_cpu_median_ms = 0.0;
    f64 gdeflate_compute_gpu_median_ms = 0.0;
    f64 gdeflate_compute_total_median_ms = 0.0;
    f64 gdeflate_hw_nv_gpu_median_ms = 0.0;
    f64 gdeflate_hw_nv_total_median_ms = 0.0;
    bool hw_and_compute_bit_identical = false;
    bool cpu_and_compute_bit_identical = false;
    u32 validation_errors = 0;
};

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::optional<vfs::MountLayer> parse_layer(std::string_view s) noexcept {
    if (s == "base") return vfs::MountLayer::Base;
    if (s == "dlc") return vfs::MountLayer::Dlc;
    if (s == "patch") return vfs::MountLayer::Patch;
    return std::nullopt;
}

[[nodiscard]] std::optional<vfs::CompressionCodec> parse_codec(std::string_view s) noexcept {
    if (s == "none") return vfs::CompressionCodec::None;
    if (s == "zstd") return vfs::CompressionCodec::Zstd;
    if (s == "gdeflate") return vfs::CompressionCodec::GDeflate;
    return std::nullopt;
}

void print_pak_usage() {
    std::cout << "Usage: yunreal_cli pak <subcommand> [options]\n\n"
              << "Subcommands:\n"
              << "  keygen  --pub <pub.key> --sec <sec.key>              Generate an Ed25519 signing keypair\n"
              << "  cook    --name <pack> --root <dir> --scene <path>    Cook scene DAG into a signed .pak\n"
              << "          [--scene <path>]... [--layer base|dlc|patch] [--priority <n>]\n"
              << "          --key <sec.key> --out <out.pak> [--force-codec zstd|gdeflate|none]\n"
              << "  verify  --pak <file.pak> --pub <pub.key>             Verify signature and all payload hashes\n"
              << "  inspect --pak <file.pak> --pub <pub.key>             Print verified manifest JSON\n"
              << "  bench   --pak <file.pak> --pub <pub.key> [--runs 5]  Benchmark CPU/Compute/HW-NV GDeflate\n";
}

[[nodiscard]] f64 median_of(std::vector<f64> vals) {
    if (vals.empty()) return 0.0;
    std::sort(vals.begin(), vals.end());
    const usize n = vals.size();
    return (n % 2u == 1u) ? vals[n / 2u] : 0.5 * (vals[n / 2u - 1u] + vals[n / 2u]);
}

/// The AI SBOM release gate always reads the repository manifest; there is deliberately no override flag.
[[nodiscard]] std::filesystem::path locate_pack_manifest() {
    const std::filesystem::path src = yr::source_path(__FILE__);
    const std::filesystem::path repo_root = src.parent_path().parent_path().parent_path().parent_path();
    return repo_root / "packs" / "packs.json";
}

[[nodiscard]] std::filesystem::path locate_gdeflate_shader() {
    const std::filesystem::path src = yr::source_path(__FILE__);
    const std::filesystem::path repo_root = src.parent_path().parent_path().parent_path().parent_path();
    const std::filesystem::path candidate = repo_root / "shaders" / "vfs" / "gdeflate_decompress.slang";
    if (std::filesystem::exists(candidate)) {
        return candidate;
    }
    return std::filesystem::path("shaders/vfs/gdeflate_decompress.slang");
}

int handle_pak_keygen(std::span<std::string_view> args) {
    std::string pub_path;
    std::string sec_path;
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--pub" && i + 1 < args.size()) pub_path = std::string(args[++i]);
        else if (args[i] == "--sec" && i + 1 < args.size()) sec_path = std::string(args[++i]);
        else {
            std::cerr << "Unknown or incomplete argument: " << args[i] << '\n';
            return 1;
        }
    }
    if (pub_path.empty() || sec_path.empty()) {
        std::cerr << "Error: --pub and --sec are required.\n";
        return 1;
    }
    auto kp = vfs::generate_signing_keypair();
    if (!kp) {
        std::cerr << "Keygen failed: " << describe(kp.error()) << '\n';
        return 1;
    }
    if (auto r = vfs::write_key_hex_file(path_from_utf8(pub_path), kp->public_key); !r) {
        std::cerr << "Failed to write public key: " << describe(r.error()) << '\n';
        return 1;
    }
    if (auto r = vfs::write_key_hex_file(path_from_utf8(sec_path), kp->secret_key); !r) {
        std::cerr << "Failed to write secret key: " << describe(r.error()) << '\n';
        return 1;
    }
    std::cout << "{\"ok\":true,\"public_key_hex\":\"" << vfs::to_hex(kp->public_key) << "\"}\n";
    return 0;
}

int handle_pak_cook(std::span<std::string_view> args) {
    vfs::CookRequest req{};
    std::string key_path;
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--name" && i + 1 < args.size()) req.pack_name = std::string(args[++i]);
        else if (args[i] == "--root" && i + 1 < args.size()) req.asset_root = path_from_utf8(args[++i]);
        else if (args[i] == "--scene" && i + 1 < args.size()) req.scene_paths.push_back(path_from_utf8(args[++i]));
        else if (args[i] == "--out" && i + 1 < args.size()) req.output_pak_path = path_from_utf8(args[++i]);
        else if (args[i] == "--key" && i + 1 < args.size()) key_path = std::string(args[++i]);
        else if (args[i] == "--layer" && i + 1 < args.size()) {
            auto l = parse_layer(args[++i]);
            if (!l) {
                std::cerr << "Invalid --layer (expected base|dlc|patch).\n";
                return 1;
            }
            req.layer = *l;
        } else if (args[i] == "--priority" && i + 1 < args.size()) {
            req.layer_priority = static_cast<u32>(std::stoul(std::string(args[++i])));
        } else if (args[i] == "--force-codec" && i + 1 < args.size()) {
            auto c = parse_codec(args[++i]);
            if (!c) {
                std::cerr << "Invalid --force-codec (expected none|zstd|gdeflate).\n";
                return 1;
            }
            req.policy.force_codec = *c;
        } else {
            std::cerr << "Unknown or incomplete argument: " << args[i] << '\n';
            return 1;
        }
    }
    if (key_path.empty()) {
        std::cerr << "Error: --key <sec.key> is required.\n";
        return 1;
    }
    auto sec = vfs::read_secret_key_file(path_from_utf8(key_path));
    if (!sec) {
        std::cerr << "Failed to read signing key: " << describe(sec.error()) << '\n';
        return 1;
    }
    req.signing_key = *sec;
    req.pack_manifest_path = locate_pack_manifest();

    auto report = vfs::cook_pak(req);
    if (!report) {
        std::cerr << "Cook failed: " << describe(report.error()) << '\n';
        return 1;
    }
    std::string json;
    (void)glz::write_json(*report, json);
    std::cout << json << '\n';
    return 0;
}

int handle_pak_verify(std::span<std::string_view> args) {
    std::string pak_path;
    std::string pub_path;
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--pak" && i + 1 < args.size()) pak_path = std::string(args[++i]);
        else if (args[i] == "--pub" && i + 1 < args.size()) pub_path = std::string(args[++i]);
        else {
            std::cerr << "Unknown or incomplete argument: " << args[i] << '\n';
            return 1;
        }
    }
    if (pak_path.empty() || pub_path.empty()) {
        std::cerr << "Error: --pak and --pub are required.\n";
        return 1;
    }
    auto pub = vfs::read_public_key_file(path_from_utf8(pub_path));
    if (!pub) {
        std::cerr << "Failed to read public key: " << describe(pub.error()) << '\n';
        return 1;
    }
    const auto rep = vfs::PakArchive::verify_full(path_from_utf8(pak_path), *pub);
    std::cout << "{\"valid\":" << (rep.valid ? "true" : "false")
              << ",\"signature_ok\":" << (rep.signature_ok ? "true" : "false")
              << ",\"entry_count\":" << rep.entry_count
              << ",\"payload_hashes_checked\":" << rep.payload_hashes_checked
              << ",\"payload_hash_mismatches\":" << rep.payload_hash_mismatches;
    if (!rep.failure_reason.empty()) {
        std::string err_json;
        (void)glz::write_json(rep.failure_reason, err_json);
        std::cout << ",\"failure_reason\":" << err_json;
    }
    std::cout << "}\n";
    return rep.valid ? 0 : 2;
}

int handle_pak_inspect(std::span<std::string_view> args) {
    std::string pak_path;
    std::string pub_path;
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--pak" && i + 1 < args.size()) pak_path = std::string(args[++i]);
        else if (args[i] == "--pub" && i + 1 < args.size()) pub_path = std::string(args[++i]);
        else {
            std::cerr << "Unknown or incomplete argument: " << args[i] << '\n';
            return 1;
        }
    }
    auto pub = vfs::read_public_key_file(path_from_utf8(pub_path));
    if (!pub) {
        std::cerr << "Failed to read public key: " << describe(pub.error()) << '\n';
        return 1;
    }
    auto archive = vfs::PakArchive::open_verified(path_from_utf8(pak_path), *pub);
    if (!archive) {
        std::cerr << "Verify failed: " << describe(archive.error()) << '\n';
        return 2;
    }
    std::string json;
    (void)glz::write_json((*archive)->manifest(), json);
    std::cout << json << '\n';
    return 0;
}

int handle_pak_bench(std::span<std::string_view> args) {
    std::string pak_path;
    std::string pub_path;
    u32 runs = 5;
    for (usize i = 0; i < args.size(); ++i) {
        if (args[i] == "--pak" && i + 1 < args.size()) pak_path = std::string(args[++i]);
        else if (args[i] == "--pub" && i + 1 < args.size()) pub_path = std::string(args[++i]);
        else if (args[i] == "--runs" && i + 1 < args.size()) runs = std::max(1u, static_cast<u32>(std::stoul(std::string(args[++i]))));
        else {
            std::cerr << "Unknown or incomplete argument: " << args[i] << '\n';
            return 1;
        }
    }
    if (pak_path.empty() || pub_path.empty()) {
        std::cerr << "Error: --pak and --pub are required.\n";
        return 1;
    }
    auto pub = vfs::read_public_key_file(path_from_utf8(pub_path));
    if (!pub) {
        std::cerr << "Failed to read public key: " << describe(pub.error()) << '\n';
        return 1;
    }

    vfs::PakVfs vfs;
    if (auto m = vfs.mount_pak(path_from_utf8(pak_path), vfs::MountLayer::Base, *pub); !m) {
        std::cerr << "Mount failed: " << describe(m.error()) << '\n';
        return 2;
    }

    const auto entries = vfs.list_entries();
    std::vector<std::string> zstd_paths;
    std::vector<std::string> gdeflate_paths;

    PakBenchReport rep{};
    const auto zv = vfs::zstd_runtime_version();
    rep.zstd_version = std::to_string(zv.major) + "." + std::to_string(zv.minor) + "." + std::to_string(zv.release);
    rep.total_entries = static_cast<u32>(entries.size());
    rep.runs = runs;

    for (const auto& info : entries) {
        if (info.entry.codec_enum() == vfs::CompressionCodec::Zstd) {
            zstd_paths.push_back(info.entry.virtual_path);
            rep.zstd_compressed_bytes += info.entry.compressed_size;
            rep.zstd_uncompressed_bytes += info.entry.uncompressed_size;
        } else if (info.entry.codec_enum() == vfs::CompressionCodec::GDeflate) {
            gdeflate_paths.push_back(info.entry.virtual_path);
            rep.gdeflate_compressed_bytes += info.entry.compressed_size;
            rep.gdeflate_uncompressed_bytes += info.entry.uncompressed_size;
            rep.gdeflate_tiles += info.entry.tile_count;
        }
    }
    rep.zstd_entries = static_cast<u32>(zstd_paths.size());
    rep.gdeflate_entries = static_cast<u32>(gdeflate_paths.size());

    // Benchmark Zstd CPU entries.
    if (!zstd_paths.empty()) {
        std::vector<f64> samples;
        for (u32 r = 0; r < runs; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            for (const auto& p : zstd_paths) {
                auto data = vfs.read_binary(p);
                if (!data) {
                    std::cerr << "Zstd read failed: " << describe(data.error()) << '\n';
                    return 2;
                }
            }
            samples.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        rep.zstd_cpu_median_ms = median_of(std::move(samples));
    }

    if (!gdeflate_paths.empty()) {
        auto dev_res = rhi::create_rhi_device(rhi::RhiDeviceDesc{
            .headless = true,
            .enable_validation = true,
            .enable_gpu_timestamps = true,
            .prefer_memory_decompression = true,
        });
        if (!dev_res) {
            std::cerr << "RHI init failed: " << describe(dev_res.error()) << '\n';
            return 1;
        }
        auto& dev = **dev_res;
        rep.adapter_name = dev.capabilities().adapter_name;
        rep.nv_hw_supported = dev.capabilities().memory_decompression_gdeflate_supported;
        rep.ext_mem_decomp_available = dev.capabilities().memory_decompression_ext_available;

        auto compiler = asset::create_slang_compiler();
        if (!compiler) {
            std::cerr << "Slang init failed: " << describe(compiler.error()) << '\n';
            return 1;
        }
        auto compiled = (*compiler)->compile(asset::ShaderCompileDesc{
            .source_path = locate_gdeflate_shader().string(),
            .entry_point = "main",
            .target = asset::ShaderTarget::SpirV,
        });
        if (!compiled) {
            std::cerr << "Shader compile failed: " << describe(compiled.error()) << '\n';
            return 1;
        }

        vfs::GpuGDeflateDecompressor gpu;
        if (auto init = gpu.initialize(dev, compiled->bytecode); !init) {
            std::cerr << "GPU GDeflate init failed: " << describe(init.error()) << '\n';
            return 1;
        }

        // CPU reference timing & oracle outputs.
        std::vector<std::vector<u8>> cpu_ref;
        std::vector<f64> cpu_samples;
        for (u32 r = 0; r < runs; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<std::vector<u8>> cur;
            cur.reserve(gdeflate_paths.size());
            for (const auto& p : gdeflate_paths) {
                auto data = vfs.read_binary(p);
                if (!data) {
                    std::cerr << "CPU GDeflate failed: " << describe(data.error()) << '\n';
                    return 2;
                }
                cur.push_back(std::move(*data));
            }
            cpu_samples.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
            if (r == 0) cpu_ref = std::move(cur);
        }
        rep.gdeflate_cpu_median_ms = median_of(std::move(cpu_samples));

        // Compute fallback benchmark.
        std::vector<std::vector<u8>> comp_out;
        std::vector<f64> comp_gpu_ms;
        std::vector<f64> comp_total_ms;
        for (u32 r = 0; r < runs; ++r) {
            auto res = vfs.read_gdeflate_batch_gpu(gpu, gdeflate_paths, vfs::GpuDecompressBackend::ComputeFallback);
            if (!res) {
                std::cerr << "Compute GDeflate failed: " << describe(res.error()) << '\n';
                return 2;
            }
            comp_gpu_ms.push_back(res->gpu_decompress_ms);
            comp_total_ms.push_back(res->total_ms);
            if (r == 0) comp_out = std::move(res->outputs);
        }
        rep.gdeflate_compute_gpu_median_ms = median_of(std::move(comp_gpu_ms));
        rep.gdeflate_compute_total_median_ms = median_of(std::move(comp_total_ms));
        rep.cpu_and_compute_bit_identical = (comp_out == cpu_ref);

        // Hardware VK_NV_memory_decompression benchmark.
        if (rep.nv_hw_supported) {
            std::vector<std::vector<u8>> hw_out;
            std::vector<f64> hw_gpu_ms;
            std::vector<f64> hw_total_ms;
            for (u32 r = 0; r < runs; ++r) {
                auto res = vfs.read_gdeflate_batch_gpu(gpu, gdeflate_paths, vfs::GpuDecompressBackend::HardwareNv);
                if (!res) {
                    std::cerr << "HW NV GDeflate failed: " << describe(res.error()) << '\n';
                    return 2;
                }
                hw_gpu_ms.push_back(res->gpu_decompress_ms);
                hw_total_ms.push_back(res->total_ms);
                if (r == 0) hw_out = std::move(res->outputs);
            }
            rep.gdeflate_hw_nv_gpu_median_ms = median_of(std::move(hw_gpu_ms));
            rep.gdeflate_hw_nv_total_median_ms = median_of(std::move(hw_total_ms));
            rep.hw_and_compute_bit_identical = (hw_out == comp_out) && (hw_out == cpu_ref);
        }
        gpu.shutdown();
        rep.validation_errors = dev.validation_error_count();
    }

    std::string json;
    (void)glz::write_json(rep, json);
    std::cout << json << '\n';
    return (rep.validation_errors == 0u &&
            (gdeflate_paths.empty() || rep.cpu_and_compute_bit_identical) &&
            (!rep.nv_hw_supported || gdeflate_paths.empty() || rep.hw_and_compute_bit_identical))
               ? 0
               : 2;
}

} // namespace

int handle_pak(std::span<std::string_view> args) {
    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
        print_pak_usage();
        return 0;
    }
    const std::string_view cmd = args[0];
    const auto rest = args.subspan(1);
    if (cmd == "keygen") return handle_pak_keygen(rest);
    if (cmd == "cook") return handle_pak_cook(rest);
    if (cmd == "verify") return handle_pak_verify(rest);
    if (cmd == "inspect") return handle_pak_inspect(rest);
    if (cmd == "bench") return handle_pak_bench(rest);
    std::cerr << "Unknown pak subcommand: " << cmd << '\n';
    print_pak_usage();
    return 1;
}

} // namespace yr::cli
