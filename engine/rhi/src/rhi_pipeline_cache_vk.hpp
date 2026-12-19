#pragma once
// Phase B2: persistent VkPipelineCache for the NVRHI device.
//
// NVRHI creates its VkPipelineCache empty and never exposes it. The RHI owns the vulkan-hpp
// default dispatcher, so around nvrhi::vulkan::createDevice a hook on vkCreatePipelineCache feeds
// the cache saved by the previous run and remembers the handle; save_pipeline_cache_file() later
// writes vkGetPipelineCacheData back to disk. The file wraps the Vulkan blob with a magic, size
// and FNV-1a hash, and the Vulkan header (vendor, device, pipelineCacheUUID) must match this
// device, so a corrupt, truncated or foreign file is ignored instead of reaching the driver.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <vulkan/vulkan.h>

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace yr::rhi::detail {

/// `<dir>/vk_<vendor>_<device>.yrpc`: one file per adapter so two GPUs do not thrash one cache.
[[nodiscard]] std::filesystem::path pipeline_cache_file(const std::filesystem::path& dir,
                                                        const VkPhysicalDeviceProperties& props);

/// Wraps a vkGetPipelineCacheData blob in the on-disk format (exposed for tests).
[[nodiscard]] std::vector<u8> wrap_pipeline_cache_blob(std::span<const u8> vulkan_blob);
/// Returns the Vulkan blob when the wrapper and the Vulkan header match `props`, else empty and a
/// reason in `note`.
[[nodiscard]] std::vector<u8> unwrap_pipeline_cache_blob(std::span<const u8> file_bytes,
                                                         const VkPhysicalDeviceProperties& props,
                                                         std::string& note);

/// Reads and validates the file; empty (with `note`) when missing or rejected.
[[nodiscard]] std::vector<u8> load_pipeline_cache_file(const std::filesystem::path& file,
                                                       const VkPhysicalDeviceProperties& props,
                                                       std::string& note);
/// Writes the cache atomically (temp file + rename). Returns the Vulkan blob size.
[[nodiscard]] Result<u64> save_pipeline_cache_file(const std::filesystem::path& file,
                                                   VkDevice device,
                                                   VkPipelineCache cache);

/// Scope guard: while alive, vkCreatePipelineCache through the default dispatcher gets
/// `initial_data` (when the call has none) and the created handle is recorded. One at a time.
class PipelineCacheCreateHook {
public:
    explicit PipelineCacheCreateHook(std::span<const u8> initial_data);
    ~PipelineCacheCreateHook();
    PipelineCacheCreateHook(const PipelineCacheCreateHook&) = delete;
    PipelineCacheCreateHook& operator=(const PipelineCacheCreateHook&) = delete;

    [[nodiscard]] VkPipelineCache created() const noexcept;
    /// False when the driver rejected the initial data (the cache was then created empty).
    [[nodiscard]] bool initial_data_accepted() const noexcept;

private:
    bool installed_ = false;
};

} // namespace yr::rhi::detail
