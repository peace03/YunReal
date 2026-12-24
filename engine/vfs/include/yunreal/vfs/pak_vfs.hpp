#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/vfs/gpu_gdeflate.hpp"
#include "yunreal/vfs/pak_crypto.hpp"
#include "yunreal/vfs/pak_format.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::vfs {

struct MountedEntryInfo {
    std::string pack_name;
    MountLayer layer = MountLayer::Base;
    u32 layer_priority = 0;
    PakEntryDesc entry;
};

struct PakVerifyReport {
    bool valid = false;
    bool signature_ok = false;
    u32 entry_count = 0;
    u32 payload_hashes_checked = 0;
    u32 payload_hash_mismatches = 0;
    std::string pack_name;
    std::string failure_reason;
};

/// Read-only opened .pak archive whose header & manifest passed Ed25519 signature verification.
class PakArchive {
public:
    PakArchive() = default;
    ~PakArchive() = default;

    /// Opens and strictly verifies the .pak header, bounds, and Ed25519 manifest signature.
    /// Rejects any tampered, truncated, or untrusted .pak before exposing any entry.
    [[nodiscard]] static Result<std::shared_ptr<PakArchive>> open_verified(
        const std::filesystem::path& pak_path,
        const PublicKey& trusted_public_key);

    /// Performs a full offline audit: signature + every entry's compressed BLAKE2b-256 digest.
    [[nodiscard]] static PakVerifyReport verify_full(const std::filesystem::path& pak_path,
                                                     const PublicKey& trusted_public_key);

    [[nodiscard]] const PakManifest& manifest() const noexcept { return manifest_; }
    [[nodiscard]] const std::filesystem::path& file_path() const noexcept { return file_path_; }
    [[nodiscard]] const PakEntryDesc* find_entry(std::string_view virtual_path) const noexcept;

    /// Reads raw (compressed) bytes and checks the entry's compressed BLAKE2b-256 digest.
    [[nodiscard]] Result<std::vector<u8>> read_raw_verified(const PakEntryDesc& entry) const;

    /// Reads and decompresses an entry on CPU (None/Zstd/GDeflate) and verifies its uncompressed digest.
    [[nodiscard]] Result<std::vector<u8>> read_decompressed_cpu(const PakEntryDesc& entry) const;

private:
    std::filesystem::path file_path_;
    PakHeader header_{};
    PakManifest manifest_{};
    std::unordered_map<std::string, usize> index_;
};

/// Multi-archive VFS with strict mount priority: Patch > Dlc > Base.
class PakVfs {
public:
    PakVfs() = default;
    ~PakVfs() = default;

    /// Mounts a signed .pak archive at the requested priority layer.
    /// Rejects tampered or untrusted archives immediately.
    [[nodiscard]] Result<void> mount_pak(const std::filesystem::path& pak_path,
                                         MountLayer layer,
                                         const PublicKey& trusted_public_key,
                                         u32 sub_priority = 0);

    bool unmount_pak(std::string_view pack_name);
    void clear_mounts();

    [[nodiscard]] usize mount_count() const noexcept { return mounts_.size(); }
    [[nodiscard]] bool exists(std::string_view virtual_path) const noexcept;
    [[nodiscard]] std::optional<MountedEntryInfo> resolve_entry(std::string_view virtual_path) const;
    [[nodiscard]] std::vector<MountedEntryInfo> list_entries() const;

    /// Reads raw (on-disk compressed) bytes from the winning mount and verifies its compressed hash.
    [[nodiscard]] Result<std::vector<u8>> read_raw(std::string_view virtual_path) const;

    /// Reads and decompresses an asset on CPU (None/Zstd/GDeflate) from the winning mount.
    [[nodiscard]] Result<std::vector<u8>> read_binary(std::string_view virtual_path) const;
    [[nodiscard]] Result<std::string> read_text(std::string_view virtual_path) const;

    /// Reads a batch of GDeflate entries from mounted .paks and decompresses them on GPU in one batch
    /// (HardwareNv VK_NV_memory_decompression or vendor-neutral ComputeFallback).
    /// Verifies compressed hashes before GPU upload and uncompressed hashes after readback.
    [[nodiscard]] Result<GDeflateCpuBatchResult> read_gdeflate_batch_gpu(
        GpuGDeflateDecompressor& gpu,
        std::span<const std::string> virtual_paths,
        GpuDecompressBackend backend = GpuDecompressBackend::Auto,
        bool verify_uncompressed_hashes = true) const;

private:
    struct MountSlot {
        std::shared_ptr<PakArchive> archive;
        MountLayer layer = MountLayer::Base;
        u32 sub_priority = 0;
        u64 mount_seq = 0;
    };

    [[nodiscard]] const MountSlot* find_winning_mount(const std::string& normalized_path,
                                                      const PakEntryDesc*& out_entry) const noexcept;

    std::vector<MountSlot> mounts_;
    u64 next_mount_seq_ = 1;
};

} // namespace yr::vfs
