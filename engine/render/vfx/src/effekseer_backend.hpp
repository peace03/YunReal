#pragma once

// Item 214 (Phase E4): Effekseer backend state (only with YR_HAS_EFFEKSEER).

#include "yunreal/render/effekseer_effects.hpp"

#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::render::effekseer_detail {

/// Effekseer CPU heap accounting (effekseer_heap.cpp): installs its allocator hooks once.
void install_heap_hooks();
[[nodiscard]] u64 heap_bytes() noexcept;
[[nodiscard]] u64 heap_peak_bytes() noexcept;

struct Native; ///< Effekseer / Vulkan objects (effekseer_backend.cpp)

class Backend {
public:
    Backend();
    ~Backend();
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const EffekseerEffectsDesc& desc);
    [[nodiscard]] Result<u32> load(const std::string& path); ///< effect slot
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 std::span<const EffekseerInstance> instances, f32 dt);
    /// Plays every loaded effect into a small offscreen target once (pipelines created now).
    [[nodiscard]] Result<u32> prewarm(rhi::IRhiDevice& device);
    void release_effects();
    [[nodiscard]] EffekseerStats stats() const noexcept;
    [[nodiscard]] bool ready() const noexcept { return native_ != nullptr; }
    void destroy(rhi::IRhiDevice& device);

private:
    void draw(u64 command_buffer, std::span<const rhi::NativeTextureInfo> textures, const PbrCameraData& camera);

    EffekseerEffectsDesc desc_;
    std::unique_ptr<Native> native_;
    std::map<std::string, u32> effect_index_;
    std::map<u64, i32> playing_; ///< instance id -> Effekseer handle
    std::map<u64, u32> playing_effect_; ///< instance id -> effect slot
    EffekseerStats stats_;
};

} // namespace yr::render::effekseer_detail
