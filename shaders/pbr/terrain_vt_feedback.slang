// ECR-G02 SVT feedback: one thread per 8 x 8 pixel block reads the depth buffer, reconstructs the
// world position, maps it to terrain UV and writes the virtual page id (mip << 16 | y << 8 | x)
// that pixel needs, or 0xFFFFFFFF for sky / off-terrain. The mip rule matches vt_mip() in
// terrain_material.slang (texel footprint of one pixel step).

[[vk::binding(0, 0)]]
cbuffer VtFeedbackConstants {
    float4x4 inv_view_proj;
    float4 origin_inv_extent; // xy: terrain origin world XZ, zw: 1 / local extent (m)
    float4 vt_params;         // x: pages per side at mip 0, y: mip count, z: reversed-Z, w: hole count
    uint4 dims;               // xy: depth size, zw: feedback grid size
    uint4 sample_offset;      // xy: sampled pixel inside each 8 x 8 block, z: macro tint floor mip, w: frame parity
    float4 holes[8];          // terrain-local XZ rectangles (TerrainConstants.holes): no pages there
};

[[vk::binding(1, 0)]]
Texture2D<float> g_depth;

[[vk::binding(2, 0)]]
RWStructuredBuffer<uint> g_feedback;

static const uint kNoPage = 0xFFFFFFFFu;

// Same test as terrain_in_hole() (terrain_common.slang): the terrain is not drawn there.
bool in_hole(float2 uv) {
    float2 local_xz = uv / origin_inv_extent.zw;
    uint count = min(uint(vt_params.w), 8u);
    for (uint i = 0u; i < count; ++i) {
        if (all(local_xz >= holes[i].xy) && all(local_xz < holes[i].zw)) {
            return true;
        }
    }
    return false;
}

// Terrain UV of pixel p; false for far-plane (sky) pixels.
bool terrain_uv(int2 p, out float2 uv) {
    p = clamp(p, int2(0, 0), int2(dims.xy) - 1);
    float d = g_depth.Load(int3(p, 0));
    float2 suv = (float2(p) + 0.5f) / float2(dims.xy);
    float2 ndc = float2(suv.x * 2.0f - 1.0f, 1.0f - suv.y * 2.0f);
    float4 w = mul(inv_view_proj, float4(ndc, d, 1.0f));
    float3 world = w.xyz / max(abs(w.w), 1e-6f);
    uv = (world.xz - origin_inv_extent.xy) * origin_inv_extent.zw;
    return vt_params.z > 0.5f ? d > 0.0f : d < 1.0f;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= dims.z || id.y >= dims.w) {
        return;
    }
    uint out_index = id.y * dims.z + id.x;
    int2 p = int2(id.xy * 8u + sample_offset.xy);
    float2 uv;
    if (any(p >= int2(dims.xy)) || !terrain_uv(p, uv) || any(uv < 0.0f) || any(uv > 1.0f) || in_hole(uv)) {
        g_feedback[out_index] = kNoPage;
        return;
    }
    // One-pixel steps; a neighbor on the sky contributes nothing (mip from the other one).
    float2 ux, uy;
    float2 dx = terrain_uv(p + int2(1, 0), ux) ? ux - uv : float2(0.0f, 0.0f);
    float2 dy = terrain_uv(p + int2(0, 1), uy) ? uy - uv : float2(0.0f, 0.0f);
    float texels = vt_params.x * 128.0f;
    float rho2 = max(dot(dx, dx), dot(dy, dy)) * texels * texels;
    uint mip = uint(clamp(floor(0.5f * log2(max(rho2, 1e-12f))), 0.0f, vt_params.y - 1.0f));
    // The macro tint also reads its texel-floor mip (terrain_material.slang macro_tint_color): half
    // the blocks (a checkerboard alternating per frame) request that page instead.
    if (sample_offset.z > mip && ((id.x + id.y + sample_offset.w) & 1u) != 0u) {
        mip = sample_offset.z;
    }
    uint pages = uint(vt_params.x) >> mip;
    uint2 page = min(uint2(saturate(uv) * float(pages)), uint2(pages - 1u, pages - 1u));
    g_feedback[out_index] = (mip << 16u) | (page.y << 8u) | page.x;
}
