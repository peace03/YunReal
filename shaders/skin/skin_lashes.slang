// Phase J-3b eyelashes: strands and cards rooted between two eyelid margin vertices, read from the skinned vertex
// buffer, so they follow expressions, skinning and soft tissue without their own animation. Strands are ribbons with
// their exact pixel coverage. Cards are strips along the lid with a lash pattern; one dithered sample per pixel and
// TAA stand in for alpha-to-coverage (the renderer has no multisampled targets).
#include "skin_common.slang"

[[vk::binding(13, 0)]]
cbuffer LashConstants {
    float4 ball_at[2];    // eyeball centres in the space of the skinned vertices
    float4 lash_color;    // rgb, w width (m)
    float4 lash_params;   // x strand opacity, y card opacity, z metres per pixel at 1 m, w card columns
    float4 lash_card;     // x first card column in the buffer, y layers, z lashes of a layer (upper lid), w width / spacing
    float4 brow_hair;     // Phase J-4: rgb, w width (m)
    float4 brow_look;     // x opacity
};
static const uint kBrowBit = 0x20000000u;
struct Lash {
    uint a, b;            // a: bit 31 eye, bit 30 lower lid, bit 29 brow hair
    float t, length_m, fan, start, curl, along;
};
[[vk::binding(14, 0)]] StructuredBuffer<Lash> g_lashes;
[[vk::binding(15, 0)]] ByteAddressBuffer g_vertices; // asset::Vertex, 48 bytes

static const uint kSegments = 7u;
static const uint kRows = 5u;

struct LashOutput {
    float4 position : SV_Position;
    float3 color : COLOR0;
    noperspective float side_px : TEXCOORD0;
    float width_px : TEXCOORD1;
    float2 card : TEXCOORD2;   // along in lashes, root .. tip
    nointerpolation uint layer : TEXCOORD3;
};

struct LashPoint {
    float3 p;      // vertex space
    float3 along;  // unit, root to tip
    float3 out_;   // outward from the eyeball
};

float3 fetch(uint v) { return asfloat(g_vertices.Load3(v * 48u)); }

float3 fetch_normal(uint v) { return asfloat(g_vertices.Load3(v * 48u + 12u)); }

// Phase J-4: a brow hair leaves the skin at `start`, turned by `fan` in the skin's plane, and bends back to it.
LashPoint brow_point(Lash l, float s) {
    uint a = l.a & 0x1FFFFFFFu;
    float3 pa = fetch(a), pb = fetch(l.b);
    float3 N = normalize(lerp(fetch_normal(a), fetch_normal(l.b), l.t));
    float3 E = pb - pa;
    E = normalize(E - dot(E, N) * N);
    float3 D = E * cos(l.fan) + cross(N, E) * sin(l.fan);
    float at = l.start + l.curl * s;
    float2 way = float2(sin(at) - sin(l.start), cos(l.start) - cos(at)) / l.curl;
    LashPoint o;
    o.p = lerp(pa, pb, l.t) + (D * way.x + N * way.y) * l.length_m + N * 0.00015f;
    o.along = D * cos(at) + N * sin(at);
    o.out_ = N;
    return o;
}

LashPoint lash_point(Lash l, float s, float curl_scale, float length_scale) {
    uint a = l.a & 0x3FFFFFFFu;
    float3 pa = fetch(a), pb = fetch(l.b);
    LashPoint o;
    float3 root = lerp(pa, pb, l.t);
    float3 F = normalize(root - ball_at[l.a >> 31u].xyz);
    float3 T = normalize(pb - pa);
    float3 U = normalize(cross(F, T)) * ((l.a & 0x40000000u) != 0u ? -1.0f : 1.0f);
    float3 D = normalize(F + l.fan * T);
    U = normalize(U - dot(U, D) * D);
    float turn = l.curl * curl_scale, at = l.start + turn * s;
    // Integral of the direction along a circular arc.
    float2 way = float2(sin(at) - sin(l.start), cos(l.start) - cos(at)) / max(turn, 1e-3f);
    o.p = root + (D * way.x + U * way.y) * (l.length_m * length_scale) + F * 0.0002f;
    o.along = D * cos(at) + U * sin(at);
    o.out_ = F;
    return o;
}

float3 lash_light(float3 world, float3 along, float3 out_, float s, float3 tint) {
    float3 v = view_vector(world);
    float3 c = g_irradiance.SampleLevel(g_clamp, out_, 0.0f).rgb * tint * (camera.w * lerp(0.35f, 0.9f, s));
    uint count = min(uint(csm_params.z), kMaxSkinLights);
    for (uint i = 0; i < count; ++i) {
        LightSample l = get_light(i, world);
        float facing = saturate(dot(out_, l.dir) * 0.6f + 0.4f);
        if (l.sun) facing *= sun_shadow(world + out_ * 0.004f, out_, 0.5f, 0.0f);
        float tl = dot(along, l.dir), th = dot(along, normalize(v + l.dir));
        c += l.energy * facing * (tint * (sqrt(saturate(1.0f - tl * tl)) / PI) + 0.012f * pow(sqrt(saturate(1.0f - th * th)), 80.0f));
    }
    return c;
}

[shader("vertex")]
LashOutput vs_strand(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    const uint2 kCorner[6] = {uint2(0, 0), uint2(0, 1), uint2(1, 0), uint2(1, 0), uint2(0, 1), uint2(1, 1)};
    uint2 c = kCorner[vid % 6u];
    float s = float(vid / 6u + c.x) / float(kSegments);
    Lash hair = g_lashes[iid];
    bool brow_ = (hair.a & kBrowBit) != 0u;
    LashPoint q;
    if (brow_) q = brow_point(hair, s);
    else q = lash_point(hair, s, 1.0f, 1.0f);
    float3 world = mul(model, float4(q.p, 1.0f)).xyz, along = normalize(mul((float3x3)model, q.along));
    float3 to = camera.xyz - world;
    float px = lash_params.z * (screen.w > 0.5f ? 1.0f : view_depth(world));
    float width_px = (brow_ ? brow_hair.w * min(1.0f, 0.55f + 2.5f * s) : lash_color.w) * (1.0f - 0.88f * s * s) / px;
    float half_px = 0.5f * width_px + 0.5f;
    float3 across = cross(along, to);
    across = dot(across, across) > 1e-12f ? normalize(across) : float3(1.0f, 0.0f, 0.0f);
    float side = c.y != 0u ? 1.0f : -1.0f;
    LashOutput o;
    o.position = mul(view_proj, float4(world + across * (side * half_px * px), 1.0f));
    o.position.z *= 1.0008f; // reversed Z: roots lie on the lid
    float3 tint = brow_ ? brow_hair.rgb * (0.7f + 0.6f * hair.along) : lash_color.rgb;
    o.color = lash_light(world, along, normalize(mul((float3x3)model, q.out_)), s, tint);
    o.side_px = side * half_px;
    o.width_px = width_px;
    o.card = float2(brow_ ? brow_look.x : 1.0f, 0.0f);
    o.layer = 0u;
    return o;
}

[shader("fragment")]
float4 fs_strand(LashOutput i) : SV_Target0 {
    float half_w = 0.5f * i.width_px;
    float a = saturate(min(i.side_px + 0.5f, half_w) - max(i.side_px - 0.5f, -half_w)) * lash_params.x * i.card.x;
    return float4(i.color * a, a);
}

[shader("vertex")]
LashOutput vs_card(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) { // instance = lid x layers + layer
    const uint2 kCorner[6] = {uint2(0, 0), uint2(0, 1), uint2(1, 0), uint2(1, 0), uint2(0, 1), uint2(1, 1)};
    uint2 c = kCorner[vid % 6u];
    uint columns = uint(lash_params.w), layers = uint(lash_card.y);
    uint quad = vid / 6u, column = quad / (kRows - 1u) + c.y;
    float s = float(quad % (kRows - 1u) + c.x) / float(kRows - 1u);
    uint layer = iid % layers;
    Lash l = g_lashes[uint(lash_card.x) + (iid / layers) * columns + column];
    LashPoint q = lash_point(l, s, 0.8f + 0.28f * float(layer), 1.0f - 0.12f * float(layer));
    float3 world = mul(model, float4(q.p, 1.0f)).xyz;
    LashOutput o;
    o.position = mul(view_proj, float4(world, 1.0f));
    o.position.z *= 1.0008f;
    o.color = lash_light(world, normalize(mul((float3x3)model, q.along)), normalize(mul((float3x3)model, q.out_)), s, lash_color.rgb);
    o.side_px = 0.0f;
    o.width_px = 0.0f;
    o.card = float2(l.along * lash_card.z * ((l.a & 0x40000000u) != 0u ? 0.5f : 1.0f), s);
    o.layer = layer + 4u * (iid / layers);
    return o;
}

[shader("fragment")]
float4 fs_card(LashOutput i) : SV_Target0 {
    float x = i.card.x + 0.37f * float(i.layer) + 0.45f * i.card.y * sin(i.card.x * 1.9f + float(i.layer));
    float cell = floor(x), d = abs(frac(x) - 0.5f);
    float tip = 0.72f + 0.28f * hash21(float2(cell, float(i.layer) + 5.0f));
    float half_w = 0.5f * lash_card.w * (1.0f - 0.88f * i.card.y * i.card.y);
    float w = max(fwidth(x), 1e-4f);
    // Mean coverage of the pixel's footprint: exact for one lash, the average density once several share a pixel.
    float a = w < 1.0f ? saturate((min(d + 0.5f * w, half_w) - max(d - 0.5f * w, -half_w)) / w) : 2.0f * half_w;
    a *= i.card.y < tip ? lash_params.y : 0.0f;
    if (a <= frame_noise(i.position.xy + 17.0f * float(i.layer & 3u))) discard;
    return float4(i.color, 1.0f);
}
