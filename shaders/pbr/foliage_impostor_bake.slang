// ECR-G03 impostor bake: one 64-instance draw renders a foliage mesh into all 8x8 hemi-octahedral
// view cells of a 1024^2 atlas (orthographic, sphere-fit per cell, standard Z), then a dilate pass
// bleeds covered colors into empty texels and an alpha-weighted box filter builds the mips.
#define FOLIAGE_NO_RASTER_BINDINGS
#include "foliage_common.slang"
#include "../common/uv_transform.slang"

struct BakeConstants {
    float4 bounds;     // xyz: sphere center, w: radius (mesh space)
    float4 base_color;
    float4 params;     // x: alpha cutoff, y: 1 = vertex colors (thickness in alpha)
    float4 uv_matrix;  // material UV transform (../common/uv_transform.slang)
    float4 uv_offset;  // xy: UV offset
};

[[vk::binding(0, 0)]] ConstantBuffer<BakeConstants> g_bake;
[[vk::binding(4, 0)]] Texture2D<float4> g_bake_albedo;
[[vk::binding(7, 0)]] SamplerState g_bake_sampler;

struct BakeInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float4 color : COLOR0;
};

struct BakeVaryings {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float2 local : TEXCOORD1;
    float thickness : TEXCOORD2;
    nointerpolation float3 view_dir : TEXCOORD3;
};

struct BakeTargets {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
};

[shader("vertex")]
BakeVaryings vs_bake(BakeInput input, uint instance_id : SV_InstanceID) {
    uint2 cell = uint2(instance_id % kImpostorGrid, instance_id / kImpostorGrid);
    float3 d = foliage_impostor_cell_direction(cell);
    float3 right;
    float3 up;
    foliage_impostor_basis(d, right, up);
    float3 p = (input.position - g_bake.bounds.xyz) / max(g_bake.bounds.w, 1e-4f);
    float2 l = float2(dot(p, right), dot(p, up));
    float2 uv = (float2(cell) + 0.5f + float2(0.5f, -0.5f) * l) / float(kImpostorGrid);
    BakeVaryings o;
    o.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, saturate(0.5f - 0.5f * dot(p, d)), 1.0f);
    o.normal = input.normal;
    o.uv0 = input.uv0;
    o.local = l;
    o.thickness = g_bake.params.y != 0.0f ? input.color.a : 1.0f;
    o.view_dir = d;
    return o;
}

[shader("fragment")]
BakeTargets fs_bake(BakeVaryings input) {
    if (any(abs(input.local) > 1.0f)) {
        discard; // never bleed into the neighbouring cell
    }
    float2 uv = apply_uv_transform(input.uv0, g_bake.uv_matrix, g_bake.uv_offset.xy);
    float4 albedo = g_bake_albedo.Sample(g_bake_sampler, uv) * g_bake.base_color;
    // The runtime's alpha test with a fixed dither: leaves thinner than a texel of the 128 px cell
    // keep their covered share in the atlas (and its alpha-weighted mips) instead of vanishing.
    float width = fwidth(albedo.a);
    if (g_bake.params.x > 0.0f &&
        foliage_coverage_value(albedo.a, g_bake.params.x, width,
                               foliage_alpha_lod(g_bake_albedo, uv)) <
            foliage_ign(input.position.xy)) {
        discard;
    }
    float3 n = normalize(input.normal);
    n = dot(n, input.view_dir) < 0.0f ? -n : n; // the side facing this cell's viewer
    BakeTargets o;
    o.albedo = float4(saturate(albedo.rgb), 1.0f);
#ifdef YR_IMPOSTOR_PDO
    // The normal faces this cell, so its third component is positive in the cell basis.
    // Orthographic hardware depth is linear: 0 = front of the sphere, 1 = back.
    float3 right;
    float3 up;
    foliage_impostor_basis(input.view_dir, right, up);
    o.normal = float4(dot(n, right), dot(n, up), saturate(input.thickness), input.position.z);
#else
    o.normal = float4(n * 0.5f + 0.5f, saturate(input.thickness));
#endif
    return o;
}

// ---- Post passes (bindings 8-12: disjoint from the bake draw's) ------------------------------

struct PostConstants {
    uint4 dst_size; // xy: destination mip size, z: cell size at that mip
};

[[vk::binding(8, 0)]] ConstantBuffer<PostConstants> g_post;
[[vk::binding(9, 0)]] Texture2D<float4> g_src_albedo;
[[vk::binding(10, 0)]] Texture2D<float4> g_src_normal;
[[vk::image_format("rgba8")]]
[[vk::binding(11, 0)]] RWTexture2D<float4> g_dst_albedo;
#ifdef YR_IMPOSTOR_PDO
[[vk::image_format("rgba16f")]]
#else
[[vk::image_format("rgba8")]]
#endif
[[vk::binding(12, 0)]] RWTexture2D<float4> g_dst_normal;

// Empty texels take the color/normal of the nearest covered texel (radius 2, same cell) so
// bilinear taps at silhouettes never fetch black; coverage (alpha) stays untouched.
[shader("compute")][numthreads(8, 8, 1)]
void cs_dilate(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= g_post.dst_size.xy)) {
        return;
    }
    float4 a = g_src_albedo.Load(int3(id.xy, 0));
    float4 n = g_src_normal.Load(int3(id.xy, 0));
    if (a.a <= 0.0f) {
        int2 cell0 = int2(id.xy / g_post.dst_size.z) * int(g_post.dst_size.z);
        int best = 1000;
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                int2 q = int2(id.xy) + int2(dx, dy);
                int dist = dx * dx + dy * dy;
                if (any(q < cell0) || any(q >= cell0 + int(g_post.dst_size.z)) || dist >= best) {
                    continue;
                }
                float4 s = g_src_albedo.Load(int3(q, 0));
                if (s.a > 0.0f) {
                    best = dist;
                    a.rgb = s.rgb;
                    n = g_src_normal.Load(int3(q, 0));
                }
            }
        }
    }
    g_dst_albedo[id.xy] = a;
    g_dst_normal[id.xy] = n;
}

// 2x2 coverage-weighted box filter (cells are 128-aligned, so a mip texel never mixes cells).
[shader("compute")][numthreads(8, 8, 1)]
void cs_downsample(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= g_post.dst_size.xy)) {
        return;
    }
    float3 rgb = 0.0f;
#ifdef YR_IMPOSTOR_PDO
    float4 geometry = 0.0f;
    float4 geometry_any = 0.0f;
#else
    float3 nrm = 0.0f;
    float thick = 0.0f;
    float3 nrm_any = 0.0f;
#endif
    float cover = 0.0f;
    float3 rgb_any = 0.0f;
    for (uint k = 0u; k < 4u; ++k) {
        int3 q = int3(int2(id.xy * 2u + uint2(k & 1u, k >> 1u)), 0);
        float4 a = g_src_albedo.Load(q);
        float4 n = g_src_normal.Load(q);
        rgb += a.rgb * a.a;
#ifdef YR_IMPOSTOR_PDO
        geometry += n * a.a;
        geometry_any += n;
#else
        nrm += (n.xyz * 2.0f - 1.0f) * a.a;
        thick += n.w * a.a;
        nrm_any += n.xyz * 2.0f - 1.0f;
#endif
        cover += a.a;
        rgb_any += a.rgb;
    }
    bool covered = cover > 0.0f;
    g_dst_albedo[id.xy] = float4(covered ? rgb / cover : rgb_any * 0.25f, cover * 0.25f);
#ifdef YR_IMPOSTOR_PDO
    g_dst_normal[id.xy] = covered ? geometry / cover : geometry_any * 0.25f;
#else
    float3 n_out = covered ? nrm : nrm_any;
    n_out = dot(n_out, n_out) > 1e-8f ? normalize(n_out) : float3(0.0f, 1.0f, 0.0f);
    g_dst_normal[id.xy] = float4(n_out * 0.5f + 0.5f, covered ? thick / cover : 0.0f);
#endif
}
