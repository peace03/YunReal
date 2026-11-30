#pragma once

#include "yunreal/rhi/rhi_types.hpp"

namespace yr::rhi {

/// Command recording interface mapped to NVRHI command lists in Phase 1.
class IRhiCommandList {
public:
    virtual ~IRhiCommandList() = default;

    virtual void begin() = 0;
    virtual void begin_render_pass(const RenderPassDesc& desc) = 0;
    virtual void set_pipeline(PipelineHandle pipeline) = 0;
    virtual void set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes = 0) = 0;
    virtual void set_index_buffer(BufferHandle buffer, u64 offset_bytes = 0,
                                  bool index_32bit = true) = 0;
    virtual void set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                                    u64 offset_bytes = 0, u64 size_bytes = 0) = 0;
    virtual void set_texture(u32 set, u32 binding, TextureHandle texture) = 0;
    virtual void draw_indexed(const DrawIndexedDesc& desc) = 0;
    virtual void end_render_pass() = 0;
    virtual void end() = 0;
};

} // namespace yr::rhi
