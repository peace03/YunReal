#include "runtime_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/source_path.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <unordered_set>

namespace yr::runtime {

namespace {

[[nodiscard]] std::filesystem::path resolve_gdeflate_shader_path(const std::filesystem::path& shader_root) {
    if (!shader_root.empty()) {
        const auto p = shader_root / "vfs" / "gdeflate_decompress.slang";
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            return p;
        }
    }
    const auto src = yr::source_path(__FILE__);
    const auto repo = src.parent_path().parent_path().parent_path().parent_path();
    return repo / "shaders" / "vfs" / "gdeflate_decompress.slang";
}

[[nodiscard]] Result<void> write_bytes(const std::filesystem::path& p, std::span<const u8> data) {
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to write staged .pak asset: " + p.string());
    }
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    if (!out) {
        return make_error(ErrorCode::IoError, "Failed to flush staged .pak asset: " + p.string());
    }
    return {};
}

} // namespace

Result<void> EngineRuntime::mount_pak(const std::filesystem::path& pak_path,
                                      vfs::MountLayer layer,
                                      const vfs::PublicKey& trusted_public_key,
                                      u32 sub_priority) {
    if (!impl_) {
        return make_error(ErrorCode::InvalidArgument, "EngineRuntime is not created.");
    }
    return impl_->pak_vfs.mount_pak(pak_path, layer, trusted_public_key, sub_priority);
}

bool EngineRuntime::unmount_pak(std::string_view pack_name) {
    return impl_ ? impl_->pak_vfs.unmount_pak(pack_name) : false;
}

vfs::PakVfs& EngineRuntime::pak_vfs() noexcept {
    return impl_->pak_vfs;
}

const vfs::PakVfs& EngineRuntime::pak_vfs() const noexcept {
    return impl_->pak_vfs;
}

Result<ecs::SceneDocument> EngineRuntime::load_scene_from_pak(std::string_view virtual_scene_path,
                                                              vfs::GpuDecompressBackend gpu_backend) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "EngineRuntime must be initialized before load_scene_from_pak().");
    }
    const std::string norm_scene = vfs::normalize_virtual_path(virtual_scene_path);
    if (norm_scene.empty() || !impl_->pak_vfs.exists(norm_scene)) {
        return make_error(ErrorCode::NotFound,
                          "Scene not found in mounted .pak VFS: " + std::string(virtual_scene_path));
    }

    static std::atomic<u64> s_stage_counter{0};
    std::error_code ec;
    const auto temp_base = std::filesystem::temp_directory_path(ec) / "yunreal_pak_stage";
    const auto stage_dir = temp_base / ("stage_" + std::to_string(s_stage_counter.fetch_add(1)) + "_" +
                                        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(stage_dir, ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "Failed to create .pak staging directory.", ec.message());
    }

    const auto entries = impl_->pak_vfs.list_entries();
    std::vector<std::string> gdeflate_paths;
    std::vector<std::string> cpu_paths;
    for (const auto& info : entries) {
        if (info.entry.codec_enum() == vfs::CompressionCodec::GDeflate) {
            gdeflate_paths.push_back(info.entry.virtual_path);
        } else {
            cpu_paths.push_back(info.entry.virtual_path);
        }
    }

    // Decompress CPU/Zstd entries.
    for (const auto& vp : cpu_paths) {
        auto bytes = impl_->pak_vfs.read_binary(vp);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (auto wr = write_bytes(stage_dir / detail::path_from_utf8(vp), *bytes); !wr) {
            return std::unexpected(wr.error());
        }
    }

    // Decompress GDeflate GPU entries in one batched GPU dispatch when RHI is enabled.
    if (!gdeflate_paths.empty()) {
        if (impl_->device) {
            if (!impl_->gpu_gdeflate_initialized) {
                std::vector<u8> spirv;
                if (auto compiler = asset::create_slang_compiler()) {
                    const auto shader_path = resolve_gdeflate_shader_path(impl_->config.shader_root);
                    if (auto compiled = (*compiler)->compile(asset::ShaderCompileDesc{
                            .source_path = shader_path.string(),
                            .entry_point = "main",
                            .target = asset::ShaderTarget::SpirV,
                        })) {
                        spirv = std::move(compiled->bytecode);
                    }
                }
                if (auto init = impl_->gpu_gdeflate.initialize(*impl_->device, spirv); !init) {
                    return std::unexpected(init.error());
                }
                impl_->gpu_gdeflate_initialized = true;
            }
            auto batch_res = impl_->pak_vfs.read_gdeflate_batch_gpu(
                impl_->gpu_gdeflate, gdeflate_paths, gpu_backend, true);
            if (!batch_res) {
                return std::unexpected(batch_res.error());
            }
            for (usize i = 0; i < gdeflate_paths.size(); ++i) {
                if (auto wr = write_bytes(stage_dir / detail::path_from_utf8(gdeflate_paths[i]),
                                          batch_res->outputs[i]);
                    !wr) {
                    return std::unexpected(wr.error());
                }
            }
        } else {
            for (const auto& vp : gdeflate_paths) {
                auto bytes = impl_->pak_vfs.read_binary(vp);
                if (!bytes) return std::unexpected(bytes.error());
                if (auto wr = write_bytes(stage_dir / detail::path_from_utf8(vp), *bytes); !wr) {
                    return std::unexpected(wr.error());
                }
            }
        }
    }

    // Clean up previous staging dir if any.
    if (!impl_->pak_staging_dir.empty()) {
        std::filesystem::remove_all(impl_->pak_staging_dir, ec);
    }
    impl_->pak_staging_dir = stage_dir;

    return load_scene_file(stage_dir / detail::path_from_utf8(norm_scene));
}

} // namespace yr::runtime
