#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace yr::vfs {

/// AI SBOM release gate (Phase H-c2): the C++ twin of `release_block_reasons` in scripts/yunreal.py.
/// Every pack in packs/packs.json declares code_license, weights_license, base_model, distilled_from and
/// commercial_tier; anything missing, unknown or unverified blocks. There is no override.
struct SbomPack {
    std::string id;
    bool redistributable = false;
    std::vector<std::string> block_reasons; ///< Empty = releasable
    struct File {
        u64 size = 0;
        std::string sha256;
    };
    std::vector<File> files;
};

class ReleaseGate {
public:
    /// An empty path gives a gate that knows no pack, so any weight file or AI provenance is refused.
    /// A non-empty path must parse and every pack entry must be well formed.
    [[nodiscard]] static Result<ReleaseGate> load(const std::filesystem::path& packs_json);

    /// Refuses one file of a release: model weights (by extension, or by the SHA-256 of a registered pack
    /// file) unless their pack is releasable and redistributable, and files whose `<name>.ai.json`
    /// sidecar ({"ai_packs": [...]}) names a pack that is unknown or blocked.
    [[nodiscard]] Result<void> check_file(const std::filesystem::path& source, std::span<const u8> bytes) const;

    [[nodiscard]] const std::vector<SbomPack>& packs() const noexcept { return packs_; }

private:
    std::vector<SbomPack> packs_;
};

} // namespace yr::vfs
