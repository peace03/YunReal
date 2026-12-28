#include "../common/pbr.slang"
#include "../common/depth.slang"
#include "../clouds/cloud_common.slang"

// Interactive water splashes (water_splash.cpp): the tearing film a body throws up and its droplets,
// drawn over the water. Both refract a snapshot of the frame with the water in it. The film shading is
// adapted from dxu/wobble-fx realistic-water (sheets.mjs, spray.mjs; MIT, THIRD_PARTY_LICENSES.md), relit
// with this engine's sun, sky and exposure.

[[vk::binding(0, 0)]]
cbuffer SplashConstants {
    float4x4 view_proj;
    float4 camera_level; // xyz: camera, w: water level
    float4 to_sun;       // xyz: toward the sun, w: metres per pixel per metre of depth
    float4 sun_radiance; // rgb, w: flags (asuint)
    float4 screen;       // xy: 1 / resolution, z: prefilter max mip
    float4 sky_params;   // rgb: visible sky scale, w: IBL intensity
    float4 cam_right;
    float4 cam_up;
    float4 ripple;       // xy: ripple grid corner (world XZ), z: 1 / extent
    float4 cloud_shadow_params;
    float4 cloud_shadow_base;
};

// Two per film vertex (position, edge: 0 = torn; normal, stretch) or droplet (position, radius; velocity, age).
[[vk::binding(1, 0)]] StructuredBuffer<float4> g_items;
[[vk::binding(2, 0)]] Texture2D<float4> g_scene_color;
[[vk::binding(3, 0)]] TextureCube<float4> g_prefilter_cubemap;
[[vk::binding(4, 0)]] TextureCube<float4> g_irradiance_cubemap;
[[vk::binding(5, 0)]] Texture2D<float4> g_ripple;
[[vk::binding(6, 0)]] Texture2D<float> g_cloud_shadow;
[[vk::binding(7, 0)]] SamplerState g_linear_clamp;

static const uint kFlagIbl = 1u;
static const uint kFlagRipple = 2u;
static const uint kAround = 192u; // kSplashAround
static const uint kRows = 17u;    // kSplashRows

uint splash_flags() { return asuint(sun_radiance.w); }

float3 sky_light(float3 R) {
    if ((splash_flags() & kFlagIbl) != 0u) {
        float spec_scale = g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).a;
        return g_prefilter_cubemap.SampleLevel(g_linear_clamp, R, 0.12f * screen.z).rgb * spec_scale * sky_params.rgb;
    }
    return lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), R.y * 0.5f + 0.5f) * sky_params.rgb;
}

float3 ambient_light() {
    return (splash_flags() & kFlagIbl) != 0u
               ? g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).rgb * sky_params.w
               : float3(0.12f, 0.15f, 0.2f);
}

float3 sun_light(float3 P) {
    return sun_radiance.rgb * sample_cloud_shadow(g_cloud_shadow, g_linear_clamp, cloud_shadow_params, cloud_shadow_base.x, P, to_sun.xyz);
}

// The frame behind the point, shifted by `bend` (screen heights) along the view-space normal.
float3 behind(float2 pixel, float3 N, float bend) {
    float2 n = float2(dot(N, cam_right.xyz), -dot(N, cam_up.xyz));
    float2 uv = pixel * screen.xy - n * bend * float2(screen.x / screen.y, 1.0f);
    return g_scene_color.SampleLevel(g_linear_clamp, clamp(uv, 0.002f, 0.998f), 0.0f).rgb;
}

float3 sun_glint(float3 N, float3 V, float roughness, float3 sun) {
    float3 L = to_sun.xyz;
    float NdotL = saturate(dot(N, L));
    float NdotV = saturate(dot(N, V));
    float3 hv = V + L;
    float3 H = hv * rsqrt(max(dot(hv, hv), 1e-8f));
    return distribution_ggx(N, H, roughness) * geometry_smith(N, V, L, roughness) *
           fresnel_schlick(saturate(dot(H, V)), float3(0.02f, 0.02f, 0.02f)) / (4.0f * max(NdotV, 1e-4f) * NdotL + 1e-4f) * sun * NdotL;
}

// Sky above, the lit water below.
float3 mirrored(float3 R, float3 water) {
    return lerp(water, sky_light(R), smoothstep(-0.25f, 0.12f, R.y));
}

struct FilmOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 film : TEXCOORD2; // edge, stretch
};

[shader("vertex")]
FilmOutput vs_film(uint vid : SV_VertexID) {
    uint quad = vid / 6u;
    uint corner = vid % 6u;
    uint2 c = uint2(corner == 1u || corner == 4u || corner == 5u ? 1u : 0u, corner == 2u || corner == 3u || corner == 5u ? 1u : 0u);
    uint per_film = kAround * (kRows - 1u);
    uint film = quad / per_film;
    uint row = (quad % per_film) / kAround + c.y;
    uint col = ((quad % per_film) % kAround + c.x) % kAround;
    uint i = 2u * (film * kAround * kRows + row * kAround + col);
    float4 a = g_items[i];
    float4 b = g_items[i + 1u];
    float3 p = a.xyz;
    if ((splash_flags() & kFlagRipple) != 0u) {
        // The foot stands on the ring the hit pushed up.
        float2 uv = (p.xz - ripple.xy) * ripple.z;
        float foot = float(row) / float(kRows - 1u);
        if (all(uv > 0.0f) && all(uv < 1.0f)) {
            p.y += foot * foot * g_ripple.SampleLevel(g_linear_clamp, uv, 0.0f).x;
        }
    }
    FilmOutput o;
    o.position = mul(view_proj, float4(p, 1.0f));
    o.world_pos = p;
    o.normal = b.xyz;
    o.film = float2(a.w, b.w);
    return o;
}

[shader("fragment")]
float4 fs_film(FilmOutput input) : SV_Target0 {
    float edge = input.film.x;
    float2 g = float2(ddx(edge), -ddy(edge));
    float width = max(0.015f, abs(g.x) + abs(g.y));
    float pixel_m = max(length(ddx(input.world_pos)), length(ddy(input.world_pos)));
    if (edge <= 0.0f) {
        discard;
    }
    float3 V = normalize(camera_level.xyz - input.world_pos);
    float3 N = input.normal / max(length(input.normal), 0.002f);
    if (dot(N, V) < 0.0f) {
        N = -N;
    }
    // Surface tension rounds the wet edge of a tear and catches a thin bright line.
    float rim = 1.0f - smoothstep(0.025f, 0.30f + 1.08f * width, edge);
    float3 bevel = (cam_right.xyz * g.x + cam_up.xyz * g.y) / max(length(g), 1e-4f);
    float3 p = input.world_pos;
    float3 wrinkle = sin(p.yzx * 126.0f + p.zxy * 37.0f) + 0.53f * sin(p.zxy * 214.0f - p.xyz * 67.0f);
    N = normalize(N + 0.166f * saturate(1.5f - 100.0f * pixel_m) * wrinkle - 1.1f * rim * bevel);
    float f = saturate(abs(dot(N, V)));
    float3 R = reflect(-V, N);

    float3 sun = sun_light(p);
    float3 ambient = ambient_light();
    float bend = (0.038f + 0.052f * rim + 0.019f * (1.0f - f)) / (1.0f + 0.27f * input.film.y);
    float3 through = behind(input.position.xy, N, bend);
    float fresnel = 0.05f + 0.75f * pow(1.0f - f, 3.0f);
    float3 color = lerp(through * float3(0.93f, 1.0f, 1.0f), mirrored(R, through), saturate(fresnel + 0.15f * rim));
    // Bubbles and folds scatter light from both sides.
    float facing = abs(dot(N, to_sun.xyz));
    float3 milk = 0.8f * (ambient + sun * (0.35f + 0.65f * facing) / PI);
    color = lerp(color, milk, 0.10f + 0.34f * rim);
    color += min(sun_glint(N, V, 0.16f, sun), 12.0f);
    float alpha = lerp(0.58f, 0.93f, saturate(fresnel + rim)) * smoothstep(0.0f, 0.48f * width, edge);
    return float4(clamp(color, 0.0f, 60000.0f) * alpha, alpha);
}

struct DropOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0;
    float2 q : TEXCOORD1; // -1..1 across the drop
    nointerpolation float4 across : TEXCOORD2; // world axis of q.x, w: coverage of a widened drop
    nointerpolation float4 along : TEXCOORD3;  // world axis of q.y, w: radius in pixels
};

[shader("vertex")]
DropOutput vs_drop(uint vid : SV_VertexID) {
    uint corner = vid % 6u;
    float2 q = float2(corner == 1u || corner == 4u || corner == 5u ? 1.0f : -1.0f, corner == 2u || corner == 3u || corner == 5u ? 1.0f : -1.0f);
    float4 a = g_items[2u * (vid / 6u)];
    float4 b = g_items[2u * (vid / 6u) + 1u];
    float speed = length(b.xyz);
    float age = max(b.w, 0.0f);
    // A fresh ligament pulls itself into a nearly round drop.
    float stretch = 1.0f + 0.15f * speed + 1.48f * exp(-32.0f * age) + 0.08f * sin(64.0f * age + 5600.0f * a.w);
    float2 v = float2(dot(b.xyz, cam_right.xyz), dot(b.xyz, cam_up.xyz));
    float seen = length(v) / max(speed, 1e-4f);
    float2 axis = seen > 1e-3f ? normalize(v) : float2(0.0f, 1.0f);
    float w = a.w / sqrt(stretch);
    float l = lerp(w, a.w * stretch, seen);
    // Below a pixel the drop keeps its light but not its size.
    float pixel = to_sun.w * max(mul(view_proj, float4(a.xyz, 1.0f)).w, 1e-3f);
    float2 size = max(float2(w, l), 0.7f * pixel);
    float3 along = cam_right.xyz * axis.x + cam_up.xyz * axis.y;
    float3 across = cam_right.xyz * axis.y - cam_up.xyz * axis.x;
    DropOutput o;
    o.world_pos = a.xyz + across * (q.x * size.x) + along * (q.y * size.y);
    o.position = mul(view_proj, float4(o.world_pos, 1.0f));
    o.q = q;
    o.across = float4(across, b.w <= 0.0f ? 0.0f : saturate(w * l / (size.x * size.y)));
    o.along = float4(along, a.w / pixel);
    return o;
}

[shader("fragment")]
float4 fs_drop(DropOutput input) : SV_Target0 {
    float r2 = dot(input.q, input.q);
    if (r2 >= 1.0f || input.across.w <= 0.0f) {
        discard;
    }
    float3 V = normalize(camera_level.xyz - input.world_pos);
    float3 N = normalize(input.across.xyz * input.q.x + input.along.xyz * input.q.y + V * sqrt(1.0f - r2));
    float3 sun = sun_light(input.world_pos);
    float3 ambient = ambient_light();
    float f = saturate(dot(N, V));
    float3 R = reflect(-V, N);
    // A drop is a strong lens: it shows the scene upside down, and the sun behind it as a bright spot.
    float3 through = behind(input.position.xy, N, 0.021f);
    float3 inside = refract(-V, N, 1.0f / 1.333f);
    float3 far_side = N - 2.0f * dot(inside, N) * inside;
    float3 leaving = refract(inside, -far_side, 1.333f);
    float fresnel = 0.03f + 0.9f * pow(1.0f - f, 4.0f);
    float3 body = 0.85f * through + 0.25f * sky_light(float3(0.0f, 1.0f, 0.0f)) * smoothstep(0.2f, 0.82f, leaving.y);
    float3 color = lerp(body, mirrored(R, through), fresnel);
    color += min(sun_glint(N, V, 0.2f, sun), 8.0f) + 0.35f * sun * pow(saturate(dot(leaving, to_sun.xyz)), 20.0f);
    // Too small to resolve: the average of the above instead of one random spot on it.
    float3 average = 0.76f * through + 0.24f * (ambient + sun / PI);
    color = lerp(average, color, saturate(0.6f * (input.along.w - 1.0f)));
    float alpha = 0.88f * input.across.w * smoothstep(1.0f, 0.75f, r2);
    return float4(clamp(color, 0.0f, 60000.0f) * alpha, alpha);
}
