#include "terrain_common.slang"

// CSM caster: the same clipmap vertices as the G-Buffer (camera-based LOD, so cascades match the
// visible surface; light-based LOD would shift the geometry and cause acne). Depth only.
[shader("vertex")]
float4 vs_main(float2 grid : TEXCOORD0, uint instance_id : SV_InstanceID) : SV_Position {
    float3 world_pos = terrain_world_pos(terrain_vertex_local(grid, instance_id));
    return mul(view_proj, float4(world_pos, 1.0f));
}

[shader("fragment")]
void fs_main() {
}
