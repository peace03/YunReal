#include "rhi_compute_journal_vk.hpp"

#include "rhi_device_vk.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <system_error>

namespace yr::rhi::detail {

namespace {

constexpr std::array<u8, 8> kMagic{'Y', 'R', 'C', 'J', 'R', 'N', '0', '1'};
constexpr usize kHeaderBytes = 24;
constexpr u64 kMaxFileBytes = 256ull * 1024ull * 1024ull;

[[nodiscard]] u64 fnv1a64(std::span<const u8> bytes, u64 h = 1469598103934665603ull) noexcept {
    for (const u8 b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

void put(std::vector<u8>& out, u64 v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<u8>(v >> (8 * i)));
}

void put_blob(std::vector<u8>& out, std::span<const u8> b) {
    put(out, b.size(), 4);
    out.insert(out.end(), b.begin(), b.end());
}

[[nodiscard]] std::span<const u8> bytes_of(const std::string& s) {
    return {reinterpret_cast<const u8*>(s.data()), s.size()};
}

/// Bounds-checked little-endian reader; `ok` turns false on the first overrun.
struct Reader {
    std::span<const u8> in;
    bool ok = true;
    u64 get(int bytes) {
        if (in.size() < static_cast<usize>(bytes)) ok = false;
        if (!ok) return 0;
        u64 v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<u64>(in[static_cast<usize>(i)]) << (8 * i);
        in = in.subspan(static_cast<usize>(bytes));
        return v;
    }
    std::span<const u8> blob() {
        const usize n = static_cast<usize>(get(4));
        if (in.size() < n) ok = false;
        if (!ok) return {};
        const auto out = in.first(n);
        in = in.subspan(n);
        return out;
    }
};

} // namespace

bool ComputeRecipe::uses_ray_tracing() const noexcept {
    return std::ranges::any_of(bindings, [](const ResourceBindingDesc& b) { return b.kind == BindingKind::AccelStruct; });
}

u64 ComputeRecipe::hash() const noexcept {
    u64 h = fnv1a64(spirv);
    h = fnv1a64(bytes_of(entry_point), h);
    for (const auto& b : bindings) {
        const std::array<u8, 4> v{static_cast<u8>(b.set), static_cast<u8>(b.binding), static_cast<u8>(b.kind),
                                  static_cast<u8>(b.is_texture ? 1 : 0)};
        h = fnv1a64(v, h);
    }
    return h;
}

std::vector<u8> encode_compute_journal(std::span<const ComputeRecipe> recipes) {
    std::vector<u8> payload;
    put(payload, recipes.size(), 4);
    for (const ComputeRecipe& r : recipes) {
        put_blob(payload, bytes_of(r.entry_point));
        put_blob(payload, bytes_of(r.debug_name));
        put(payload, r.bindings.size(), 4);
        for (const auto& b : r.bindings) {
            put(payload, b.set, 4);
            put(payload, b.binding, 4);
            put(payload, b.is_texture ? 1 : 0, 1);
            put(payload, static_cast<u64>(b.kind), 1);
        }
        put_blob(payload, r.spirv);
    }
    std::vector<u8> out(kMagic.begin(), kMagic.end());
    put(out, payload.size(), 8);
    put(out, fnv1a64(payload), 8);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

std::vector<ComputeRecipe> decode_compute_journal(std::span<const u8> bytes) {
    if (bytes.size() < kHeaderBytes || std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) return {};
    Reader head{.in = bytes.subspan(8, 16)};
    const u64 size = head.get(8);
    const u64 checksum = head.get(8);
    const auto payload = bytes.subspan(kHeaderBytes);
    if (size != payload.size() || checksum != fnv1a64(payload)) return {};

    Reader in{.in = payload};
    std::vector<ComputeRecipe> out;
    const u64 count = in.get(4);
    for (u64 i = 0; i < count && in.ok; ++i) {
        ComputeRecipe r;
        const auto entry = in.blob();
        r.entry_point.assign(entry.begin(), entry.end());
        const auto name = in.blob();
        r.debug_name.assign(name.begin(), name.end());
        const u64 bindings = in.get(4);
        for (u64 b = 0; b < bindings && in.ok; ++b) {
            ResourceBindingDesc d;
            d.set = static_cast<u32>(in.get(4));
            d.binding = static_cast<u32>(in.get(4));
            d.is_texture = in.get(1) != 0;
            const u64 kind = in.get(1);
            if (kind > static_cast<u64>(BindingKind::AccelStruct)) in.ok = false;
            d.kind = static_cast<BindingKind>(kind);
            r.bindings.push_back(d);
        }
        const auto spirv = in.blob();
        r.spirv.assign(spirv.begin(), spirv.end());
        if (in.ok && !r.spirv.empty() && r.spirv.size() % 4 == 0) out.push_back(std::move(r));
    }
    return in.ok ? out : std::vector<ComputeRecipe>{};
}

std::vector<ComputeRecipe> load_compute_journal(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > kMaxFileBytes) return {};
    std::ifstream in(file, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!in || !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return {};
    return decode_compute_journal(bytes);
}

void ComputeJournal::record(ComputeRecipe recipe) {
    const u64 h = recipe.hash();
    const std::scoped_lock lock(mutex_);
    if (hashes_.insert(h).second) recipes_.push_back(std::move(recipe));
}

bool ComputeJournal::used(u64 hash) const {
    const std::scoped_lock lock(mutex_);
    return hashes_.contains(hash);
}

Result<void> ComputeJournal::save(const std::filesystem::path& file) const {
    std::vector<ComputeRecipe> all;
    {
        const std::scoped_lock lock(mutex_);
        if (recipes_.empty()) return {};
        all = recipes_;
        for (ComputeRecipe& old : load_compute_journal(file)) {
            if (!hashes_.contains(old.hash())) all.push_back(std::move(old));
        }
    }
    if (all.size() > kMaxRecipes) all.resize(kMaxRecipes);
    const std::vector<u8> bytes = encode_compute_journal(all);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto tmp = file;
    tmp += ".tmp" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out || !out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return make_error(ErrorCode::IoError, "Cannot write the compute pipeline journal.", file.string());
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return make_error(ErrorCode::IoError, "Cannot replace the compute pipeline journal.", file.string());
    }
    return {};
}

} // namespace yr::rhi::detail

namespace yr::rhi {

void RhiDeviceVk::journal_compute_pipeline(const ShaderDesc& shader, const ComputePipelineDesc& desc) {
    if (!desc_.compute_pipeline_journal) return;
    detail::ComputeRecipe r{.entry_point = shader.entry_point, .debug_name = desc.debug_name,
                            .bindings = desc.bindings, .spirv = shader.spirv};
    for (auto& b : r.bindings) b.kind = resolve_binding_kind(b);
    compute_journal_.record(std::move(r));
}

std::filesystem::path RhiDeviceVk::compute_journal_file() const {
    auto file = pipeline_cache_file_;
    return file.empty() ? file : file.replace_extension(".yrcj");
}

Result<ComputePrewarmReport> RhiDeviceVk::prewarm_compute_pipelines(const std::atomic<bool>* cancel) {
    ComputePrewarmReport report;
    const auto file = compute_journal_file();
    if (!desc_.compute_pipeline_journal || file.empty()) return report;
    report.enabled = true;
    const auto t0 = std::chrono::steady_clock::now();
    // NVRHI object creation is free-threaded on Vulkan and VkPipelineCache is internally synchronized;
    // nothing here touches the facade's resource pools (render thread only).
    for (const detail::ComputeRecipe& r : detail::load_compute_journal(file)) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) break;
        ++report.recipes;
        const bool rt = r.uses_ray_tracing();
        if (compute_journal_.used(r.hash()) || (rt && !caps_.ray_query_supported)) {
            ++report.skipped;
            continue;
        }
        nvrhi::ShaderDesc sd;
        sd.shaderType = nvrhi::ShaderType::Compute;
        sd.entryName = r.entry_point;
        sd.debugName = "prewarm_" + r.debug_name;
        const nvrhi::ShaderHandle shader = nvrhi_device_->createShader(sd, r.spirv.data(), r.spirv.size());
        auto layouts = build_binding_layouts(nvrhi_device_.Get(), r.bindings, /*allow_volatile_cbs=*/false);
        nvrhi::ComputePipelineHandle pipeline;
        if (shader && layouts) {
            nvrhi::ComputePipelineDesc pd;
            pd.setComputeShader(shader);
            for (const auto& info : *layouts) pd.addBindingLayout(info.layout);
            pipeline = nvrhi_device_->createComputePipeline(pd);
        }
        // Dropped at once: the compiled code stays in the VkPipelineCache for the real creation.
        if (!pipeline) {
            ++report.failed;
        } else {
            ++report.created;
            report.ray_tracing += rt ? 1u : 0u;
        }
    }
    report.ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return report;
}

void RhiDeviceVk::save_compute_journal() {
    const auto file = compute_journal_file();
    if (!desc_.compute_pipeline_journal || file.empty()) return;
    if (auto r = compute_journal_.save(file); !r) log_warn(describe(r.error()));
}

} // namespace yr::rhi
