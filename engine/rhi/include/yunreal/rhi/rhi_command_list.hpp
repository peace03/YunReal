#pragma once

#include "yunreal/rhi/rhi_types.hpp"

#include <span>
#include <string_view>

namespace yr::rhi {

/// Command recording interface mapped to NVRHI command lists.
class IRhiCommandList {
public:
    virtual ~IRhiCommandList() = default;

    virtual void begin() = 0;
    virtual void begin_render_pass(const RenderPassDesc& desc) = 0;
    virtual void set_pipeline(PipelineHandle pipeline) = 0;
    /// While on, set_pipeline binds a line-fill twin of every graphics pipeline (made on first use),
    /// so any existing pass can be recorded once more as a wireframe. Off by default.
    virtual void set_wireframe_override(bool /*enabled*/) {}
    /// While on, set_pipeline and set_compute_pipeline bind the orthographic variant of pipelines whose
    /// shaders have one (ShaderDesc::orthographic; built on first use). Off by default.
    virtual void set_orthographic(bool /*enabled*/) {}
    virtual void set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes = 0) = 0;
    virtual void set_index_buffer(BufferHandle buffer, u64 offset_bytes = 0,
                                  bool index_32bit = true) = 0;
    virtual void set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                                    u64 offset_bytes = 0, u64 size_bytes = 0) = 0;
    virtual void set_texture(u32 set, u32 binding, TextureHandle texture) = 0;
    virtual void set_sampler(u32 set, u32 binding, SamplerHandle sampler) = 0;
    virtual void set_texture_subresource(u32 set, u32 binding, TextureHandle texture,
                                         TextureSubresource subresource) = 0;
    virtual void set_storage_texture(u32 set, u32 binding, TextureHandle texture,
                                     u32 mip_level = 0, u32 array_slice = 0) = 0;
    virtual void set_storage_buffer(u32 set, u32 binding, BufferHandle buffer,
                                    u64 offset_bytes = 0, u64 size_bytes = 0) = 0;
    virtual void draw_indexed(const DrawIndexedDesc& desc) = 0;
    virtual void draw(const DrawDesc& desc) = 0;
    virtual void end_render_pass() = 0;
    /// Viewport and scissor rectangle (pixels) of the following draws of the open render pass, e.g. one
    /// tile of a shadow atlas. begin_render_pass resets it to the whole pass.
    virtual void set_viewport_rect(u32 /*x*/, u32 /*y*/, u32 /*width*/, u32 /*height*/) {}

    virtual void set_compute_pipeline(ComputePipelineHandle pipeline) = 0;
    virtual void dispatch(u32 groups_x, u32 groups_y, u32 groups_z,
                          std::string_view debug_name = {}) = 0;
    virtual void copy_texture(TextureHandle dst, TextureHandle src) = 0;

    // New Phase 3 commands have default no-op bodies so existing test doubles keep compiling.
    /// Indirect args: DispatchIndirectArguments {x,y,z} (3 x u32) at offset_bytes. Timed when named.
    virtual void dispatch_indirect(BufferHandle /*indirect_buffer*/, u64 /*offset_bytes*/ = 0,
                                   std::string_view /*debug_name*/ = {}) {}
    /// Indirect args: 4 x u32 (vertex_count, instance_count, first_vertex, first_instance) at offset_bytes.
    virtual void draw_indirect(BufferHandle /*indirect_buffer*/, u64 /*offset_bytes*/ = 0) {}
    /// Indirect args: 5 x u32 per draw (index_count, instance_count, first_index, vertex_offset, first_instance).
    virtual void draw_indexed_indirect(BufferHandle /*indirect_buffer*/, u64 /*offset_bytes*/,
                                       u32 /*draw_count*/) {}

    /// Mesh shading (requires mesh_shaders_supported; otherwise submit fails with UnsupportedFeature).
    virtual void set_meshlet_pipeline(MeshletPipelineHandle /*pipeline*/) {}
    virtual void dispatch_mesh(u32 /*groups_x*/, u32 /*groups_y*/, u32 /*groups_z*/) {}
    virtual void dispatch_mesh_indirect(BufferHandle /*indirect_buffer*/, u64 /*offset_bytes*/,
                                        u32 /*max_draw_count*/) {}

    /// Ray query acceleration structures (requires ray_query_supported).
    virtual void build_bottom_level_as(AccelStructHandle /*blas*/) {}
    /// Item 202: refits a BLAS created with BlasDesc::allow_update to its (deformed) vertices,
    /// keeping the topology. Backends without refit rebuild it.
    virtual void update_bottom_level_as(AccelStructHandle blas) { build_bottom_level_as(blas); }
    virtual void build_top_level_as(AccelStructHandle /*tlas*/,
                                    std::span<const TlasInstanceDesc> /*instances*/) {}
    virtual void set_accel_struct(u32 /*set*/, u32 /*binding*/, AccelStructHandle /*handle*/) {}

    /// Copies `size_bytes` from `src` to `dst` outside any render pass. A cpu_readable `dst` becomes
    /// readable with IRhiDevice::read_buffer once this list's submission has completed.
    virtual void copy_buffer(BufferHandle /*src*/, BufferHandle /*dst*/, u64 /*size_bytes*/,
                             u64 /*src_offset_bytes*/ = 0, u64 /*dst_offset_bytes*/ = 0) {}

    /// Item 214: runs `callback` with the native command buffer at this point of the list, after
    /// moving `textures` into the requested states (outside any render pass). `debug_name`, when
    /// set, times the callback as a GPU pass. Backends without native access ignore the call.
    virtual void execute_native(std::string_view /*debug_name*/, std::span<const NativeTextureAccess> /*textures*/,
                                NativeCommandCallback /*callback*/) {}

    /// Phase G4-a: hardware GDeflate 1.0 decompression via VK_NV_memory_decompression.
    /// Requires capabilities().memory_decompression_gdeflate_supported.
    virtual void decompress_memory_gdeflate(std::span<const MemoryDecompressRegion> /*regions*/,
                                            std::string_view /*debug_name*/ = {}) {}

    virtual void end() = 0;
};

} // namespace yr::rhi
