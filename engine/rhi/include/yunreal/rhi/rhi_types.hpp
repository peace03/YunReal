#pragma once

#include "yunreal/core/handle.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::rhi {

enum class BackendKind {
    Vulkan = 0,
    Dx12,
};

enum class Format {
    Unknown = 0,
    RGBA8_UNORM,
    RGBA8_SRGB,
    BGRA8_UNORM,
    BGRA8_SRGB,
    RG32_FLOAT,
    RGB32_FLOAT,
    RGBA16_FLOAT,
    RGBA32_FLOAT,
    RG16_FLOAT,
    D32_FLOAT,
    D24_UNORM_S8_UINT,
};

enum class ShaderStage : u32 {
    Vertex = 1u << 0,
    Fragment = 1u << 1,
    Compute = 1u << 2,
    Task = 1u << 3,
    Mesh = 1u << 4,
    RayGen = 1u << 5,
    AnyHit = 1u << 6,
    ClosestHit = 1u << 7,
    Miss = 1u << 8,
};

enum class AovKind {
    Lit = 0,
    HdrLit,
    Albedo,
    Normal,
    RoughnessMetallic,
    Depth,
    Wireframe,
    MeshletId,
    Overdraw,
    GiIrradiance,
    PhysicsColliders,
};

struct BufferTag {};
struct TextureTag {};
struct ShaderTag {};
struct PipelineTag {};

using BufferHandle = Handle<BufferTag>;
using TextureHandle = Handle<TextureTag>;
using ShaderHandle = Handle<ShaderTag>;
using PipelineHandle = Handle<PipelineTag>;

struct TextureDesc {
    u32 width = 1;
    u32 height = 1;
    u32 depth = 1;
    u32 mip_levels = 1;
    Format format = Format::RGBA8_UNORM;
    bool render_target = false;
    bool uav = false;
    std::string debug_name;
};

struct BufferDesc {
    u64 size_bytes = 0;
    bool vertex_buffer = false;
    bool index_buffer = false;
    bool uniform_buffer = false;
    bool storage_buffer = false;
    bool cpu_readable = false;
    std::string debug_name;
};

struct GpuPassTiming {
    std::string pass_name;
    f64 gpu_time_ms = 0.0;
    u64 draw_calls = 0;
    u64 triangles = 0;
};

struct DeviceCapabilities {
    std::string adapter_name;
    BackendKind backend = BackendKind::Vulkan;
    u64 dedicated_vram_bytes = 0;
    bool bindless_supported = false;
    bool mesh_shaders_supported = false;
    bool ray_query_supported = false;
};

struct ShaderDesc {
    ShaderStage stage = ShaderStage::Vertex;
    std::vector<u8> spirv;
    std::string entry_point = "main";
    std::string debug_name;
};

struct VertexAttribute {
    std::string semantic_name;
    Format format = Format::Unknown;
    u32 offset_bytes = 0;
    u32 buffer_slot = 0;
};

struct ResourceBindingDesc {
    u32 set = 0;
    u32 binding = 0;
    bool is_texture = false;
};

struct GraphicsPipelineDesc {
    ShaderHandle vertex_shader;
    ShaderHandle fragment_shader;
    std::vector<VertexAttribute> vertex_attributes;
    std::vector<ResourceBindingDesc> bindings;
    u32 vertex_stride_bytes = 0;
    std::vector<Format> color_formats{Format::RGBA8_UNORM};
    Format depth_format = Format::Unknown;
    bool wireframe = false;
    bool depth_test = true;
    bool depth_write = true;
    bool cull_back = true;
    std::string debug_name;
};

struct ClearColor {
    std::array<f32, 4> rgba{0.0f, 0.0f, 0.0f, 1.0f};
    bool should_clear = true;
};

struct RenderPassDesc {
    std::vector<TextureHandle> color_targets;
    std::vector<ClearColor> clear_colors;
    TextureHandle depth_target{};
    bool clear_depth = true;
    f32 depth_clear_value = 1.0f;
    u32 width = 0;
    u32 height = 0;
    std::string debug_name;
};

struct DrawIndexedDesc {
    u32 index_count = 0;
    u32 instance_count = 1;
    u32 first_index = 0;
    i32 vertex_offset = 0;
    u32 first_instance = 0;
};

} // namespace yr::rhi
