#include "../common/depth.slang"

// ECR-G06 pixel-projected planar reflection for calm water (after Cichocki, "Optimized pixel-projected
// reflections for planar reflectors", SIGGRAPH 2017; simplified to two scatter passes). Every opaque
// pixel above the sea plane is mirrored across it and projected to the screen pixel where the water
// shows its reflection. The mirrored point nearest to the camera wins (InterlockedMin on its view
// depth), then that source pixel writes its radiance. Pixels nothing lands on keep a = 0 and the
// water shader (WATER_PLANAR) falls back to the IBL there.

[[vk::binding(0, 0)]]
cbuffer PlanarConstants {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 plane; // x: sea level, y: near plane
};

[[vk::binding(1, 0)]] Texture2D<float> g_depth;        // opaque depth snapshot (before the water)
[[vk::binding(2, 0)]] Texture2D<float4> g_scene_color; // opaque hdr_lit snapshot
[[vk::image_format("r32ui")]]
[[vk::binding(3, 0)]] RWTexture2D<uint> g_key;         // view depth bits of the winning mirror point
[[vk::image_format("rgba16f")]]
[[vk::binding(4, 0)]] RWTexture2D<float4> g_out;       // mirrored radiance, a = 1 where covered
[[vk::binding(5, 0)]] SamplerState g_point_clamp;

static const uint kNoKey = 0xFFFFFFFFu;

// Target pixel and depth key of source pixel `src`; false when it mirrors to nothing on screen.
bool mirror_target(uint2 src, uint2 size, out uint2 dst, out uint key) {
    dst = uint2(0u, 0u);
    key = kNoKey;
    float2 uv = (float2(src) + 0.5f) / float2(size);
    float d = g_depth.SampleLevel(g_point_clamp, uv, 0.0f);
    if (is_far_depth(d)) {
        return false;
    }
    float4 wp = mul(inv_view_proj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, d, 1.0f));
    float3 P = wp.xyz / wp.w;
    if (P.y <= plane.x) {
        return false; // under the sea: nothing to mirror
    }
    float4 c = mul(view_proj, float4(P.x, 2.0f * plane.x - P.y, P.z, 1.0f));
    if (c.w <= plane.y) {
        return false;
    }
    float2 m = float2(c.x / c.w * 0.5f + 0.5f, 0.5f - c.y / c.w * 0.5f);
    if (any(m < 0.0f) || any(m >= 1.0f)) {
        return false;
    }
    dst = min(uint2(m * float2(size)), size - 1u);
    key = asuint(c.w); // positive floats order like their bit patterns
    return true;
}

uint2 target_size() {
    uint w;
    uint h;
    g_key.GetDimensions(w, h);
    return uint2(w, h);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_clear(uint3 tid : SV_DispatchThreadID) {
    uint2 size = target_size();
    if (any(tid.xy >= size)) {
        return;
    }
    g_key[tid.xy] = kNoKey;
    g_out[tid.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_project(uint3 tid : SV_DispatchThreadID) {
    uint2 size = target_size();
    if (any(tid.xy >= size)) {
        return;
    }
    uint2 dst;
    uint key;
    if (mirror_target(tid.xy, size, dst, key)) {
        InterlockedMin(g_key[dst], key);
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_resolve(uint3 tid : SV_DispatchThreadID) {
    uint2 size = target_size();
    if (any(tid.xy >= size)) {
        return;
    }
    uint2 dst;
    uint key;
    if (mirror_target(tid.xy, size, dst, key) && g_key[dst] == key) {
        float2 uv = (float2(tid.xy) + 0.5f) / float2(size);
        g_out[dst] = float4(g_scene_color.SampleLevel(g_point_clamp, uv, 0.0f).rgb, 1.0f);
    }
}
