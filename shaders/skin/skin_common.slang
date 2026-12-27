#ifndef YUNREAL_SKIN_COMMON_SLANG
#define YUNREAL_SKIN_COMMON_SLANG
// Phase J-3 skin and eyes (render::SkinShading): constants, frame lights and shared BRDF parts.
#include "../common/pbr.slang"
#include "../common/depth.slang"

static const uint kMaxSkinLights = 6;

[[vk::binding(0, 0)]]
cbuffer SkinConstants {
    float4x4 view_proj;
    float4x4 model;
    float4x4 light_view_proj[4];
    float4 csm_splits;
    float4 csm_params;        // x cascades (0 = none), y shadow texel uv, z light count, w prefilter max mip
    float4 light_pos[6];      // w 0: xyz direction to the light, 1: position
    float4 light_color[6];    // w window radius (m)
    float4 camera;            // xyz shading eye, w IBL intensity
    float4 forward;           // xyz view direction
    float4 screen;            // xy resolution, z frame & 63, w 1 = orthographic
    float4 planes;            // xyz camera position
    float4 tone;              // rgb reflectance, w map strength
    float4 lips;              // rgb, w strength
    float4 surface;           // x roughness, y gray map contrast, z bump, w oil
    float4 detail;            // x tiles per metre, y blotches, z redness, w normal reflectance
    float4 scatter;           // x strength, y transmission, z width, w lash line
    float4 brow;              // rgb, w strength
    float4 head;              // xyz head joint, w head height (0 = no face)
    float4 mouth;             // xyz, w half width
    float4 nose;
    float4 chin;
    float4 eye[2];            // xyz opening centre, w half width (0 = none)
    float4 lid_upper[2];      // margin y(dx) = x + y dx + z dx^2
    float4 lid_lower[2];
    float4 ball[2];           // xyz, w radius
    float4 iris;              // rgb, w radius (m)
    float4 iris_inner;        // rgb, w pupil share
    float4 sclera;            // rgb, w veins
    float4 eye_look;          // x roughness, y lid shadow, z seed, w lash shade
    float4 gaze;              // x yaw, y pitch (rad)
    // Phase J-3b.
    float4 fold_left;         // +x half of the face: forehead, glabella, eye corner, nasolabial 0 .. 1
    float4 fold_right;
    float4 fold;              // x strength, y share steered by compression / stretch
    // Phase J-4 (SKIN_PORTRAIT).
    float4 flush;             // rgb colour of the blood zones, w strength
    float4 lid_paint;         // x tint, y crease height (m), z crease shade, w limbal ring
    float4 lip_paint;         // x gradient, y lines, z gloss, w brow tint
    float4 wet;               // x catchlight, y tear line, z drop of the brow tail, w rise of its outer end (m)
    float4 brow_line[2];      // x inner end, y outer end (dx, m), z height, w half thickness
    float4 brow_shape;        // rgb colour, w arch (m)
    float4 lid_heights[16];   // per eye 0 .. 3 upper, 4 .. 7 lower: 16 heights from corner to corner
    float4 scalp;             // Phase J-4b: x shade of the hair roots, y head joint to crown (m), z skull axis z, w hairline shift; teeth: y how far the lips part
};

struct SkinBind {
    float4 position_thickness;
    float3 normal;
    uint folds; // rgba8 wrinkle regions
};
[[vk::binding(1, 0)]] StructuredBuffer<SkinBind> g_bind;
[[vk::binding(2, 0)]] Texture2D<float4> g_color_map;
[[vk::binding(3, 0)]] Texture2D<float4> g_gray_map;
[[vk::binding(4, 0)]] Texture2D<float4> g_normal_map;
[[vk::binding(5, 0)]] Texture2D<float4> g_gtao;
[[vk::binding(6, 0)]] TextureCube<float4> g_irradiance;
[[vk::binding(7, 0)]] TextureCube<float4> g_prefilter;
[[vk::binding(8, 0)]] Texture2D<float2> g_brdf_lut;
[[vk::binding(9, 0)]] Texture2DArray<float> g_csm;
[[vk::binding(10, 0)]] SamplerState g_clamp;
[[vk::binding(11, 0)]] SamplerState g_repeat;
[[vk::binding(12, 0)]] SamplerComparisonState g_shadow_cmp;

struct SurfaceInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    uint vertex : SV_VulkanVertexID;
};
struct SurfaceOutput {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : NORMAL;
    float4 bind : TEXCOORD1;        // xyz bind position, w thickness (m)
    float3 bind_normal : TEXCOORD2;
#ifdef SKIN_WRINKLES
    float4 folds : TEXCOORD3;       // regions x weight
    float2 tension : TEXCOORD4;     // compression, stretch
#endif
};
struct SkinTargets {
    float4 diffuse : SV_Target0;    // rgb diffuse light x sqrt(albedo), a view depth (skin) or -view depth (eyes)
    float4 specular : SV_Target1;
    float4 albedo : SV_Target2;     // rgb sqrt(albedo) still to be multiplied on, a 1
};

float hash21(float2 p) {
    float3 q = frac(float3(p.xyx) * 0.1031f);
    q += dot(q, q.yzx + 33.33f);
    return frac((q.x + q.y) * q.z);
}
float hash31(float3 p) {
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}
float noise3(float3 p) {
    float3 i = floor(p);
    float3 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    float4 a = float4(hash31(i), hash31(i + float3(1, 0, 0)), hash31(i + float3(0, 1, 0)), hash31(i + float3(1, 1, 0)));
    float4 b = float4(hash31(i + float3(0, 0, 1)), hash31(i + float3(1, 0, 1)), hash31(i + float3(0, 1, 1)), hash31(i + float3(1, 1, 1)));
    float4 c = lerp(a, b, f.z);
    float2 d = lerp(c.xz, c.yw, f.x);
    return lerp(d.x, d.y, f.y);
}

float frame_noise(float2 pixel) {
    float2 p = pixel + 5.588238f * screen.z;
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

// Sun visibility at `world` (already offset by the caller): 12 rotated taps on the nearest cascade that covers it.
float sun_shadow(float3 world, float3 n, float ndl, float spin) {
    uint count = uint(csm_params.x);
    if (count == 0u) return 1.0f;
    float depth = dot(world - planes.xyz, forward.xyz);
    uint c = count - 1u;
    [unroll] for (uint i = 0; i < 3u; ++i) {
        if (i + 1u < count && depth <= csm_splits[i]) c = min(c, i);
    }
    float uv_per_m = max(0.5f * length(light_view_proj[c][0].xyz), 1e-6f);
    float z_per_m = max(length(light_view_proj[c][2].xyz), 1e-6f);
    float texel = csm_params.y / uv_per_m;
    float sin_l = sqrt(saturate(1.0f - ndl * ndl));
    float4 sc = mul(light_view_proj[c], float4(world + n * texel * (1.0f + 2.0f * sin_l), 1.0f));
    float3 ndc = sc.xyz / max(abs(sc.w), 1e-6f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    if (any(uv <= 0.001f) || any(uv >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f) return 1.0f;
    float bias = z_per_m * texel * (0.5f + 0.75f * min(sin_l / max(ndl, 0.05f), 2.0f));
    float lit = 0.0f;
    [unroll] for (uint k = 0; k < 12u; ++k) {
        float r = sqrt((float(k) + 0.5f) / 12.0f) * 2.2f * csm_params.y;
        float a = float(k) * 2.39996323f + spin;
        lit += g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + r * float2(cos(a), sin(a)), float(c)), saturate(ndc.z - bias));
    }
    return lit / 12.0f;
}

struct LightSample {
    float3 dir;
    float3 energy; // irradiance on a surface facing it
    bool sun;
};
LightSample get_light(uint i, float3 world) {
    LightSample s;
    s.sun = light_pos[i].w < 0.5f;
    s.dir = light_pos[i].xyz;
    s.energy = light_color[i].rgb;
    if (!s.sun) {
        float3 to = light_pos[i].xyz - world;
        float d2 = dot(to, to);
        float ratio = sqrt(d2) / max(light_color[i].w, 0.05f);
        float window = saturate(1.0f - ratio * ratio * ratio * ratio);
        s.energy *= window * window / (d2 + 1.0f); // as deferred_lighting
        s.dir = to / sqrt(max(d2, 1e-8f));
    }
    return s;
}

float3 view_vector(float3 world) { return normalize(camera.xyz - world); }
float view_depth(float3 world) { return max(dot(world - planes.xyz, forward.xyz), 1e-3f); }

float ambient_occlusion(float2 pixel) { return saturate(g_gtao.SampleLevel(g_clamp, pixel / screen.xy, 0.0f).r); }

// Radiance of one GGX lobe per unit irradiance x N.L.
float ggx_lobe(float3 n, float3 v, float3 l, float rough) {
    float3 h = normalize(v + l);
    return distribution_ggx(n, h, rough) * geometry_smith(n, v, l, rough) / (4.0f * max(dot(n, v), 1e-3f) * max(dot(n, l), 1e-3f) + 1e-4f);
}
float schlick(float c, float f0) { return f0 + (1.0f - f0) * pow(saturate(1.0f - c), 5.0f); }

struct Paint {
    float3 albedo;
    float rough_scale;
    float bump_scale;
    float spec_scale;
    float hair; // painted hairs lie on the skin: their colour does not take part in the scattering
#ifdef SKIN_PORTRAIT
    float height; // extra relief (m)
#endif
};

float blob(float3 p, float3 c, float3 r) {
    float3 d = (p - c) / r;
    return exp(-dot(d, d));
}

float lid_y(float4 c, float dx) { return c.x + dx * (c.y + dx * c.z); }

// Height of a lid margin of eye k: the fitted parabola, or with SKIN_PORTRAIT the sampled margin.
float lid_margin(uint k, bool upper, float dx) {
#ifdef SKIN_PORTRAIT
    float x = clamp(dx / max(eye[k].w, 1e-4f) * 0.5f + 0.5f, 0.0f, 1.0f) * 15.0f;
    uint i = min(uint(x), 14u), base = k * 8u + (upper ? 0u : 4u);
    float a = lid_heights[base + i / 4u][i % 4u], b = lid_heights[base + (i + 1u) / 4u][(i + 1u) % 4u];
    return lerp(a, b, x - float(i));
#else
    return lid_y(upper ? lid_upper[k] : lid_lower[k], dx);
#endif
}
#endif
