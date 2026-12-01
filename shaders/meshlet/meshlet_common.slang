// Shared GPU layouts for the meshlet pipeline. Must stay in sync with meshlet_internal.hpp.

struct GpuMeshlet {
    uint4 ranges;            // x: vertex_offset, y: triangle_offset, z: vertex_count, w: triangle_count
    uint4 instance;          // x: instance index
    float4 sphere;           // object-space bounding sphere (xyz center, w radius)
    float4 cone_axis_cutoff; // object-space backface cone axis (xyz), cutoff (w); >1 disables cone culling
    float4 cone_apex;        // object-space cone apex (xyz)
};

struct GpuInstance {
    float4x4 model;
    uint4 info; // x: mesh_id
};

struct FrameConstants {
    float4x4 view_proj;
    float4 camera_pos;
    float4 frustum_planes[6];
    uint4 counts; // x: meshlet_count, y: hiz_width, z: hiz_height, w: hiz_mip_count
    uint4 raster; // x: target width, y: target height, z: visible counter index
    float4 params; // x: occlusion depth bias
};

static const uint kMeshletGroupsPerRow = 32768u;
