#pragma once
// Item 236: replayable list of the compute pipelines (ray query ones included) this adapter used.
// The Vulkan pipeline cache is thrown away by a driver update and says nothing about *which*
// pipelines a level needs; prewarm_frames() finds graphics pipelines by rendering, but compute / RT
// systems build theirs on first use. The journal keeps SPIR-V + binding layout, so a worker thread can
// create them into the VkPipelineCache while a level loads. Off unless
// RhiDeviceDesc::compute_pipeline_journal is set.

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace yr::rhi::detail {

struct ComputeRecipe {
    std::string entry_point;
    std::string debug_name;
    std::vector<ResourceBindingDesc> bindings;
    std::vector<u8> spirv;

    [[nodiscard]] bool uses_ray_tracing() const noexcept;
    [[nodiscard]] u64 hash() const noexcept; ///< everything that selects the pipeline (not debug_name)
};

/// `<magic><payload size><FNV-1a 64><payload>`; decode returns {} for a damaged file.
[[nodiscard]] std::vector<u8> encode_compute_journal(std::span<const ComputeRecipe> recipes);
[[nodiscard]] std::vector<ComputeRecipe> decode_compute_journal(std::span<const u8> bytes);
[[nodiscard]] std::vector<ComputeRecipe> load_compute_journal(const std::filesystem::path& file);

/// Recipes used by this session. Thread-safe.
class ComputeJournal {
public:
    void record(ComputeRecipe recipe);
    [[nodiscard]] bool used(u64 hash) const;
    /// This session's recipes first, then older ones from `file`, at most kMaxRecipes.
    [[nodiscard]] Result<void> save(const std::filesystem::path& file) const;

    static constexpr usize kMaxRecipes = 512; ///< shader edits leave dead recipes behind: oldest go first

private:
    mutable std::mutex mutex_;
    std::vector<ComputeRecipe> recipes_;
    std::unordered_set<u64> hashes_;
};

} // namespace yr::rhi::detail
