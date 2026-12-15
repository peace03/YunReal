#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <glaze/core/common.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render {

enum class RdgResourceKind {
    Texture2D = 0,
    Texture3D,
    Buffer,
    Texture2DArray,
    TextureCube,
};

enum class RdgPassType {
    Graphics = 0,
    Compute,
    Raytrace,
    Transfer,
};

struct RdgResourceDesc {
    std::string name;
    RdgResourceKind kind = RdgResourceKind::Texture2D;
    std::string format = "RGBA16_FLOAT";
    f32 scale = 1.0f;
    bool transient = true;
    std::optional<std::string> aov;
    std::optional<u32> fixed_width;
    std::optional<u32> fixed_height;
    std::optional<u32> depth;
    std::optional<u32> mip_levels;
    std::optional<u32> array_size;
    std::optional<bool> uav;
    std::optional<bool> render_target;
};

struct RdgPassDesc {
    std::string name;
    RdgPassType type = RdgPassType::Graphics;
    std::optional<std::string> shader;
    bool enabled = true;
    std::vector<std::string> reads;
    std::vector<std::string> writes;
};

struct RdgDocument {
    std::optional<std::string> schema;
    std::string version = "1.0";
    std::optional<std::string> name;
    std::vector<RdgResourceDesc> resources;
    std::vector<RdgPassDesc> passes;
};

class RenderGraph;

struct RdgExecutionContext {
    rhi::IRhiDevice* device = nullptr;
    const RenderGraph* graph = nullptr;
    u32 width = 0;
    u32 height = 0;

    [[nodiscard]] rhi::TextureHandle texture(std::string_view name) const noexcept;
};

struct RdgCompiledStats {
    u32 total_passes = 0;
    u32 active_passes = 0;
    u32 culled_passes = 0;
    u32 total_resources = 0;
    u32 allocated_textures = 0;
    u32 aliased_reuses = 0;
    /// Textures reused from earlier compiles instead of created (cross-frame pool).
    u32 pooled_reuses = 0;
    std::vector<std::string> execution_order;
};

using RdgPassCallback =
    std::function<Result<void>(rhi::IRhiCommandList&, const RdgExecutionContext&)>;

/// Declarative render graph supporting JSON definitions, topological sort, dead-pass culling, and transient aliasing.
class RenderGraph {
public:
    RenderGraph();
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;
    RenderGraph(RenderGraph&&) noexcept;
    RenderGraph& operator=(RenderGraph&&) noexcept;

    void clear();

    [[nodiscard]] Result<void> load_from_json(std::string_view json_text);
    [[nodiscard]] Result<void> load_from_file(const std::filesystem::path& path);

    [[nodiscard]] Result<void> add_resource(const RdgResourceDesc& desc);
    [[nodiscard]] Result<void> add_pass(const RdgPassDesc& desc, RdgPassCallback callback = {});
    /// add_pass, but declared right before pass `anchor`; NotFound (nothing added) when absent.
    /// Writers of one resource run in declaration order, so this places a pass mid-chain,
    /// e.g. an hdr_lit writer before "taa" in a JSON-loaded graph.
    [[nodiscard]] Result<void> add_pass_before(std::string_view anchor,
                                               const RdgPassDesc& desc,
                                               RdgPassCallback callback = {});
    [[nodiscard]] Result<void> set_pass_callback(std::string_view pass_name,
                                                 RdgPassCallback callback);
    /// Overrides the fixed extent of a declared texture resource (e.g. a scene's shadow map size
    /// over the JSON default); NotFound when absent, InvalidArgument for a zero extent.
    [[nodiscard]] Result<void> set_resource_extent(std::string_view name, u32 width, u32 height);
    [[nodiscard]] Result<void> import_external_texture(std::string_view name,
                                                       rhi::TextureHandle texture);
    [[nodiscard]] Result<void> mark_output(std::string_view resource_name);

    [[nodiscard]] Result<void> compile(rhi::IRhiDevice& device, u32 width, u32 height);
    [[nodiscard]] Result<void> execute(rhi::IRhiDevice& device,
                                       rhi::IRhiCommandList& cmd_list) const;

    [[nodiscard]] rhi::TextureHandle get_texture(std::string_view resource_name) const noexcept;
    [[nodiscard]] const RdgCompiledStats& last_stats() const noexcept;
    void release_gpu_resources(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render

template <>
struct glz::meta<yr::render::RdgResourceKind> {
    using enum yr::render::RdgResourceKind;
    static constexpr auto keys = std::array<std::string_view, 5>{
        "texture_2d",
        "texture_3d",
        "buffer",
        "texture_2d_array",
        "texture_cube",
    };
    static constexpr auto value = std::array{
        Texture2D,
        Texture3D,
        Buffer,
        Texture2DArray,
        TextureCube,
    };
};

template <>
struct glz::meta<yr::render::RdgPassType> {
    using enum yr::render::RdgPassType;
    static constexpr auto keys = std::array<std::string_view, 4>{
        "graphics",
        "compute",
        "raytrace",
        "transfer",
    };
    static constexpr auto value = std::array{
        Graphics,
        Compute,
        Raytrace,
        Transfer,
    };
};

template <>
struct glz::meta<yr::render::RdgDocument> {
    using T = yr::render::RdgDocument;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "version", &T::version,
        "name", &T::name,
        "resources", &T::resources,
        "passes", &T::passes);
};
