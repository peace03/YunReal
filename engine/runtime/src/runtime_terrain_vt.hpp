#pragma once
// ECR-G02 software sparse virtual texturing for the terrain macro albedo: the `.yun.vt` page pack
// format and the streamer that loads pages on a JobSystem worker, uploads at most N per frame into
// the Texture2DArray page cache (LRU) and keeps the indirection texture pointing every page at its
// nearest resident ancestor (the root page is always resident, so nothing samples black).
#include "yunreal/core/jobs.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <span>
#include <vector>

namespace yr::runtime::vt {

/// `.yun.vt` (little endian): this header, one u64 file offset per page (mip 0 row-major, then
/// mip 1, ...), then the uncompressed pages of 136 x 136 RGBA8 texels (128 payload + 4 px border).
struct VtPackHeader {
    std::array<char, 8> magic{'Y', 'U', 'N', 'V', 'T', 'P', 'K', '1'};
    u32 virtual_size = 0; ///< texels per side at mip 0: 128 * 2^k, at most 32768
    u32 page_texels = render::terrain_vt::kPageTexels;
    u32 border = render::terrain_vt::kPageBorder;
    u32 mip_count = 0;  ///< down to the single root page
    u32 page_count = 0; ///< over all mips
    u32 reserved = 0;
};
static_assert(sizeof(VtPackHeader) == 32);

inline constexpr usize kPageBytes =
    static_cast<usize>(render::terrain_vt::kPagePayload) * render::terrain_vt::kPagePayload * 4u;

/// RGBA8 color of virtual texel (x, y) of `mip` (x, y < virtual_size >> mip).
using VtTexelFn = std::function<std::array<u8, 4>(u32 mip, u32 x, u32 y)>;

/// Streams a pack whose page borders repeat the clamped neighbor texels of the same mip.
[[nodiscard]] Result<void> write_vt_pack(std::ostream& out, u32 virtual_size, const VtTexelFn& texel);
[[nodiscard]] Result<std::vector<u8>> build_vt_pack(u32 virtual_size, const VtTexelFn& texel);
[[nodiscard]] Result<void> write_vt_pack_file(const std::filesystem::path& path, u32 virtual_size,
                                              const VtTexelFn& texel);

/// Random page access to a pack on disk or in memory; read_page is thread-safe.
class VtPageSource {
public:
    [[nodiscard]] static Result<std::shared_ptr<VtPageSource>> open_file(const std::filesystem::path& path);
    [[nodiscard]] static Result<std::shared_ptr<VtPageSource>> from_memory(std::vector<u8> bytes);

    [[nodiscard]] const VtPackHeader& header() const noexcept { return header_; }
    [[nodiscard]] u32 pages_per_side() const noexcept { return header_.virtual_size / header_.page_texels; }
    /// kPageBytes of page (mip, x, y).
    [[nodiscard]] Result<std::vector<u8>> read_page(u32 mip, u32 x, u32 y) const;

    struct Impl;
    VtPageSource(const VtPackHeader& header, std::unique_ptr<Impl> impl);
    ~VtPageSource();

private:
    VtPackHeader header_{};
    std::unique_ptr<Impl> impl_;
};

struct VtStreamerDesc {
    u32 max_uploads_per_frame = 8;
    u32 max_physical_pages = 256; ///< page cache slices, clamped to max_texture_array_layers()
    u32 max_inflight_loads = 32;  ///< pages being read or waiting for upload
    bool srgb = true;             ///< page cache format (macro albedo is color data)
};

struct VtStreamerStats {
    f64 update_ms = 0.0; ///< CPU time of the last update()
    u32 uploads = 0;     ///< pages uploaded by the last update()
    u32 requested = 0;   ///< feedback ids handed to the last update()
    u32 resident = 0;
    u32 loading = 0;
    u64 total_uploads = 0;
    u64 evictions = 0;
};

class VtStreamer {
public:
    VtStreamer() = default;
    ~VtStreamer();
    VtStreamer(const VtStreamer&) = delete;
    VtStreamer& operator=(const VtStreamer&) = delete;

    /// Creates the page cache and indirection texture and uploads the root page synchronously.
    [[nodiscard]] Result<void> init(rhi::IRhiDevice& device, std::shared_ptr<VtPageSource> source,
                                    const VtStreamerDesc& desc = {});
    /// Main thread, once per frame: queues loads for `feedback` page ids, uploads finished loads
    /// (at most max_uploads_per_frame) and refreshes the indirection mips that changed. Never
    /// waits for file I/O or the GPU.
    void update(rhi::IRhiDevice& device, std::span<const u32> feedback);
    /// Waits for worker reads, then frees the GPU textures.
    void destroy(rhi::IRhiDevice& device);

    /// Fills the vt_* fields of `terrain`.
    void apply(render::PbrTerrainData& terrain) const noexcept;
    [[nodiscard]] const VtStreamerStats& stats() const noexcept { return stats_; }
    [[nodiscard]] u32 capacity() const noexcept { return static_cast<u32>(slots_.size()); }
    [[nodiscard]] u32 mip_count() const noexcept { return mips_; }
    /// Mip of the resident page that page (mip, x, y) samples from (its own when resident).
    [[nodiscard]] u32 resolved_mip(u32 mip, u32 x, u32 y) const noexcept;

    struct Shared;

private:
    struct Slot {
        u32 id = render::terrain_vt::kNoPage;
        u64 last_used = 0;
    };
    struct Loaded {
        u32 id = 0;
        u64 frame = 0;
        std::vector<u8> bytes; ///< empty = read failed
    };
    [[nodiscard]] usize page_index(u32 mip, u32 x, u32 y) const noexcept;
    void refresh_subtree(u32 mip, u32 x, u32 y);
    [[nodiscard]] i32 choose_slot() const noexcept;
    void upload_loaded(rhi::IRhiDevice& device);

    std::shared_ptr<Shared> shared_;
    std::unique_ptr<JobSystem> jobs_;
    VtStreamerDesc desc_{};
    rhi::TextureHandle physical_{};
    rhi::TextureHandle indirection_{};
    u32 pages0_ = 0;
    u32 mips_ = 0;
    std::vector<std::vector<i32>> slot_of_; ///< per mip: slot, -1 absent, -2 loading
    std::vector<std::vector<u32>> table_;   ///< per mip: packed RGBA8 indirection texels
    std::vector<Slot> slots_;
    std::vector<Loaded> ready_;
    std::vector<u32> candidates_;
    u32 dirty_mips_ = 0; ///< refresh_subtree marks mips [0, dirty_mips_) for upload
    u32 inflight_ = 0;
    u64 frame_ = 0;
    VtStreamerStats stats_{};
};

} // namespace yr::runtime::vt
