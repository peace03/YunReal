// Stage 2.5 grass blades into the G-Buffer: the vertex shader builds each blade from SV_VertexID
// (rings of two vertices along a cubic Bezier + a tip) bent by the world gust field (large swell
// travelling along the wind + fine flutter) and the interaction RT; normals come from the curve
// derivative, rounded across the width and blended toward the terrain normal. Opaque: no alpha
// test. The root inherits the terrain albedo (ground blend) and AO (albedo.a = material AO).
#include "grass_common.slang"

[[vk::binding(0, 0)]] ConstantBuffer<GrassConstants> g;
[[vk::binding(1, 0)]] StructuredBuffer<GrassBlade> g_blades;
[[vk::binding(2, 0)]] Texture2D<float4> g_interaction;

struct GrassDraw {
    uint4 info; // x: first blade, y: segments
};
[[vk::binding(3, 0)]] ConstantBuffer<GrassDraw> g_draw;

struct GrassVertexOutput {
    float4 position : SV_Position;
    float3 normal : NORMAL;       // shading normal (front side)
    float3 face_normal : TEXCOORD0; // unrounded blade normal (front side)
    float3 world_pos : TEXCOORD1;
    float4 cur_clip : TEXCOORD2;
    float4 prev_clip : TEXCOORD3;
    nointerpolation float4 ground : TEXCOORD4; // rgb ground albedo (linear), a: distance ground mix
    nointerpolation float4 tint : TEXCOORD5;   // x: value, y: hue, z: macro colour weight
    float t : TEXCOORD6;
    nointerpolation float3 ground_normal : TEXCOORD7;
};

struct GrassFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4;
};

struct GrassLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

// Horizontal push (in blade heights) of the wind at a root: the gust noise of the foliage wind
// field scales a swell travelling along the wind and a fine flutter.
float2 wind_push(FoliageWind w, float3 root, float phase) {
    float strength = w.dir_strength.z;
    if (strength <= 0.0f || g.rules.w <= 0.0f) {
        return float2(0.0f, 0.0f);
    }
    float n = grass_value_noise((root.xz - w.offset_time.xy) / w.offset_time.w, 0u); // = foliage_value_noise
    float s = strength * max(1.0f + w.dir_strength.w * (2.0f * n - 1.0f), 0.0f) * g.rules.w;
    float t = w.offset_time.z;
    float2 dir = w.dir_strength.xy;
    float along = dot(root.xz, dir);
    float swell = 0.22f + 0.16f * sin(0.55f * along - 2.1f * t + phase * 0.6f);
    float flutter = 0.05f * sin(7.3f * t + phase * kGrassTwoPi) + 0.03f * sin(12.9f * t + phase * 17.0f);
    float2 side = float2(-dir.y, dir.x);
    float2 push = dir * (s * (swell + flutter)) + side * (s * 0.04f * sin(5.1f * t + phase * 11.0f));
    float len = length(push);
    return len > 1.3f ? push * (1.3f / len) : push;
}

float2 interaction_push(float3 root) {
    int2 cell = int2(floor(root.xz / kGrassRtTexel));
    int r = int(kGrassRtRes);
    if (any(cell < g.rt_window.xy) || any(cell >= g.rt_window.xy + r)) {
        return float2(0.0f, 0.0f);
    }
    return g_interaction.Load(int3(grass_rt_texel(cell), 0)).xy;
}

void blade_frame(GrassBlade b, float2 push, uint vid, uint segs, out float3 pos, out float3 nrm, out float3 face,
                 out float t) {
    float yaw = float(b.yaw_lean & 0xFFFFu) * (kGrassTwoPi / 65535.0f);
    float lean = float((b.yaw_lean >> 16u) & 255u) * (0.9f / 255.0f);
    float2 facing = float2(cos(yaw), sin(yaw));
    float3 p0, p1, p2, p3;
    grass_blade_curve(b.root, b.height, facing, lean, g.blade0.w, push, p0, p1, p2, p3);
    uint ring = vid >> 1u;
    bool tip = vid >= 2u * segs;
    t = tip ? 1.0f : float(ring) / float(segs);
    float side = tip ? 0.0f : ((vid & 1u) != 0u ? 1.0f : -1.0f);
    float3 c = grass_bezier(p0, p1, p2, p3, t);
    float3 T = grass_bezier_tangent(p0, p1, p2, p3, t);
    float3 R = float3(-facing.y, 0.0f, facing.x);
    float w = b.width * pow(max(1.0f - t, 0.0f), g.shape.x);
    pos = c + R * (side * 0.5f * w);
    face = normalize(cross(T, R));
    nrm = normalize(face + R * (side * 0.55f));
}

[shader("vertex")]
GrassVertexOutput vs_main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    GrassBlade b = g_blades[g_draw.info.x + iid];
    uint segs = max(g_draw.info.y, 1u);
    float phase = float(b.yaw_lean >> 24u) / 255.0f;
    float2 inter = interaction_push(b.root) * 1.4f;
    float3 pos, nrm, face, prev_pos, prev_nrm, prev_face;
    float t;
    blade_frame(b, wind_push(g.wind, b.root, phase) + inter, vid, segs, pos, nrm, face, t);
    blade_frame(b, wind_push(g.prev_wind, b.root, phase) + inter, vid, segs, prev_pos, prev_nrm, prev_face, t);

    GrassVertexOutput o;
    o.cur_clip = mul(g.view_proj, float4(pos, 1.0f));
    o.prev_clip = mul(g.prev_view_proj, float4(prev_pos, 1.0f));
    o.position = o.cur_clip;
    o.normal = nrm;
    o.face_normal = face;
    o.world_pos = pos;
    float4 gr = grass_unpack_unorm4(b.ground);
    o.ground = float4(gr.rgb * gr.rgb, gr.a);
    float4 nt = grass_unpack_unorm4(b.normal_tint);
    float2 nxz = nt.xy * 2.0f - 1.0f;
    o.ground_normal = normalize(float3(nxz.x, sqrt(saturate(1.0f - dot(nxz, nxz))), nxz.y));
    float macro = 0.0f;
    if (g.macro_color.w > 0.0f) { // mirror: grass::macro_weight
        float n = 0.7f * grass_value_noise(b.root.xz / g.shape.w, g.info.x * 7u + 37u) +
                  0.3f * grass_value_noise(b.root.xz / (g.shape.w * 0.31f), g.info.x * 7u + 41u);
        macro = g.macro_color.w * grass_smoothstep(0.32f, 0.68f, n);
    }
    o.tint = float4(nt.z, nt.w, macro, 0.0f);
    o.t = t;
    return o;
}

float2 grass_velocity(float4 cur_clip, float4 prev_clip) {
    float2 cur_ndc = cur_clip.xy / max(abs(cur_clip.w), 1e-6f);
    float2 prev_ndc = prev_clip.xy / max(abs(prev_clip.w), 1e-6f);
    float2 cur_uv = float2(cur_ndc.x * 0.5f + 0.5f, 0.5f - cur_ndc.y * 0.5f) - g.jitter_inv_res.xy * g.jitter_inv_res.zw;
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);
    return cur_uv - prev_uv;
}

GrassFragmentOutput shade_grass(GrassVertexOutput input) {
    float3 V = normalize(g.camera_pos.xyz - input.world_pos);
    float3 N = normalize(input.normal);
    // A thin blade is seen from the side its face points to: flip both normals toward the viewer.
    if (dot(input.face_normal, V) < 0.0f) {
        N = -N;
    }
    float gmix = input.ground.a;
    float t = saturate(input.t);
    N = normalize(lerp(N, input.ground_normal, saturate(0.25f + 0.75f * gmix)));

    float cv = saturate(g.base_color.w);
    float3 root = input.ground.rgb;
    if (g.root_color.w < 1.0f) {
        root = lerp(g.root_color.rgb, root, g.root_color.w);
    }
    float3 blade = lerp(g.base_color.rgb, g.tip_color.rgb, pow(t, 1.5f));
    blade *= 1.0f + cv * (input.tint.x - 0.5f);
    blade = lerp(blade, float3(0.34f, 0.30f, 0.12f) * (0.5f + 0.5f * t), cv * 0.5f * input.tint.y * input.tint.y);
    if (input.tint.z > 0.0f) {
        // Patches keep the root-to-tip gradient: the macro colour replaces the hue, not the shading.
        blade = lerp(blade, g.macro_color.rgb * (0.7f + 0.9f * t), input.tint.z);
    }
    float back = 0.0f;
    if (g.backlight.w > 0.0f) {
        // Seen against the sun the blade shows transmitted light: raise its translucency and shift
        // its albedo to the transmitted colour. The shadowed deferred sun term does the lighting.
        float lobe = saturate(dot(-V, g.to_sun.xyz));
        back = g.backlight.w * lobe * lobe * (0.35f + 0.65f * t);
        blade = lerp(blade, g.backlight.rgb, saturate(0.6f * back));
    }
    float rootw = grass_smoothstep(0.0f, max(g.blade1.y, 1e-3f), t);
    float3 albedo = lerp(root, blade, rootw);
    albedo = lerp(albedo, input.ground.rgb, gmix);
    float ao = lerp(saturate(g.blade1.z), 1.0f, grass_smoothstep(0.0f, 0.6f, t));
    albedo *= lerp(sqrt(saturate(g.blade1.z)), 1.0f, grass_smoothstep(0.0f, 0.5f, t));

    GrassFragmentOutput o;
    o.albedo = float4(saturate(albedo), lerp(ao, 1.0f, gmix));
    o.normal = float4(N, 1.0f);
    o.roughness_metallic = float4(0.0f, clamp(g.blade1.w, 0.04f, 1.0f), 0.0f,
                                  1.0f - saturate(g.tip_color.w * (1.0f + back) * (1.0f - gmix) * rootw));
    o.velocity = grass_velocity(input.cur_clip, input.prev_clip);
    o.emissive = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return o;
}

[shader("fragment")]
GrassFragmentOutput fs_main(GrassVertexOutput input) {
    return shade_grass(input);
}

[shader("fragment")]
GrassLegacyFragmentOutput fs_main_legacy(GrassVertexOutput input) {
    GrassFragmentOutput full = shade_grass(input);
    GrassLegacyFragmentOutput o;
    o.albedo = full.albedo;
    o.normal = full.normal;
    o.roughness_metallic = full.roughness_metallic;
    o.velocity = full.velocity;
    return o;
}
