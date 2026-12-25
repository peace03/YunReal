// Phase J-1 strand hair, raster part. Strands are ribbons facing the camera, at least a pixel wide, with
// their exact box coverage as alpha. vs_solid + depth only: the dense part of the groom, 8 mm behind its
// strands, hides the layers nobody can see; a share of the strands without that offset (vs_front) gives
// every pixel the depth its weights are measured from. fs_accum: weighted blended transparency (McGuire and Bavoil
// 2013) with weights that favour the nearest millimetres. fs_resolve: onto hdr_lit. fs_surface: depth and
// motion of the hair, so TAA, motion blur and depth of field treat it as a surface.
#include "hair_common.slang"
#include "../common/depth.slang"

[[vk::binding(1, 0)]] ByteAddressBuffer g_points;
[[vk::binding(2, 0)]] ByteAddressBuffer g_strands;
[[vk::binding(8, 0)]] StructuredBuffer<uint> g_shade;
[[vk::binding(4, 0)]] StructuredBuffer<uint> g_visibility;
[[vk::binding(3, 0)]] StructuredBuffer<float> g_density;
[[vk::binding(14, 0)]] Texture2D<float> g_front_depth;
[[vk::binding(15, 0)]] Texture2D<float4> g_accum_color;
[[vk::binding(16, 0)]] Texture2D<float4> g_accum_info;

static const float kSolidOffset = 0.008f;

float view_depth_of(float d) {
    float n = planes.x;
    float f = planes.y;
    if (!is_orthographic()) return linearize_scene_depth(d, n, f, 1e-6f);
#ifdef YR_REVERSED_Z
    return f - d * (f + n); // n = -near
#else
    return d * (f + n) - n;
#endif
}

float device_depth_of(float z) {
    float n = planes.x;
    float f = planes.y;
#ifdef YR_REVERSED_Z
    return saturate(is_orthographic() ? (f - z) / (f + n) : n * (f - z) / (z * (f - n)));
#else
    return saturate(is_orthographic() ? (z + n) / (f + n) : f * (z - n) / (z * (f - n)));
#endif
}

struct Ribbon {
    float4 position : SV_Position;
    nointerpolation float width_px : TEXCOORD0; // as if constant over a segment
    noperspective float side_px : TEXCOORD1;
    float view_depth : TEXCOORD2;
    float3 color : TEXCOORD3;
};

static const uint kStrand = 0u;
static const uint kSolid = 1u;
static const uint kFront = 2u;

Ribbon ribbon(uint vid, uint strand, uint mode) {
    bool solid_pass = mode == kSolid;
    Ribbon o;
    uint k = vid >> 1u;
    float side = (vid & 1u) != 0u ? 1.0f : -1.0f;
    uint local = min(k * draw.z, draw.x - 1u);
    uint base = strand * draw.x;
    HairPoint hp = unpack_point(g_points.Load2((base + local) * 8u));
    float3 a = unpack_point(g_points.Load2((base + min((k > 0u ? k - 1u : 0u) * draw.z, draw.x - 1u)) * 8u)).p;
    float3 b = unpack_point(g_points.Load2((base + min((k + 1u) * draw.z, draw.x - 1u)) * 8u)).p;
    float t = float(local) / float(draw.x - 1u);
    float width = float(g_strands.Load(strand * 4u) >> 24u) * (2.0f / 255.0f) * bounds_min.w * look.w * lerp(1.0f, bounds_step.w, t);

    float3 V = to_camera(hp.p);
    float dist = max(length(V), 1e-4f);
    float px = is_orthographic() ? cam_local.w : cam_local.w * dist; // metres per pixel here
    float width_px = width / px;
    float half_px = mode == kStrand ? 0.5f * width_px + 0.5f : 0.5f * max(width_px, mode == kFront ? 1.6f : 2.0f);
    float3 across = cross(b - a, V);
    float len = length(across);
    across = len > 1e-9f ? across / len : float3(1.0f, 0.0f, 0.0f);
    float3 p = hp.p + across * (side * half_px * px);
    if (solid_pass) p -= V / dist * kSolidOffset;
    float3 world = mul(head, float4(p, 1.0f)).xyz;
    o.position = mul(view_proj, float4(world, 1.0f));
    if (solid_pass && !hp.solid) o.position = float4(asfloat(0x7FC00000u), 0.0f, 0.0f, 1.0f); // NaN drops the segment
    o.width_px = width_px;
    o.side_px = side * half_px;
    o.view_depth = dot(world - cam_world.xyz, cam_forward.xyz);
    o.color = float3(0.0f, 0.0f, 0.0f);
    return o;
}

[shader("vertex")]
Ribbon vs_solid(uint vid : SV_VertexID, uint strand : SV_InstanceID) { return ribbon(vid, strand, kSolid); }
[shader("vertex")]
Ribbon vs_front(uint vid : SV_VertexID, uint strand : SV_InstanceID) { return ribbon(vid, strand, kFront); }
[shader("vertex")]
Ribbon vs_strand(uint vid : SV_VertexID, uint strand : SV_InstanceID) {
    Ribbon o = ribbon(vid, strand, kStrand);
    uint k = vid >> 1u;
    uint at = strand * lit_points() + (k >> 1u);
    o.color = unpack_rgb9e5(g_shade[at]);
    if ((k & 1u) != 0u) o.color = 0.5f * (o.color + unpack_rgb9e5(g_shade[at + 1u]));
    return o;
}
[shader("fragment")]
void fs_solid(Ribbon i) {}

struct Accum {
    float4 color : SV_Target0; // additive: rgb = sum(radiance * a * w)
    float4 info : SV_Target1;  // sum(a * w), sum(-log(1 - a)), sum(relative depth * a * w)
};

[shader("fragment")]
Accum fs_accum(Ribbon i) {
    // Overlap of this pixel's box with the strand's, across the strand.
    float half_w = 0.5f * i.width_px;
    float a = saturate(min(i.side_px + 0.5f, half_w) - max(i.side_px - 0.5f, -half_w));
    a = min(a, 0.98f);
    float d = g_front_depth.Load(int3(int2(i.position.xy), 0));
    float solid = is_far_depth(d) ? cam_forward.w : view_depth_of(d);
    float ref = min(solid, cam_forward.w + 0.2f);
    float w = exp(clamp((ref - i.view_depth) * cam_world.w, -10.0f, 4.0f)) * a;
    Accum o;
    o.color = float4(min(i.color, 40.0f) * w, 1.0f);
    o.info = float4(w, -log(1.0f - a), (i.view_depth - planes.z) * w, 1.0f);
    return o;
}

struct Fullscreen {
    float4 position : SV_Position;
};
[shader("vertex")]
Fullscreen vs_fullscreen(uint vid : SV_VertexID) {
    Fullscreen o;
    o.position = float4(vid == 1u ? 3.0f : -1.0f, vid == 2u ? 3.0f : -1.0f, 0.5f, 1.0f);
    return o;
}

// Hair keeps light from the skin under it: ambient visibility of the hair volume at the scene's surface.
[shader("fragment")]
float4 fs_occlusion(Fullscreen i) : SV_Target0 {
    float d = g_front_depth.Load(int3(int2(i.position.xy), 0)); // the scene without hair here
    if (is_far_depth(d)) discard;
    float2 uv = i.position.xy / screen.xy;
    float4 far_point = mul(inv_view_proj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, d, 1.0f));
    float3 p = mul(world_to_bind, float4(far_point.xyz / far_point.w, 1.0f)).xyz;
    float3 g = (p - vol_origin.xyz) / vol_origin.w - 0.5f;
    if (any(g < 0.0f) || any(g > float3(vol_size.xyz) - 1.0f)) discard;
    int3 v0 = int3(floor(g));
    float open = 0.0f;
    float total = 0.0f;
    [unroll] for (int k = 0; k < 8; ++k) {
        int3 o = int3(k & 1, (k >> 1) & 1, k >> 2);
        int3 at = min(v0 + o, int3(vol_size.xyz) - 1);
        uint v = uint(at.x) + vol_size.x * (uint(at.y) + vol_size.y * uint(at.z));
        if (g_density[v] > 5.0e4f) continue;
        float3 w3 = lerp(1.0f - (g - float3(v0)), g - float3(v0), float3(o));
        float w = w3.x * w3.y * w3.z + 1e-4f;
        open += w * float(g_visibility[v] >> 24u) / 255.0f;
        total += w;
    }
    if (total <= 0.0f) discard;
    float3 edge = min(g, float3(vol_size.xyz) - 1.0f - g);
    float fade = saturate(min(edge.x, min(edge.y, edge.z)) / 3.0f);
    float occlusion = saturate(1.0f - open / total / 0.42f); // bare skin already sees less than a hemisphere here
    return float4(0.0f, 0.0f, 0.0f, 0.85f * occlusion * fade);
}

[shader("fragment")]
float4 fs_resolve(Fullscreen i) : SV_Target0 {
    int3 c = int3(int2(i.position.xy), 0);
    float4 info = g_accum_info.Load(c);
    if (info.y <= 0.0f || info.x <= 0.0f) discard;
    float alpha = 1.0f - exp(-info.y);
    return float4(g_accum_color.Load(c).rgb / info.x * alpha, alpha);
}

struct Surface {
    float2 velocity : SV_Target0;
    float depth : SV_Depth;
};
[shader("fragment")]
Surface fs_surface(Fullscreen i) {
    int3 c = int3(int2(i.position.xy), 0);
    float4 info = g_accum_info.Load(c);
    if (info.y < 0.7f || info.x <= 0.0f) discard; // alpha >= 0.5
    float view_depth = info.z / info.x + planes.z;
    float2 uv = i.position.xy / screen.xy;
    Surface o;
    o.depth = device_depth_of(view_depth);
    // The hair is rigid to the head: this pixel's point a frame ago.
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 far_point = mul(inv_view_proj, float4(ndc, o.depth, 1.0f));
    float3 world = far_point.xyz / far_point.w;
    if (planes.w > 1.5f) { // several grooms: only the one this point belongs to
        float3 local = mul(world_to_bind, float4(world, 1.0f)).xyz;
        if (any(local < bounds_min.xyz - 0.01f) || any(local > bounds_min.xyz + bounds_step.xyz * 2097151.0f + 0.01f)) discard;
    }
    float4 prev = mul(prev_view_proj, mul(world_to_prev, float4(world, 1.0f)));
    float2 prev_ndc = prev.xy / max(abs(prev.w), 1e-6f);
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);
    o.velocity = uv - screen.zw / screen.xy - prev_uv;
    return o;
}
