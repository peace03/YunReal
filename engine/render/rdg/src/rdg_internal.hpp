#pragma once

#include "yunreal/render/render_graph.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::render {

struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }

    [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

using TransparentStringEqual = std::equal_to<>;

template <typename V>
using StringMap = std::unordered_map<std::string, V, TransparentStringHash, TransparentStringEqual>;

using StringSet = std::unordered_set<std::string, TransparentStringHash, TransparentStringEqual>;

struct RdgResourceEntry {
    RdgResourceDesc desc;
    bool is_external = false;
    rhi::TextureHandle external_handle{};
    bool explicit_output = false;
};

struct RdgPassEntry {
    RdgPassDesc desc;
    RdgPassCallback callback;
};

struct RdgTextureKey {
    RdgResourceKind kind = RdgResourceKind::Texture2D;
    rhi::Format format = rhi::Format::Unknown;
    u32 width = 1;
    u32 height = 1;
    u32 depth = 1;
    u32 mip_levels = 1;
    u32 array_size = 1;
    bool uav = false;
    bool render_target = false;

    [[nodiscard]] bool operator==(const RdgTextureKey&) const noexcept = default;
};

namespace detail {

struct OwnedTexture {
    rhi::TextureHandle handle{};
    RdgTextureKey key;
    u32 idle_compiles = 0; // pool only: compiles since it was last used
};

struct RdgState {
    std::vector<RdgResourceEntry> resources;
    StringMap<u32> resource_indices;

    std::vector<RdgPassEntry> passes;
    StringMap<u32> pass_indices;

    // Compiled execution state
    bool compiled = false;
    u32 compiled_width = 0;
    u32 compiled_height = 0;
    std::vector<u32> active_pass_indices;
    StringMap<rhi::TextureHandle> compiled_textures;
    std::vector<OwnedTexture> owned_gpu_textures;
    /// Physical textures from earlier compiles, free for reuse by an identical key (a
    /// cross-frame render-target pool, as in UE's FRenderTargetPool / Frostbite's transient
    /// resource system). Avoids destroying and re-creating every texture each frame.
    std::vector<OwnedTexture> texture_pool;
    u32 pool_width = 0; // base extent the owned/pooled textures were sized for
    u32 pool_height = 0; // (clear()/load reset compiled_*; these survive them)
    RdgCompiledStats stats;
};

struct ResolvedPassAccess {
    std::vector<u32> reads;
    std::vector<u32> writes;
};

struct AllocationStats {
    u32 allocated_textures = 0;
    u32 aliased_reuses = 0;
    u32 pooled_reuses = 0;
};

[[nodiscard]] rhi::Format parse_rhi_format(std::string_view format_name) noexcept;
[[nodiscard]] bool is_depth_format(rhi::Format format) noexcept;
[[nodiscard]] bool is_srgb_format(rhi::Format format) noexcept;
[[nodiscard]] bool has_aov(const RdgResourceDesc& desc) noexcept;

[[nodiscard]] Result<void> validate_resource_desc(const RdgResourceDesc& desc,
                                                  ErrorCode error_code);
[[nodiscard]] Result<void> validate_pass_desc(const RdgPassDesc& desc, ErrorCode error_code);

[[nodiscard]] Result<RdgDocument> parse_and_validate_document(std::string_view json_text);

[[nodiscard]] Result<AllocationStats> allocate_and_alias_textures(
    RdgState& impl,
    rhi::IRhiDevice& device,
    u32 width,
    u32 height,
    const std::vector<u32>& active_order,
    const std::vector<ResolvedPassAccess>& pass_access,
    StringMap<rhi::TextureHandle>& out_compiled_textures,
    std::vector<OwnedTexture>& out_owned_textures);

[[nodiscard]] Result<void> compile_graph(RdgState& impl,
                                         rhi::IRhiDevice& device,
                                         u32 width,
                                         u32 height);

void release_owned_textures(RdgState& impl, rhi::IRhiDevice& device) noexcept;

} // namespace detail

struct RenderGraph::Impl : detail::RdgState {};

} // namespace yr::render
