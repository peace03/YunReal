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

// Hole variant (bound only while the terrain has holes): carries the local XZ to the discard.
struct TerrainShadowHoleVertex {
    float4 position : SV_Position;
    float2 local_xz : TEXCOORD0;
};

[shader("vertex")]
TerrainShadowHoleVertex vs_main_holes(float2 grid : TEXCOORD0, uint instance_id : SV_InstanceID) {
    TerrainShadowHoleVertex output;
    output.local_xz = terrain_vertex_local(grid, instance_id);
    output.position = mul(view_proj, float4(terrain_world_pos(output.local_xz), 1.0f));
    return output;
}

[shader("fragment")]
void fs_main_holes(TerrainShadowHoleVertex input) {
    if (terrain_in_hole(input.local_xz)) {
        discard;
    }
}
