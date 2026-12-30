#pragma once

#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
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
    R16_FLOAT,
    R32_FLOAT,
    R11G11B10_FLOAT,
    R32_UINT, ///< storage-image atomics (InterlockedMin); not filterable
    BC1_UNORM, ///< 4x4 blocks of 8 bytes (rgb); upload payloads are block rows, no readback
    BC3_SRGB,  ///< 4x4 blocks of 16 bytes (sRGB rgb + linear alpha)
    BC5_UNORM, ///< 4x4 blocks of 16 bytes (two channels: normal XY)
    BC7_UNORM, ///< 4x4 blocks of 16 bytes (rgba)
    BC7_SRGB,  ///< 4x4 blocks of 16 bytes (sRGB rgb + linear alpha)
    R8_UNORM,
    RG8_UNORM,
    D16_UNORM, ///< depth target, sampled as a float; half the memory of D32 for shadow atlases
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

enum class FilterMode {
    Nearest = 0,
    Linear,
};

enum class AddressMode {
    Repeat = 0,
    ClampToEdge,
    ClampToBorder,
};

enum class CompareOp {
    Never = 0,
    Less,
    LessOrEqual,
    Greater,
    GreaterOrEqual,
    Always,
};

enum class BindingKind {
    ConstantBuffer = 0,
    TextureSrv,
    TextureUav,
    Sampler,
    StorageBufferSrv,
    StorageBufferUav,
    AccelStruct,
};

struct BufferTag {};
struct TextureTag {};
struct ShaderTag {};
struct PipelineTag {};
struct SamplerTag {};
struct ComputePipelineTag {};
struct MeshletPipelineTag {};
struct AccelStructTag {};

using BufferHandle = Handle<BufferTag>;
using TextureHandle = Handle<TextureTag>;
using ShaderHandle = Handle<ShaderTag>;
using PipelineHandle = Handle<PipelineTag>;
using SamplerHandle = Handle<SamplerTag>;
using ComputePipelineHandle = Handle<ComputePipelineTag>;
using MeshletPipelineHandle = Handle<MeshletPipelineTag>;
using AccelStructHandle = Handle<AccelStructTag>;

struct TextureDesc {
    u32 width = 1;
    u32 height = 1;
    u32 depth = 1;
    u32 mip_levels = 1;
    Format format = Format::RGBA8_UNORM;
    bool render_target = false;
    bool uav = false;
    std::string debug_name;
    u32 array_size = 1;
    bool is_cubemap = false;
};

struct SamplerDesc {
    FilterMode min_filter = FilterMode::Linear;
    FilterMode mag_filter = FilterMode::Linear;
    FilterMode mip_filter = FilterMode::Linear;
    AddressMode address_u = AddressMode::ClampToEdge;
    AddressMode address_v = AddressMode::ClampToEdge;
    AddressMode address_w = AddressMode::ClampToEdge;
    f32 max_anisotropy = 1.0f;
    bool comparison_enable = false;
    CompareOp compare_op = CompareOp::LessOrEqual;
    std::string debug_name;
};

struct TextureSubresource {
    u32 base_mip = 0;
    u32 mip_levels = 1;
    u32 base_array_slice = 0;
    u32 array_slices = 1;
    bool all_subresources = false;
};

struct BufferDesc {
    u64 size_bytes = 0;
    bool vertex_buffer = false;
    bool index_buffer = false;
    bool uniform_buffer = false;
    bool storage_buffer = false;
    bool cpu_readable = false;
    bool indirect_buffer = false;          ///< Usable as draw/dispatch indirect argument buffer.
    bool accel_struct_build_input = false; ///< Usable as BLAS vertex/index build input (ignored without ray query).
    std::string debug_name;
};

struct GpuPassTiming {
    std::string pass_name;
    f64 gpu_time_ms = 0.0;
    u64 draw_calls = 0;
    u64 triangles = 0;
};

/// Live-object and memory snapshot for leak hunting (Phase B1 soak). Counts are RHI handles still
/// alive; VRAM numbers come from VK_EXT_memory_budget (0 when unsupported).
struct RhiResourceStats {
    u32 textures = 0;
    u32 buffers = 0;
    u32 pipelines = 0; ///< graphics + compute + meshlet
    u32 accel_structs = 0;
    u32 cached_binding_sets = 0;
    u64 vram_usage_bytes = 0;  ///< this process, device-local heaps
    u64 vram_budget_bytes = 0; ///< what the OS lets this process use, device-local heaps
    /// Phase B2 stutter QA: cumulative pipeline creations (graphics + compute + meshlet) and the
    /// wall time spent inside them (driver compile, or a pipeline-cache hit when warm).
    u64 pipelines_created = 0;
    f64 pipeline_create_ms = 0.0;
    f64 pipeline_create_max_ms = 0.0;
    bool pipeline_cache_enabled = false; ///< RhiDeviceDesc::pipeline_cache_dir set and the cache hooked
    u64 pipeline_cache_loaded_bytes = 0; ///< Vulkan blob fed at device creation (0 = cold start)
    u64 pipeline_cache_saved_bytes = 0;  ///< last save_pipeline_cache() size
};

/// Phase B2: cheap per-frame view of the pipeline-creation counters in RhiResourceStats.
struct PipelineCreateCounters {
    u64 created = 0;
    f64 total_ms = 0.0;
};

struct DeviceCapabilities {
    std::string adapter_name;
    BackendKind backend = BackendKind::Vulkan;
    u64 dedicated_vram_bytes = 0;
    bool bindless_supported = false;
    bool mesh_shaders_supported = false;
    bool ray_query_supported = false;
    /// Per-render-target blend state / color write masks (Vulkan independentBlend).
    bool independent_blend_supported = false;
    /// BC1 / BC3 / BC5 / BC7 textures (Vulkan textureCompressionBC); create_texture rejects them when false.
    bool bc_compression_supported = false;
    /// Phase G4-a: VK_NV_memory_decompression with GDeflate 1.0 support.
    bool memory_decompression_gdeflate_supported = false;
    /// Phase G4-a: VK_EXT_memory_decompression reported by the physical device (informational).
    bool memory_decompression_ext_available = false;
    u64 max_decompression_indirect_count = 0;
    u32 vendor_id = 0;           ///< PCI vendor (0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel)
    bool integrated_gpu = false; ///< shares system memory: dedicated_vram_bytes is not dedicated
    /// Phase G4-c: the driver exposes ray query but runs it on shader cores (no RT units), so it was
    /// left off (RhiDeviceDesc::allow_emulated_ray_query keeps it).
    bool ray_query_emulated = false;
};

/// Phase G4-c: true for the adapters whose driver exposes the ray tracing extensions without RT
/// hardware (NVIDIA Pascal / Volta / Turing GTX, TITAN X / V, Quadro P / GV).
[[nodiscard]] bool is_emulated_ray_tracing(u32 vendor_id, std::string_view adapter_name) noexcept;

struct ShaderDesc {
    ShaderStage stage = ShaderStage::Vertex;
    std::vector<u8> spirv;
    std::string entry_point = "main";
    std::string debug_name;
    /// Compiles the orthographic-camera variant (IRhiCommandList::set_orthographic) when it is first
    /// bound; an empty result means the shader has none. Unset: always the normal module.
    std::function<Result<std::vector<u8>>()> orthographic;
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
    BindingKind kind = BindingKind::ConstantBuffer;
    /// The shader declares a non-array 2D texture: one bound slice of an array texture gets a 2D view.
    bool slice_as_2d = false;
};

/// Colour blend equation used when GraphicsPipelineDesc::blend_enable is set.
enum class BlendEquation : u8 {
    Alpha = 0,     ///< rgb: src * srcA + dst * (1 - srcA); alpha: src + dst * (1 - srcA) (default, unchanged behaviour)
    Additive,      ///< rgb: src * srcA + dst; alpha: dst kept
    Premultiplied, ///< rgb: src + dst * (1 - srcA); alpha: src + dst * (1 - srcA). srcA = 0 adds rgb (glow).
    Add,           ///< src + dst, every channel
    Min,           ///< min(src, dst) rgb; alpha src + dst
    Max,           ///< max(src, dst) rgb; alpha src + dst
    AlphaFade,     ///< rgb: src * srcA + dst * (1 - srcA); alpha: dst * (1 - srcA)
    Modulate2x,    ///< 2 * src * dst, every channel (0.5 keeps the target)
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
    bool blend_enable = false;
    CompareOp depth_compare = CompareOp::LessOrEqual;
    i32 depth_bias = 0;
    f32 slope_scaled_depth_bias = 0.0f;
    /// Per color target write mask (bit0 R, bit1 G, bit2 B, bit3 A); targets without an entry
    /// write all four channels. Lets a pass update one G-Buffer channel and keep the others.
    std::vector<u8> color_write_masks;
    /// Culls front faces (cull_back is then ignored): closed volumes drawn by their far faces,
    /// which stay visible while the camera is inside them.
    bool cull_front = false;
    /// Blend equation for every colour target when blend_enable is set (ignored otherwise).
    BlendEquation blend_equation = BlendEquation::Alpha;
};

/// GraphicsPipelineDesc::color_write_masks bits.
inline constexpr u8 kColorWriteR = 1u;
inline constexpr u8 kColorWriteG = 2u;
inline constexpr u8 kColorWriteB = 4u;
inline constexpr u8 kColorWriteA = 8u;
inline constexpr u8 kColorWriteAll = 15u;

struct ComputePipelineDesc {
    ShaderHandle compute_shader;
    std::vector<ResourceBindingDesc> bindings;
    std::string debug_name;
};

enum class CullMode {
    None = 0,
    Back,
    Front,
};

enum class BlendMode {
    Opaque = 0,
    AlphaBlend,
};

/// Task (optional) + mesh + fragment pipeline, requires DeviceCapabilities::mesh_shaders_supported.
struct MeshletPipelineDesc {
    ShaderHandle task_shader; ///< Optional.
    ShaderHandle mesh_shader;
    ShaderHandle fragment_shader;
    std::vector<ResourceBindingDesc> binding_layouts;
    std::vector<Format> color_formats{Format::RGBA8_UNORM};
    Format depth_format = Format::Unknown;
    bool depth_test = true;
    bool depth_write = true;
    CompareOp depth_compare = CompareOp::LessOrEqual;
    CullMode cull_mode = CullMode::Back;
    BlendMode blend_mode = BlendMode::Opaque;
    std::string debug_name;
};

/// One triangle geometry of a bottom-level acceleration structure.
/// Vertex/index buffers must be created with BufferDesc::accel_struct_build_input.
struct BlasGeometryDesc {
    BufferHandle vertex_buffer;
    Format vertex_format = Format::RGB32_FLOAT;
    u32 vertex_stride_bytes = 12;
    u32 vertex_count = 0;
    u64 vertex_offset_bytes = 0;
    BufferHandle index_buffer; ///< Optional; non-indexed when invalid.
    bool index_32bit = true;
    u32 index_count = 0;
    u64 index_offset_bytes = 0;
    bool opaque = true;
};

struct BlasDesc {
    std::vector<BlasGeometryDesc> geometries;
    bool prefer_fast_trace = true;
    /// Item 202: built with ALLOW_UPDATE so update_bottom_level_as can refit deformed vertices.
    bool allow_update = false;
    std::string debug_name;
};

struct TlasInstanceDesc {
    AccelStructHandle blas;
    /// Row-major 3x4 object-to-world transform (identity by default).
    std::array<f32, 12> transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    u32 instance_id = 0;
    u32 mask = 0xFF;
    bool force_opaque = true;
};

struct TlasDesc {
    u32 max_instances = 1;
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
    u32 color_mip_level = 0;
    u32 color_array_slice = 0;
    u32 depth_mip_level = 0;
    u32 depth_array_slice = 0;
};

struct DrawIndexedDesc {
    u32 index_count = 0;
    u32 instance_count = 1;
    u32 first_index = 0;
    i32 vertex_offset = 0;
    u32 first_instance = 0;
};

struct DrawDesc {
    u32 vertex_count = 0;
    u32 instance_count = 1;
    u32 first_vertex = 0;
    u32 first_instance = 0;
};

/// Item 214 (Phase E4): native Vulkan objects for a third-party renderer (Effekseer spike). Plain
/// integers so this header needs no Vulkan include: VkInstance / VkPhysicalDevice / VkDevice /
/// VkQueue handles. All zero = not a Vulkan device (or the backend does not expose them).
struct NativeVulkanDevice {
    u64 instance = 0;
    u64 physical_device = 0;
    u64 device = 0;
    u64 graphics_queue = 0;
    u32 graphics_queue_family = 0;
    u32 api_version = 0;
    [[nodiscard]] bool valid() const noexcept { return device != 0; }
};

/// State a texture is put in before a native callback runs (and stays in afterwards).
enum class NativeTextureUse : u32 {
    RenderTarget = 0, ///< COLOR_ATTACHMENT_OPTIMAL
    DepthRead,        ///< DEPTH_STENCIL_READ_ONLY_OPTIMAL (depth test without writes)
    ShaderResource,   ///< SHADER_READ_ONLY_OPTIMAL
};

struct NativeTextureAccess {
    TextureHandle texture{};
    NativeTextureUse use = NativeTextureUse::RenderTarget;
};

/// Phase G4-a: one GDeflate 1.0 tile region for VK_NV_memory_decompression.
struct MemoryDecompressRegion {
    BufferHandle src_buffer{};
    u64 src_offset_bytes = 0;
    u64 compressed_size_bytes = 0;
    BufferHandle dst_buffer{};
    u64 dst_offset_bytes = 0;
    u64 decompressed_size_bytes = 0;
};

/// Native view of one NativeTextureAccess: VkImage, a VkImageView of mip 0 / slice 0 (owned by the
/// RHI, valid while the texture lives), VkFormat, VkImageLayout it is in during the callback.
struct NativeTextureInfo {
    u64 image = 0;
    u64 view = 0;
    u32 format = 0;
    u32 layout = 0;
    u32 width = 0;
    u32 height = 0;
};

struct NativeCommandContext {
    u64 command_buffer = 0; ///< VkCommandBuffer in the recording state, outside any render pass
    std::span<const NativeTextureInfo> textures; ///< same order as the accesses
};

/// Records raw Vulkan commands. Must leave no render pass open; the RHI forgets its cached
/// pipeline / binding state afterwards.
using NativeCommandCallback = std::function<void(const NativeCommandContext&)>;

} // namespace yr::rhi
