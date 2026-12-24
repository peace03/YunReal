#include "yunreal/vfs/pak_vfs.hpp"
#include "yunreal/vfs/compression.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <glaze/glaze.hpp>
#include <unordered_set>

namespace yr::vfs {

namespace {

[[nodiscard]] bool constant_time_hex_equal(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    u8 diff = 0;
    for (usize i = 0; i < a.size(); ++i) {
        diff |= static_cast<u8>(a[i] ^ b[i]);
    }
    return diff == 0;
}

[[nodiscard]] bool slot_outranks(const std::tuple<u8, u32, u64>& a,
                                 const std::tuple<u8, u32, u64>& b) noexcept {
    return a > b;
}

} // namespace

Result<std::shared_ptr<PakArchive>> PakArchive::open_verified(
    const std::filesystem::path& pak_path,
    const PublicKey& trusted_public_key) {
    std::error_code ec;
    const u64 file_size = std::filesystem::file_size(pak_path, ec);
    if (ec || file_size < kPakHeaderSize) {
        return make_error(ErrorCode::IoError,
                          "Cannot open .pak or file shorter than header: " + pak_path.string());
    }

    std::ifstream file(pak_path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open .pak: " + pak_path.string());
    }

    PakHeader header{};
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!file) {
        return make_error(ErrorCode::IoError, "Failed to read .pak header: " + pak_path.string());
    }
    if (header.magic != kPakMagic || header.format_version != kPakFormatVersion ||
        header.header_size != kPakHeaderSize) {
        return make_error(ErrorCode::ParseError, "Invalid .pak magic or unsupported format version.");
    }
    if ((header.flags & kPakFlagSigned) == 0u) {
        return make_error(ErrorCode::SchemaValidationError, "Unsigned .pak archives are blocked.");
    }
    if (header.manifest_size == 0 ||
        header.manifest_offset < kPakHeaderSize ||
        header.payload_end_offset < kPakHeaderSize ||
        header.payload_end_offset > header.manifest_offset ||
        header.manifest_offset > file_size ||
        header.manifest_size != file_size - header.manifest_offset) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Tampered .pak header bounds or unexpected trailing bytes detected.");
    }

    std::vector<u8> manifest_bytes(static_cast<usize>(header.manifest_size));
    file.seekg(static_cast<std::streamoff>(header.manifest_offset), std::ios::beg);
    file.read(reinterpret_cast<char*>(manifest_bytes.data()),
              static_cast<std::streamsize>(manifest_bytes.size()));
    if (!file) {
        return make_error(ErrorCode::IoError, "Failed to read .pak manifest bytes.");
    }

    // Verify Ed25519 signature BEFORE trusting or parsing any manifest content.
    std::array<u8, 64> header_prefix{};
    std::memcpy(header_prefix.data(), &header, header_prefix.size());
    const std::vector<u8> sign_payload = build_pak_signing_payload(header_prefix, manifest_bytes);
    if (!ed25519_verify(trusted_public_key, header.signature, sign_payload)) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Blocked tampered or untrusted .pak: Ed25519 manifest signature verification failed.");
    }

    PakManifest manifest{};
    const std::string_view manifest_sv(reinterpret_cast<const char*>(manifest_bytes.data()),
                                       manifest_bytes.size());
    if (const auto err = glz::read_json(manifest, manifest_sv); err) {
        return make_error(ErrorCode::ParseError, "Failed to parse verified .pak manifest JSON.");
    }
    if (manifest.format_version != kPakFormatVersion) {
        return make_error(ErrorCode::ParseError, "Manifest format_version mismatch.");
    }

    auto archive = std::make_shared<PakArchive>();
    archive->file_path_ = pak_path;
    archive->header_ = header;
    archive->manifest_ = std::move(manifest);
    archive->index_.reserve(archive->manifest_.entries.size());

    for (usize i = 0; i < archive->manifest_.entries.size(); ++i) {
        const auto& e = archive->manifest_.entries[i];
        const std::string norm = normalize_virtual_path(e.virtual_path);
        if (norm.empty() || norm != e.virtual_path) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Invalid or non-canonical virtual_path in .pak manifest: " + e.virtual_path);
        }
        if (e.data_offset < kPakHeaderSize ||
            e.data_offset > header.payload_end_offset ||
            e.compressed_size > header.payload_end_offset - e.data_offset) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Entry payload range exceeds .pak bounds: " + e.virtual_path);
        }
        if (e.content_hash_hex.size() != 64u || e.compressed_hash_hex.size() != 64u) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Entry missing BLAKE2b-256 digests: " + e.virtual_path);
        }
        archive->index_[e.virtual_path] = i;
    }

    return archive;
}

PakVerifyReport PakArchive::verify_full(const std::filesystem::path& pak_path,
                                        const PublicKey& trusted_public_key) {
    PakVerifyReport report{};
    auto opened = open_verified(pak_path, trusted_public_key);
    if (!opened) {
        report.valid = false;
        report.signature_ok = false;
        report.failure_reason = opened.error().message;
        return report;
    }
    const auto& archive = *opened;
    report.signature_ok = true;
    report.pack_name = archive->manifest_.pack_name;
    report.entry_count = static_cast<u32>(archive->manifest_.entries.size());

    for (const auto& entry : archive->manifest_.entries) {
        ++report.payload_hashes_checked;
        auto raw = archive->read_raw_verified(entry);
        if (!raw) {
            ++report.payload_hash_mismatches;
            if (report.failure_reason.empty()) {
                report.failure_reason = raw.error().message;
            }
        }
    }
    report.valid = (report.payload_hash_mismatches == 0u);
    return report;
}

const PakEntryDesc* PakArchive::find_entry(std::string_view virtual_path) const noexcept {
    const std::string norm = normalize_virtual_path(virtual_path);
    const auto it = index_.find(norm);
    if (it == index_.end()) {
        return nullptr;
    }
    return &manifest_.entries[it->second];
}

Result<std::vector<u8>> PakArchive::read_raw_verified(const PakEntryDesc& entry) const {
    std::ifstream file(file_path_, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open .pak for reading: " + file_path_.string());
    }
    std::vector<u8> compressed(static_cast<usize>(entry.compressed_size));
    if (!compressed.empty()) {
        file.seekg(static_cast<std::streamoff>(entry.data_offset), std::ios::beg);
        file.read(reinterpret_cast<char*>(compressed.data()),
                  static_cast<std::streamsize>(compressed.size()));
        if (!file) {
            return make_error(ErrorCode::IoError, "Failed to read .pak entry payload: " + entry.virtual_path);
        }
    }
    const std::string actual_hex = to_hex(blake2b_256(compressed));
    if (!constant_time_hex_equal(actual_hex, entry.compressed_hash_hex)) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Blocked tampered .pak payload (compressed BLAKE2b-256 mismatch): " + entry.virtual_path);
    }
    return compressed;
}

Result<std::vector<u8>> PakArchive::read_decompressed_cpu(const PakEntryDesc& entry) const {
    auto raw = read_raw_verified(entry);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    std::vector<u8> decoded;
    switch (entry.codec_enum()) {
    case CompressionCodec::None:
        decoded = std::move(*raw);
        break;
    case CompressionCodec::Zstd: {
        auto zs = zstd_decompress(*raw, entry.uncompressed_size);
        if (!zs) return std::unexpected(zs.error());
        decoded = std::move(*zs);
        break;
    }
    case CompressionCodec::GDeflate: {
        auto gd = gdeflate_decompress_cpu(*raw, entry.uncompressed_size);
        if (!gd) return std::unexpected(gd.error());
        decoded = std::move(*gd);
        break;
    }
    default:
        return make_error(ErrorCode::UnsupportedFeature, "Unknown compression codec in .pak entry.");
    }
    if (decoded.size() != entry.uncompressed_size) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Decompressed size mismatch for .pak entry: " + entry.virtual_path);
    }
    const std::string actual_hex = to_hex(blake2b_256(decoded));
    if (!constant_time_hex_equal(actual_hex, entry.content_hash_hex)) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Blocked tampered .pak payload (uncompressed BLAKE2b-256 mismatch): " + entry.virtual_path);
    }
    return decoded;
}

Result<void> PakVfs::mount_pak(const std::filesystem::path& pak_path,
                               MountLayer layer,
                               const PublicKey& trusted_public_key,
                               u32 sub_priority) {
    auto archive = PakArchive::open_verified(pak_path, trusted_public_key);
    if (!archive) {
        return std::unexpected(archive.error());
    }
    mounts_.push_back(MountSlot{
        .archive = std::move(*archive),
        .layer = layer,
        .sub_priority = sub_priority,
        .mount_seq = next_mount_seq_++,
    });
    return {};
}

bool PakVfs::unmount_pak(std::string_view pack_name) {
    const auto old_size = mounts_.size();
    std::erase_if(mounts_, [&](const MountSlot& s) {
        return s.archive && s.archive->manifest().pack_name == pack_name;
    });
    return mounts_.size() != old_size;
}

void PakVfs::clear_mounts() {
    mounts_.clear();
}

const PakVfs::MountSlot* PakVfs::find_winning_mount(const std::string& normalized_path,
                                                    const PakEntryDesc*& out_entry) const noexcept {
    const MountSlot* best = nullptr;
    const PakEntryDesc* best_entry = nullptr;
    std::tuple<u8, u32, u64> best_rank{0, 0, 0};

    for (const auto& slot : mounts_) {
        if (!slot.archive) continue;
        const PakEntryDesc* e = slot.archive->find_entry(normalized_path);
        if (!e) continue;
        const std::tuple<u8, u32, u64> rank{
            static_cast<u8>(slot.layer), slot.sub_priority, slot.mount_seq};
        if (!best || slot_outranks(rank, best_rank)) {
            best = &slot;
            best_entry = e;
            best_rank = rank;
        }
    }
    out_entry = best_entry;
    return best;
}

bool PakVfs::exists(std::string_view virtual_path) const noexcept {
    const std::string norm = normalize_virtual_path(virtual_path);
    if (norm.empty()) return false;
    const PakEntryDesc* entry = nullptr;
    return find_winning_mount(norm, entry) != nullptr;
}

std::optional<MountedEntryInfo> PakVfs::resolve_entry(std::string_view virtual_path) const {
    const std::string norm = normalize_virtual_path(virtual_path);
    if (norm.empty()) return std::nullopt;
    const PakEntryDesc* entry = nullptr;
    const MountSlot* slot = find_winning_mount(norm, entry);
    if (!slot || !entry) return std::nullopt;
    return MountedEntryInfo{
        .pack_name = slot->archive->manifest().pack_name,
        .layer = slot->layer,
        .layer_priority = slot->sub_priority,
        .entry = *entry,
    };
}

std::vector<MountedEntryInfo> PakVfs::list_entries() const {
    std::unordered_set<std::string> seen;
    std::vector<MountedEntryInfo> out;
    for (const auto& slot : mounts_) {
        if (!slot.archive) continue;
        for (const auto& e : slot.archive->manifest().entries) {
            if (seen.insert(e.virtual_path).second) {
                if (auto resolved = resolve_entry(e.virtual_path)) {
                    out.push_back(std::move(*resolved));
                }
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const MountedEntryInfo& a, const MountedEntryInfo& b) {
        return a.entry.virtual_path < b.entry.virtual_path;
    });
    return out;
}

Result<std::vector<u8>> PakVfs::read_raw(std::string_view virtual_path) const {
    const std::string norm = normalize_virtual_path(virtual_path);
    if (norm.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Invalid virtual_path.");
    }
    const PakEntryDesc* entry = nullptr;
    const MountSlot* slot = find_winning_mount(norm, entry);
    if (!slot || !entry) {
        return make_error(ErrorCode::NotFound, "Asset not found in mounted .pak VFS: " + norm);
    }
    return slot->archive->read_raw_verified(*entry);
}

Result<std::vector<u8>> PakVfs::read_binary(std::string_view virtual_path) const {
    const std::string norm = normalize_virtual_path(virtual_path);
    if (norm.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Invalid virtual_path.");
    }
    const PakEntryDesc* entry = nullptr;
    const MountSlot* slot = find_winning_mount(norm, entry);
    if (!slot || !entry) {
        return make_error(ErrorCode::NotFound, "Asset not found in mounted .pak VFS: " + norm);
    }
    return slot->archive->read_decompressed_cpu(*entry);
}

Result<std::string> PakVfs::read_text(std::string_view virtual_path) const {
    auto bytes = read_binary(virtual_path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

Result<GDeflateCpuBatchResult> PakVfs::read_gdeflate_batch_gpu(
    GpuGDeflateDecompressor& gpu,
    std::span<const std::string> virtual_paths,
    GpuDecompressBackend backend,
    bool verify_uncompressed_hashes) const {
    if (virtual_paths.empty()) {
        return make_error(ErrorCode::InvalidArgument, "read_gdeflate_batch_gpu requires at least one path.");
    }

    std::vector<std::vector<u8>> compressed_blobs;
    std::vector<PakEntryDesc> resolved_entries;
    compressed_blobs.reserve(virtual_paths.size());
    resolved_entries.reserve(virtual_paths.size());

    for (const auto& vp : virtual_paths) {
        const std::string norm = normalize_virtual_path(vp);
        const PakEntryDesc* entry = nullptr;
        const MountSlot* slot = find_winning_mount(norm, entry);
        if (!slot || !entry) {
            return make_error(ErrorCode::NotFound, "Asset not found in mounted .pak VFS: " + norm);
        }
        if (entry->codec_enum() != CompressionCodec::GDeflate) {
            return make_error(ErrorCode::InvalidArgument,
                              "Entry is not GDeflate-compressed: " + entry->virtual_path);
        }
        auto raw = slot->archive->read_raw_verified(*entry);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        compressed_blobs.push_back(std::move(*raw));
        resolved_entries.push_back(*entry);
    }

    std::vector<GDeflateBatchItem> batch;
    batch.reserve(compressed_blobs.size());
    for (usize i = 0; i < compressed_blobs.size(); ++i) {
        batch.push_back(GDeflateBatchItem{
            .compressed_blob = compressed_blobs[i],
            .uncompressed_size = resolved_entries[i].uncompressed_size,
        });
    }

    auto res = gpu.decompress_batch_to_cpu(batch, backend);
    if (!res) {
        return std::unexpected(res.error());
    }
    if (verify_uncompressed_hashes) {
        for (usize i = 0; i < res->outputs.size(); ++i) {
            const std::string actual_hex = to_hex(blake2b_256(res->outputs[i]));
            if (!constant_time_hex_equal(actual_hex, resolved_entries[i].content_hash_hex)) {
                return make_error(ErrorCode::SchemaValidationError,
                                  "GPU decompressed payload hash mismatch: " + resolved_entries[i].virtual_path);
            }
        }
    }
    return res;
}

} // namespace yr::vfs
