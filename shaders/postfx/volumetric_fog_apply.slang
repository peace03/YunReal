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

// Cubic B-spline reconstruction across the screen (x, y) with 4 trilinear taps (Sigg & Hadwiger 2005),
// linear in depth: froxel-sized steps of high-contrast volumes (wisps, smoke) become smooth gradients.
float4 sample_froxels_smooth(float3 uvw) {
    float3 size;
    in_froxel_integrated.GetDimensions(size.x, size.y, size.z);
    float2 tc = uvw.xy * size.xy - 0.5f;
    float2 base = floor(tc);
    float2 f = tc - base;
    float2 f2 = f * f;
    float2 f3 = f2 * f;
    float2 w0 = (1.0f - 3.0f * f + 3.0f * f2 - f3) / 6.0f;
    float2 w1 = (4.0f - 6.0f * f2 + 3.0f * f3) / 6.0f;
    float2 w2 = (1.0f + 3.0f * f + 3.0f * f2 - 3.0f * f3) / 6.0f;
    float2 w3 = f3 / 6.0f;
    float2 g0 = w0 + w1;
    float2 g1 = w2 + w3;
    float2 p0 = (base - 0.5f + w1 / g0) / size.xy;
    float2 p1 = (base + 1.5f + w3 / g1) / size.xy;
    float4 a = in_froxel_integrated.SampleLevel(trilinear_clamp, float3(p0.x, p0.y, uvw.z), 0.0f);
    float4 b = in_froxel_integrated.SampleLevel(trilinear_clamp, float3(p1.x, p0.y, uvw.z), 0.0f);
    float4 c = in_froxel_integrated.SampleLevel(trilinear_clamp, float3(p0.x, p1.y, uvw.z), 0.0f);
    float4 d = in_froxel_integrated.SampleLevel(trilinear_clamp, float3(p1.x, p1.y, uvw.z), 0.0f);
    return g0.y * (g0.x * a + g1.x * b) + g1.y * (g0.x * c + g1.x * d);
}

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

    float4 fog = fog_params2.x > 0.5f ? sample_froxels_smooth(float3(uv, w))
                                      : in_froxel_integrated.SampleLevel(trilinear_clamp, float3(uv, w), 0.0f);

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
