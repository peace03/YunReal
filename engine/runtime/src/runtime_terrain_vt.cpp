// ECR-G02 terrain SVT: `.yun.vt` page packs and the page streamer (see runtime_terrain_vt.hpp).
#include "runtime_terrain_vt.hpp"

#include <taskflow/taskflow.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

namespace yr::runtime::vt {

namespace tvt = render::terrain_vt;

namespace {

/// Pages per side at mip 0 and the mip count of a valid virtual size (0 when invalid).
[[nodiscard]] std::pair<u32, u32> layout_of(u32 virtual_size) noexcept {
    if (virtual_size < tvt::kPageTexels || virtual_size % tvt::kPageTexels != 0u) return {0u, 0u};
    const u32 pages = virtual_size / tvt::kPageTexels;
    if (!std::has_single_bit(pages) || pages > tvt::kMaxPagesPerSide) return {0u, 0u};
    return {pages, static_cast<u32>(std::countr_zero(pages)) + 1u};
}

[[nodiscard]] u32 total_pages(u32 pages0, u32 mips) noexcept {
    u32 n = 0;
    for (u32 m = 0; m < mips; ++m) n += (pages0 >> m) * (pages0 >> m);
    return n;
}

[[nodiscard]] u32 pack_texel(std::array<u8, 4> c) noexcept {
    return static_cast<u32>(c[0]) | (static_cast<u32>(c[1]) << 8u) | (static_cast<u32>(c[2]) << 16u) |
           (static_cast<u32>(c[3]) << 24u);
}

} // namespace

Result<void> write_vt_pack(std::ostream& out, u32 virtual_size, const VtTexelFn& texel) {
    const auto [pages0, mips] = layout_of(virtual_size);
    if (pages0 == 0u || !texel) {
        return make_error(ErrorCode::InvalidArgument, "VT virtual size must be 128 * 2^k <= 32768.");
    }
    const VtPackHeader header{.virtual_size = virtual_size, .mip_count = mips, .page_count = total_pages(pages0, mips)};
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    const u64 data_start = sizeof(header) + static_cast<u64>(header.page_count) * sizeof(u64);
    for (u64 i = 0; i < header.page_count; ++i) {
        const u64 offset = data_start + i * kPageBytes;
        out.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
    }
    std::vector<u8> page(kPageBytes);
    for (u32 m = 0; m < mips; ++m) {
        const i64 size = static_cast<i64>(virtual_size >> m);
        for (u32 py = 0; py < (pages0 >> m); ++py) {
            for (u32 px = 0; px < (pages0 >> m); ++px) {
                for (u32 j = 0; j < tvt::kPagePayload; ++j) {
                    // Border texels repeat the (clamped) neighbors so bilinear stays seamless.
                    const i64 vy = std::clamp<i64>(static_cast<i64>(py) * tvt::kPageTexels + j - tvt::kPageBorder, 0, size - 1);
                    for (u32 i = 0; i < tvt::kPagePayload; ++i) {
                        const i64 vx = std::clamp<i64>(static_cast<i64>(px) * tvt::kPageTexels + i - tvt::kPageBorder, 0, size - 1);
                        const auto c = texel(m, static_cast<u32>(vx), static_cast<u32>(vy));
                        std::memcpy(page.data() + (static_cast<usize>(j) * tvt::kPagePayload + i) * 4u, c.data(), 4u);
                    }
                }
                out.write(reinterpret_cast<const char*>(page.data()), static_cast<std::streamsize>(page.size()));
            }
        }
    }
    if (!out) return make_error(ErrorCode::IoError, "Failed to write VT page pack.");
    return {};
}

Result<std::vector<u8>> build_vt_pack(u32 virtual_size, const VtTexelFn& texel) {
    std::ostringstream out(std::ios::binary);
    if (auto r = write_vt_pack(out, virtual_size, texel); !r) return std::unexpected(r.error());
    const std::string s = std::move(out).str();
    return std::vector<u8>(s.begin(), s.end());
}

Result<void> write_vt_pack_file(const std::filesystem::path& path, u32 virtual_size, const VtTexelFn& texel) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return make_error(ErrorCode::IoError, "Cannot create VT page pack.", path.string());
    return write_vt_pack(out, virtual_size, texel);
}

struct VtPageSource::Impl {
    std::vector<u8> memory; ///< whole pack (memory source) or empty (file source)
    mutable std::ifstream file;
    mutable std::mutex mutex;
    std::vector<u64> offsets;
};

VtPageSource::VtPageSource(const VtPackHeader& header, std::unique_ptr<Impl> impl)
    : header_(header), impl_(std::move(impl)) {}
VtPageSource::~VtPageSource() = default;

namespace {

/// Validates the header and offset table against the pack size.
Result<std::shared_ptr<VtPageSource>> make_source(std::unique_ptr<VtPageSource::Impl> impl,
                                                  std::span<const u8> head, u64 total_bytes,
                                                  const std::function<bool(std::span<u8>, u64)>& read_at) {
    VtPackHeader h{};
    if (head.size() < sizeof(h)) return make_error(ErrorCode::InvalidArgument, "VT pack is truncated.");
    std::memcpy(&h, head.data(), sizeof(h));
    const auto [pages0, mips] = layout_of(h.virtual_size);
    if (h.magic != VtPackHeader{}.magic || pages0 == 0u || h.page_texels != tvt::kPageTexels ||
        h.border != tvt::kPageBorder || h.mip_count != mips || h.page_count != total_pages(pages0, mips)) {
        return make_error(ErrorCode::InvalidArgument, "Not a valid .yun.vt page pack.");
    }
    impl->offsets.resize(h.page_count);
    if (!read_at(std::span<u8>(reinterpret_cast<u8*>(impl->offsets.data()), impl->offsets.size() * sizeof(u64)),
                 sizeof(h))) {
        return make_error(ErrorCode::InvalidArgument, "VT pack offset table is truncated.");
    }
    // Pages live after the header and offset table; an offset into either is corrupt.
    const u64 data_start = sizeof(h) + static_cast<u64>(h.page_count) * sizeof(u64);
    for (const u64 o : impl->offsets) {
        if (o < data_start || o > total_bytes || total_bytes - o < kPageBytes) {
            return make_error(ErrorCode::InvalidArgument, "VT pack page lies outside the file.");
        }
    }
    return std::make_shared<VtPageSource>(h, std::move(impl));
}

} // namespace

Result<std::shared_ptr<VtPageSource>> VtPageSource::open_file(const std::filesystem::path& path) {
    auto impl = std::make_unique<Impl>();
    impl->file.open(path, std::ios::binary);
    std::error_code ec;
    const u64 size = std::filesystem::file_size(path, ec);
    if (!impl->file || ec) return make_error(ErrorCode::NotFound, "Cannot open VT page pack.", path.string());
    std::array<u8, sizeof(VtPackHeader)> head{};
    impl->file.read(reinterpret_cast<char*>(head.data()), head.size());
    std::ifstream& f = impl->file;
    return make_source(std::move(impl), f ? std::span<const u8>(head) : std::span<const u8>(), size,
                       [&f](std::span<u8> dst, u64 at) {
                           f.seekg(static_cast<std::streamoff>(at));
                           f.read(reinterpret_cast<char*>(dst.data()), static_cast<std::streamsize>(dst.size()));
                           return static_cast<bool>(f);
                       });
}

Result<std::shared_ptr<VtPageSource>> VtPageSource::from_memory(std::vector<u8> bytes) {
    auto impl = std::make_unique<Impl>();
    impl->memory = std::move(bytes);
    const std::span<const u8> mem = impl->memory;
    return make_source(std::move(impl), mem, mem.size(), [mem](std::span<u8> dst, u64 at) {
        if (at > mem.size() || mem.size() - at < dst.size()) return false;
        std::memcpy(dst.data(), mem.data() + at, dst.size());
        return true;
    });
}

Result<std::vector<u8>> VtPageSource::read_page(u32 mip, u32 x, u32 y) const {
    const u32 pages = pages_per_side() >> std::min(mip, 31u);
    if (mip >= header_.mip_count || x >= pages || y >= pages) {
        return make_error(ErrorCode::InvalidArgument, "VT page out of range.");
    }
    u64 index = static_cast<u64>(y) * pages + x;
    for (u32 m = 0; m < mip; ++m) index += static_cast<u64>(pages_per_side() >> m) * (pages_per_side() >> m);
    const u64 offset = impl_->offsets[static_cast<usize>(index)];
    std::vector<u8> page(kPageBytes);
    if (!impl_->memory.empty()) {
        std::memcpy(page.data(), impl_->memory.data() + offset, kPageBytes);
        return page;
    }
    std::scoped_lock lock(impl_->mutex);
    impl_->file.clear();
    impl_->file.seekg(static_cast<std::streamoff>(offset));
    impl_->file.read(reinterpret_cast<char*>(page.data()), static_cast<std::streamsize>(page.size()));
    if (!impl_->file) return make_error(ErrorCode::IoError, "Failed to read VT page.");
    return page;
}

// ---- Streamer ---------------------------------------------------------------------------------

/// State shared with worker reads (outlives the streamer while reads are in flight).
struct VtStreamer::Shared {
    std::shared_ptr<VtPageSource> source;
    std::mutex mutex;
    std::vector<Loaded> done;
};

VtStreamer::~VtStreamer() {
    if (jobs_) jobs_->executor().wait_for_all();
}

usize VtStreamer::page_index(u32 mip, u32 x, u32 y) const noexcept {
    return static_cast<usize>(y) * (pages0_ >> mip) + x;
}

Result<void> VtStreamer::init(rhi::IRhiDevice& device, std::shared_ptr<VtPageSource> source,
                              const VtStreamerDesc& desc) {
    if (!source) return make_error(ErrorCode::InvalidArgument, "VT streamer needs a page source.");
    desc_ = desc;
    pages0_ = source->pages_per_side();
    mips_ = source->header().mip_count;
    const u32 capacity = std::max(2u, std::min(desc.max_physical_pages, device.max_texture_array_layers()));
    auto phys = device.create_texture({.width = tvt::kPagePayload, .height = tvt::kPagePayload,
                                       .format = desc.srgb ? rhi::Format::RGBA8_SRGB : rhi::Format::RGBA8_UNORM,
                                       .debug_name = "terrain_vt_physical", .array_size = capacity});
    if (!phys) return std::unexpected(phys.error());
    physical_ = *phys;
    auto ind = device.create_texture({.width = pages0_, .height = pages0_, .mip_levels = mips_,
                                      .format = rhi::Format::RGBA8_UNORM, .debug_name = "terrain_vt_indirection"});
    if (!ind) {
        destroy(device);
        return std::unexpected(ind.error());
    }
    indirection_ = *ind;
    slots_.assign(capacity, Slot{});
    slot_of_.resize(mips_);
    table_.resize(mips_);
    for (u32 m = 0; m < mips_; ++m) {
        slot_of_[m].assign(static_cast<usize>(pages0_ >> m) * (pages0_ >> m), -1);
        table_[m].assign(slot_of_[m].size(), 0u);
    }
    // Root page: resident for good in slot 0 so every page resolves to something.
    const u32 root = mips_ - 1u;
    auto page = source->read_page(root, 0, 0);
    if (!page) {
        destroy(device);
        return std::unexpected(page.error());
    }
    if (auto r = device.upload_texture_slice(physical_, *page, 0, 0); !r) {
        destroy(device);
        return std::unexpected(r.error());
    }
    slots_[0] = {.id = tvt::pack_page_id(root, 0, 0), .last_used = ~0ull};
    slot_of_[root][0] = 0;
    refresh_subtree(root, 0, 0);
    shared_ = std::make_shared<Shared>();
    shared_->source = std::move(source);
    jobs_ = std::make_unique<JobSystem>(1);
    update(device, {});
    stats_ = {.resident = 1};
    return {};
}

void VtStreamer::refresh_subtree(u32 mip, u32 x, u32 y) {
    // Top-down: each absent page copies its parent's (already final) entry.
    for (u32 k = mip + 1u; k-- > 0u;) {
        const u32 span = 1u << (mip - k);
        const u32 pk = pages0_ >> k;
        for (u32 yy = y * span; yy < (y + 1u) * span; ++yy) {
            for (u32 xx = x * span; xx < (x + 1u) * span; ++xx) {
                const i32 s = slot_of_[k][static_cast<usize>(yy) * pk + xx];
                table_[k][static_cast<usize>(yy) * pk + xx] =
                    s >= 0 ? pack_texel(tvt::indirection_texel(static_cast<u32>(s), k))
                           : table_[k + 1u][static_cast<usize>(yy >> 1u) * (pk >> 1u) + (xx >> 1u)];
            }
        }
    }
    dirty_mips_ = std::max(dirty_mips_, mip + 1u);
}

i32 VtStreamer::choose_slot() const noexcept {
    // Free slot first, else the least recently used page not needed this frame (root is pinned).
    i32 best = -1;
    for (usize i = 0; i < slots_.size(); ++i) {
        if (slots_[i].id == tvt::kNoPage) return static_cast<i32>(i);
        if (slots_[i].last_used < frame_ && (best < 0 || slots_[i].last_used < slots_[static_cast<usize>(best)].last_used)) {
            best = static_cast<i32>(i);
        }
    }
    return best;
}

void VtStreamer::upload_loaded(rhi::IRhiDevice& device) {
    usize consumed = 0;
    while (stats_.uploads < desc_.max_uploads_per_frame && consumed < ready_.size()) {
        Loaded& l = ready_[consumed++];
        --inflight_;
        const u32 m = tvt::page_mip(l.id), x = tvt::page_x(l.id), y = tvt::page_y(l.id);
        i32& state = slot_of_[m][page_index(m, x, y)];
        const i32 slot = l.bytes.empty() ? -1 : choose_slot();
        if (slot < 0 || !device.upload_texture_slice(physical_, l.bytes, 0, static_cast<u32>(slot))) {
            state = -1; // read failed or the cache is full of pages in use: requested again later
            continue;
        }
        Slot& s = slots_[static_cast<usize>(slot)];
        if (s.id != tvt::kNoPage) {
            const u32 om = tvt::page_mip(s.id), ox = tvt::page_x(s.id), oy = tvt::page_y(s.id);
            slot_of_[om][page_index(om, ox, oy)] = -1;
            refresh_subtree(om, ox, oy);
            ++stats_.evictions;
        }
        // Used now: a request frame from the past would let the next upload of this very update
        // pick it as the LRU victim again (thrashing).
        s = {.id = l.id, .last_used = frame_};
        state = slot;
        refresh_subtree(m, x, y);
        ++stats_.uploads;
        ++stats_.total_uploads;
    }
    ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(consumed));
}

void VtStreamer::update(rhi::IRhiDevice& device, std::span<const u32> feedback) {
    if (!shared_ && dirty_mips_ == 0u) return;
    const auto t0 = std::chrono::steady_clock::now();
    ++frame_;
    stats_.uploads = 0;
    stats_.requested = static_cast<u32>(feedback.size());
    if (shared_) {
        std::scoped_lock lock(shared_->mutex);
        for (auto& l : shared_->done) ready_.push_back(std::move(l));
        shared_->done.clear();
    }
    // Touch resident pages; collect absent ones, coarse mips first (they fix the most pixels).
    candidates_.clear();
    for (const u32 id : feedback) {
        const u32 m = tvt::page_mip(id), x = tvt::page_x(id), y = tvt::page_y(id);
        if (m >= mips_ || x >= (pages0_ >> m) || y >= (pages0_ >> m)) continue;
        const i32 s = slot_of_[m][page_index(m, x, y)];
        if (s >= 0) {
            slots_[static_cast<usize>(s)].last_used = std::max(slots_[static_cast<usize>(s)].last_used, frame_);
        } else if (s == -1) {
            candidates_.push_back(id);
        }
    }
    std::sort(candidates_.begin(), candidates_.end(), [](u32 a, u32 b) { return a > b; });
    for (const u32 id : candidates_) {
        if (inflight_ >= desc_.max_inflight_loads || !shared_) break;
        const u32 m = tvt::page_mip(id), x = tvt::page_x(id), y = tvt::page_y(id);
        slot_of_[m][page_index(m, x, y)] = -2;
        ++inflight_;
        jobs_->executor().silent_async([shared = shared_, id, m, x, y] {
            auto page = shared->source->read_page(m, x, y);
            std::scoped_lock lock(shared->mutex);
            shared->done.push_back({.id = id, .bytes = page ? std::move(*page) : std::vector<u8>{}});
        });
    }
    upload_loaded(device);
    for (u32 m = 0; m < dirty_mips_; ++m) {
        (void)device.upload_texture(indirection_, std::span<const u8>(reinterpret_cast<const u8*>(table_[m].data()),
                                                                      table_[m].size() * sizeof(u32)),
                                    m);
    }
    dirty_mips_ = 0;
    stats_.resident = static_cast<u32>(std::count_if(slots_.begin(), slots_.end(),
                                                     [](const Slot& s) { return s.id != tvt::kNoPage; }));
    stats_.loading = inflight_;
    stats_.update_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void VtStreamer::destroy(rhi::IRhiDevice& device) {
    if (jobs_) jobs_->executor().wait_for_all();
    jobs_.reset();
    shared_.reset();
    if (physical_.is_valid()) device.destroy_texture(physical_);
    if (indirection_.is_valid()) device.destroy_texture(indirection_);
    physical_ = {};
    indirection_ = {};
    slots_.clear();
    slot_of_.clear();
    table_.clear();
    ready_.clear();
    inflight_ = 0;
    dirty_mips_ = 0;
}

void VtStreamer::apply(render::PbrTerrainData& terrain) const noexcept {
    terrain.vt_indirection = indirection_;
    terrain.vt_physical = physical_;
    terrain.vt_pages = indirection_.is_valid() ? pages0_ : 0u;
    terrain.vt_mip_count = indirection_.is_valid() ? mips_ : 0u;
}

u32 VtStreamer::resolved_mip(u32 mip, u32 x, u32 y) const noexcept {
    if (mip >= table_.size() || x >= (pages0_ >> mip) || y >= (pages0_ >> mip)) return mips_;
    return (table_[mip][page_index(mip, x, y)] >> 16u) & 0xFFu;
}

} // namespace yr::runtime::vt
