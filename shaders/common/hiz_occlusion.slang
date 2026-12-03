#pragma once
// Conservative Hi-Z sphere test shared by meshlet and foliage culling. `hiz` keeps the farthest
// depth per texel (MAX for standard Z, MIN for Reversed-Z, see shaders/meshlet/hiz_build.slang);
// `size` is its mip 0 extent, `mips` its mip count and `eps` a depth bias toward "visible".
// Include depth.slang (depth_closer, YR_REVERSED_Z convention) before this file.

// Occluded when the nearest depth of the sphere's bounding box lies behind the farthest depth of
// every Hi-Z texel in its screen footprint. Spheres crossing the near plane are never occluded.
bool hiz_sphere_occluded(Texture2D<float> hiz, float4x4 view_proj, float3 center, float radius, uint2 size,
                         uint mips, float eps) {
    float2 mn = float2(1e9f, 1e9f);
    float2 mx = float2(-1e9f, -1e9f);
    // Nearest corner depth; starts beyond the far end of the active convention.
#ifdef YR_REVERSED_Z
    float near_z = -1e9f;
#else
    float near_z = 1e9f;
#endif
    [unroll]
    for (uint i = 0; i < 8; ++i) {
        float3 o = float3((i & 1u) != 0u ? 1.0f : -1.0f,
                          (i & 2u) != 0u ? 1.0f : -1.0f,
                          (i & 4u) != 0u ? 1.0f : -1.0f);
        float4 clip = mul(view_proj, float4(center + o * radius, 1.0f));
        if (clip.w <= 1e-5f) {
            return false; // crosses the near plane
        }
        float3 ndc = clip.xyz / clip.w;
        float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        mn = min(mn, uv);
        mx = max(mx, uv);
        near_z = depth_closer(ndc.z, near_z) ? ndc.z : near_z;
    }
    mn = saturate(mn);
    mx = saturate(mx);
    float2 extent_px = (mx - mn) * float2(size);
    float ext = max(max(extent_px.x, extent_px.y), 1.0f);
    uint mip = min((uint)ceil(log2(ext)), mips - 1u);
    int2 dim = int2(max(size >> mip, uint2(1u, 1u)));
    int2 lo = clamp(int2(floor(mn * float2(dim))), int2(0, 0), dim - 1);
    int2 hi = clamp(int2(floor(mx * float2(dim))), int2(0, 0), dim - 1);
    int m = (int)mip;
    float s0 = hiz.Load(int3(lo.x, lo.y, m));
    float s1 = hiz.Load(int3(hi.x, lo.y, m));
    float s2 = hiz.Load(int3(lo.x, hi.y, m));
    float s3 = hiz.Load(int3(hi.x, hi.y, m));
#ifdef YR_REVERSED_Z
    float d = min(min(s0, s1), min(s2, s3));
    return near_z < d - eps;
#else
    float d = max(max(s0, s1), max(s2, s3));
    return near_z > d + eps;
#endif
}
