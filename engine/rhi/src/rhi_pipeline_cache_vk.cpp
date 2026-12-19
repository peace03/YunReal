#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

#include "rhi_pipeline_cache_vk.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#define YR_GETPID _getpid
#else
#include <unistd.h>
#define YR_GETPID getpid
#endif

namespace yr::rhi::detail {

namespace {

constexpr std::array<u8, 8> kMagic{'Y', 'R', 'P', 'S', 'O', 'C', '0', '1'};
constexpr usize kWrapperBytes = 8 + 8 + 8; // magic, payload size, FNV-1a 64 of the payload
constexpr usize kVulkanHeaderBytes = 16 + VK_UUID_SIZE;
constexpr u64 kMaxBlobBytes = 512ull * 1024ull * 1024ull;

[[nodiscard]] u64 fnv1a64(std::span<const u8> bytes) noexcept {
    u64 h = 1469598103934665603ull;
    for (const u8 b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

void put_u64(std::vector<u8>& out, u64 v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}

[[nodiscard]] u64 get_u64(const u8* p) noexcept {
    u64 v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<u64>(p[i]) << (8 * i);
    }
    return v;
}

[[nodiscard]] u32 get_u32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

struct HookState {
    std::mutex mutex; ///< one hook at a time (devices are created one by one)
    PFN_vkCreatePipelineCache real = nullptr;
    std::span<const u8> initial;
    VkPipelineCache created = VK_NULL_HANDLE;
    bool accepted = false;
};

HookState& hook_state() {
    static HookState s;
    return s;
}

VKAPI_ATTR VkResult VKAPI_CALL hooked_create_pipeline_cache(VkDevice device,
                                                            const VkPipelineCacheCreateInfo* info,
                                                            const VkAllocationCallbacks* alloc,
                                                            VkPipelineCache* out) {
    HookState& s = hook_state();
    VkPipelineCacheCreateInfo ci = *info;
    const bool feed = ci.initialDataSize == 0 && !s.initial.empty();
    if (feed) {
        ci.initialDataSize = s.initial.size();
        ci.pInitialData = s.initial.data();
    }
    VkResult r = s.real(device, &ci, alloc, out);
    if (r != VK_SUCCESS && feed) {
        ci.initialDataSize = 0; // driver refused the data: start empty rather than fail the device
        ci.pInitialData = nullptr;
        r = s.real(device, &ci, alloc, out);
        s.accepted = false;
    } else {
        s.accepted = feed && r == VK_SUCCESS;
    }
    if (r == VK_SUCCESS) {
        s.created = *out;
    }
    return r;
}

} // namespace

std::filesystem::path pipeline_cache_file(const std::filesystem::path& dir, const VkPhysicalDeviceProperties& props) {
    char name[64];
    std::snprintf(name, sizeof(name), "vk_%04x_%04x.yrpc", props.vendorID, props.deviceID);
    return dir / name;
}

std::vector<u8> wrap_pipeline_cache_blob(std::span<const u8> vulkan_blob) {
    std::vector<u8> out;
    out.reserve(kWrapperBytes + vulkan_blob.size());
    out.insert(out.end(), kMagic.begin(), kMagic.end());
    put_u64(out, vulkan_blob.size());
    put_u64(out, fnv1a64(vulkan_blob));
    out.insert(out.end(), vulkan_blob.begin(), vulkan_blob.end());
    return out;
}

std::vector<u8> unwrap_pipeline_cache_blob(std::span<const u8> bytes, const VkPhysicalDeviceProperties& props,
                                           std::string& note) {
    if (bytes.size() < kWrapperBytes + kVulkanHeaderBytes ||
        std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
        note = "not a YunReal pipeline cache file";
        return {};
    }
    const u64 size = get_u64(bytes.data() + 8);
    const std::span<const u8> blob = bytes.subspan(kWrapperBytes);
    if (size != blob.size()) {
        note = "truncated pipeline cache file";
        return {};
    }
    if (get_u64(bytes.data() + 16) != fnv1a64(blob)) {
        note = "pipeline cache checksum mismatch";
        return {};
    }
    const u32 header_size = get_u32(blob.data());
    const u32 header_version = get_u32(blob.data() + 4);
    if (header_size < kVulkanHeaderBytes || header_size > blob.size() ||
        header_version != static_cast<u32>(VK_PIPELINE_CACHE_HEADER_VERSION_ONE)) {
        note = "unknown Vulkan pipeline cache header";
        return {};
    }
    if (get_u32(blob.data() + 8) != props.vendorID || get_u32(blob.data() + 12) != props.deviceID ||
        std::memcmp(blob.data() + 16, props.pipelineCacheUUID, VK_UUID_SIZE) != 0) {
        note = "pipeline cache from another driver or GPU";
        return {};
    }
    return {blob.begin(), blob.end()};
}

std::vector<u8> load_pipeline_cache_file(const std::filesystem::path& file, const VkPhysicalDeviceProperties& props,
                                         std::string& note) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) {
        note = "no pipeline cache file yet";
        return {};
    }
    if (size > kMaxBlobBytes + kWrapperBytes) {
        note = "pipeline cache file too large";
        return {};
    }
    std::ifstream in(file, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!in || !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        note = "pipeline cache file unreadable";
        return {};
    }
    return unwrap_pipeline_cache_blob(bytes, props, note);
}

Result<u64> save_pipeline_cache_file(const std::filesystem::path& file, VkDevice device, VkPipelineCache cache) {
    if (device == VK_NULL_HANDLE || cache == VK_NULL_HANDLE) {
        return make_error(ErrorCode::InvalidArgument, "No pipeline cache to save.");
    }
    usize size = 0;
    if (vkGetPipelineCacheData(device, cache, &size, nullptr) != VK_SUCCESS || size == 0 || size > kMaxBlobBytes) {
        return make_error(ErrorCode::RhiError, "vkGetPipelineCacheData failed.");
    }
    std::vector<u8> blob(size);
    const VkResult r = vkGetPipelineCacheData(device, cache, &size, blob.data());
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        return make_error(ErrorCode::RhiError, "vkGetPipelineCacheData failed.");
    }
    blob.resize(size);
    const std::vector<u8> bytes = wrap_pipeline_cache_blob(blob);

    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto tmp = file;
    tmp += ".tmp" + std::to_string(YR_GETPID());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out || !out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            std::filesystem::remove(tmp, ec);
            return make_error(ErrorCode::IoError, "Cannot write the pipeline cache.", tmp.string());
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return make_error(ErrorCode::IoError, "Cannot replace the pipeline cache.", file.string());
    }
    return static_cast<u64>(blob.size());
}

PipelineCacheCreateHook::PipelineCacheCreateHook(std::span<const u8> initial_data) {
    HookState& s = hook_state();
    s.mutex.lock();
    s.real = VULKAN_HPP_DEFAULT_DISPATCHER.vkCreatePipelineCache;
    s.initial = initial_data;
    s.created = VK_NULL_HANDLE;
    s.accepted = false;
    if (s.real != nullptr) {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCreatePipelineCache = &hooked_create_pipeline_cache;
        installed_ = true;
    }
}

PipelineCacheCreateHook::~PipelineCacheCreateHook() {
    HookState& s = hook_state();
    if (installed_) {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCreatePipelineCache = s.real;
    }
    s.initial = {};
    s.mutex.unlock();
}

VkPipelineCache PipelineCacheCreateHook::created() const noexcept {
    return hook_state().created;
}

bool PipelineCacheCreateHook::initial_data_accepted() const noexcept {
    return hook_state().accepted;
}

} // namespace yr::rhi::detail
