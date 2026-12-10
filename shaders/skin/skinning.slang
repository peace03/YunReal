// P2 GPU skinning: linear blend skinning (compute) + lambert raster of the skinned buffer.
// Bindings (set 0): 0 constants, 1 bind-space vertices, 2 bone palette, 3 skinned out (UAV),
// 4 skinned in (SRV). Matrices are column-major (glm layout).

struct Constants {
    float4x4 view_proj;
    float4 light_dir;   // xyz: direction toward the light
    float4 base_color;
    uint4 counts;       // x vertex count, y joint count
};

struct RestVertex {
    float4 position;
    float4 normal;
    uint4 joints;
    float4 weights;
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> g_c;
[[vk::binding(1, 0)]] StructuredBuffer<RestVertex> g_rest;
[[vk::binding(2, 0)]] StructuredBuffer<float4x4> g_palette;
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> g_skinned_rw;
[[vk::binding(4, 0)]] StructuredBuffer<float4> g_skinned;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_skin(uint3 id : SV_DispatchThreadID) {
    const uint v = id.x;
    if (v >= g_c.counts.x) {
        return;
    }
    const RestVertex rv = g_rest[v];
    float4x4 m = float4x4(0.0f);
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        const float w = rv.weights[k];
        const uint j = min(rv.joints[k], g_c.counts.y - 1u);
        if (w != 0.0f) {
            m += g_palette[j] * w;
        }
    }
    const float3 p = mul(m, float4(rv.position.xyz, 1.0f)).xyz;
    float3 n = mul(m, float4(rv.normal.xyz, 0.0f)).xyz;
    const float len = length(n);
    n = len > 1e-12f ? n / len : float3(0.0f, 1.0f, 0.0f);
    g_skinned_rw[v * 2u] = float4(p, 1.0f);
    g_skinned_rw[v * 2u + 1u] = float4(n, 0.0f);
}

struct VsOut {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float3 world : WORLDPOS;
};

[shader("vertex")]
VsOut vs_draw(uint vid : SV_VertexID) {
    VsOut o;
    const float4 p = g_skinned[vid * 2u];
    o.world = p.xyz;
    o.normal = g_skinned[vid * 2u + 1u].xyz;
    o.position = mul(g_c.view_proj, float4(p.xyz, 1.0f));
    return o;
}

[shader("fragment")]
float4 fs_draw(VsOut i) : SV_Target {
    const float3 n = normalize(i.normal);
    const float3 l = normalize(g_c.light_dir.xyz);
    const float diffuse = saturate(dot(n, l));
    const float rim = 0.25f * saturate(n.y * 0.5f + 0.5f); // sky fill
    const float3 c = g_c.base_color.rgb * (0.18f + 0.85f * diffuse + rim);
    return float4(pow(saturate(c), 1.0f / 2.2f), 1.0f);
}

// Ground: one quad (two triangles) at y = 0, 40 m across, centred under the camera target.
[shader("vertex")]
VsOut vs_ground(uint vid : SV_VertexID) {
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1) };
    VsOut o;
    const float2 c = corners[vid] * 20.0f;
    o.world = float3(c.x, 0.0f, c.y);
    o.normal = float3(0.0f, 1.0f, 0.0f);
    o.position = mul(g_c.view_proj, float4(o.world, 1.0f));
    return o;
}

[shader("fragment")]
float4 fs_ground(VsOut i) : SV_Target {
    const int2 cell = int2(floor(i.world.xz * 2.0f)); // 0.5 m checker
    const float checker = ((cell.x + cell.y) & 1) != 0 ? 0.42f : 0.52f;
    const float2 f = abs(frac(i.world.xz) - 0.5f);
    const float line = max(f.x, f.y) > 0.49f ? 0.6f : 1.0f; // 1 m lines
    const float3 c = float3(checker, checker * 1.02f, checker * 1.05f) * line;
    return float4(pow(saturate(c), 1.0f / 2.2f), 1.0f);
}
