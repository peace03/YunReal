#include "volumetric_fog_common.slang"

[[vk::binding(1, 0)]]
Texture2D<float4> in_hdr;

[[vk::binding(2, 0)]]
Texture2D<float> in_depth;

[[vk::binding(3, 0)]]
Texture3D<float4> in_froxel_integrated;

[[vk::binding(4, 0)]]
SamplerState trilinear_clamp;

[[vk::binding(5, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_hdr;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_froxel_apply(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= screen_width || gid.y >= screen_height) {
        return;
    }

    float4 hdr = in_hdr.Load(int3(gid.xy, 0));
    uint depth_w = 1u;
    uint depth_h = 1u;
    in_depth.GetDimensions(depth_w, depth_h);
    int2 depth_coord = min(int2(gid.xy), int2(max(int(depth_w) - 1, 0), max(int(depth_h) - 1, 0)));
    float depth = in_depth.Load(int3(depth_coord, 0));
    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(screen_width), float(screen_height));

    float linear_z = is_far_depth(depth)
                         ? fog_max_distance
                         : linearize_depth_zo(depth, near_plane, far_plane);
    float w = linear_depth_to_slice_w(linear_z, near_plane, fog_max_distance);

    float4 fog = in_froxel_integrated.SampleLevel(trilinear_clamp, float3(uv, w), 0.0f);

    float fog_weight = 1.0f;
    if (is_far_depth(depth)) {
        float3 ray_dir = reconstruct_world_ray(uv, inv_view_proj, camera_pos);
        fog_weight = saturate(1.0f - saturate(ray_dir.y * 2.5f));
    }

    float transmittance = lerp(1.0f, clamp(fog.a, 0.0f, 1.0f), fog_weight);
    float3 in_scatter = max(fog.rgb, 0.0f) * fog_weight;
    float3 composited = hdr.rgb * transmittance + in_scatter;

    out_hdr[gid.xy] = float4(sanitize_hdr(composited), hdr.a);
}
