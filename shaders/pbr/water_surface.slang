#include "../common/pbr.slang"
#include "../common/depth.slang"
#include "../common/water_common.slang"
#include "../clouds/cloud_common.slang"

// ECR-G05/G06 ocean surface: an infinite camera-centered geometry clipmap displaced by
// sample_waves(), drawn over hdr_lit with depth test and depth write (horizon water keeps its depth
// through sky/fog/TAA). It reads snapshots of the opaque depth and hdr_lit for depth-based optics
// (vertical-depth Beer-Lambert + in-scattering), refraction, shoreline/crest foam and reflections.

[[vk::binding(0, 0)]]
cbuffer WaterConstants {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 camera_pos_near;   // xyz: camera, w: near
    float4 sun_dir_far;       // xyz: toward the sun, w: far
    float4 sun_radiance_time; // rgb: sun radiance, w: wave clock (s)
    float4 screen;            // xy: 1 / resolution, z: prefilter max mip, w: flags (asuint)
    float4 grid;              // xy: clipmap local origin (world XZ), z: sea level, w: horizon push (m)
    float4 grid_lod;          // xy: camera in clipmap local XZ, zw: morph start/end (cells)
    float4 outer_square;      // coarsest level square: local min xy, max zw
    float4 absorption;        // rgb: sigma (1/m), w: max depth (m)
    float4 scatter;           // rgb: in-scatter color * strength, w: edge fade (m)
    float4 foam_params;       // x: shore depth, y: shore intensity, z: crest threshold, w: crest intensity
    float4 shore;             // xy: shore wave vector, z: omega * t, w: last clipmap level
    float4 reflection;        // x: 0 IBL / 1 SSR, y: strength, z: frame index, w: refraction cap (m)
    float4 fft;               // xyz: cascade lengths (m), w: 1 = FFT waves
    float4 fft_params;        // x: choppiness lambda, yzw: longest wave per cascade (m)
    float4 waves[16];         // Gerstner: (dir.xz, k, A), (omega, phase, Q, 0)
};

struct WaterPatch {
    float4 origin_cell_level; // xy: local min corner (m), z: cell (m), w: level
    uint4 quads;
};

[[vk::binding(1, 0)]] StructuredBuffer<WaterPatch> g_water_patches;
[[vk::binding(2, 0)]] Texture2D<float> g_depth_snapshot;     // opaque depth (before the water)
[[vk::binding(3, 0)]] Texture2D<float4> g_scene_color;       // opaque hdr_lit snapshot
[[vk::binding(4, 0)]] TextureCube<float4> g_prefilter_cubemap;
[[vk::binding(5, 0)]] TextureCube<float4> g_irradiance_cubemap;
[[vk::binding(6, 0)]] Texture2D<float4> g_foam_tex;
[[vk::binding(7, 0)]] Texture2D<float4> g_detail_normal_tex;
[[vk::binding(8, 0)]] Texture2DArray<float4> g_fft_disp;     // per cascade: Dx, Dy, Dz, Dxz
[[vk::binding(9, 0)]] Texture2DArray<float4> g_fft_slope;    // per cascade: dh/dx, dh/dz, Dxx, Dzz
[[vk::binding(10, 0)]] SamplerState g_linear_repeat;
[[vk::binding(11, 0)]] SamplerState g_linear_clamp;
[[vk::binding(12, 0)]] SamplerState g_point_clamp;
// ECR-G07 cloud shadow on the sun term (params.w == 0: off).
[[vk::binding(13, 0)]]
cbuffer CloudShadowConstants {
    float4 cloud_shadow_params;
    float4 cloud_shadow_base; // x: cloud base (m)
};
[[vk::binding(14, 0)]] Texture2D<float> g_cloud_shadow;

static const uint kFlagIbl = 1u;
static const uint kFlagFoamTex = 2u;
static const uint kFlagDetailNormal = 4u;

uint water_flags() { return asuint(screen.w); }

// FFT cascades: tiles repeating every fft.xyz meters; a cascade fades out once its longest wave
// (fft_params.yzw) gets shorter than 4 x fade_cell, exactly like a Gerstner wave of that length.
WaveSample fft_sample(float2 xz, float fade_cell) {
    float4 disp = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 slope = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll]
    for (uint c = 0; c < 3; ++c) {
        float tile = c == 0u ? fft.x : (c == 1u ? fft.y : fft.z);
        float longest = c == 0u ? fft_params.y : (c == 1u ? fft_params.z : fft_params.w);
        float fade = fade_cell > 0.0f ? saturate(longest / (4.0f * fade_cell) - 1.0f) : 1.0f;
        float3 uvw = float3(xz / tile, float(c));
        disp += g_fft_disp.SampleLevel(g_linear_repeat, uvw, 0.0f) * fade;
        slope += g_fft_slope.SampleLevel(g_linear_repeat, uvw, 0.0f) * fade;
    }
    float lambda = fft_params.x;
    float jxx = 1.0f + lambda * slope.z;
    float jzz = 1.0f + lambda * slope.w;
    float jxz = lambda * disp.w;
    WaveSample ws;
    ws.displacement = float3(lambda * disp.x, disp.y, lambda * disp.z);
    ws.normal = normalize(cross(float3(jxz, slope.y, jzz), float3(jxx, slope.x, jxz)));
    ws.jacobian = jxx * jzz - jxz * jxz;
    ws.slope_div = 0.0f; // ponytail: no FFT Laplacian yet; add a channel if FFT caustics need it
    return ws;
}

// The only wave entry point: Gerstner, or the FFT cascades when fft.w == 1 (same bindings/PSO).
WaveSample sample_waves(float2 xz, float t, float fade_cell) {
    if (fft.w > 0.5f) {
        return fft_sample(xz, fade_cell);
    }
    return gerstner_sample(waves, xz, t, fade_cell);
}

struct WaterVertexOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0; // displaced
    float2 base_xz : TEXCOORD1;   // undisplaced world XZ
};

[shader("vertex")]
WaterVertexOutput vs_main(float2 grid_vertex : TEXCOORD0, uint instance_id : SV_InstanceID) {
    WaterPatch patch = g_water_patches[instance_id];
    float cell = patch.origin_cell_level.z;
    // Same exact integer-grid morph as the terrain clipmap (terrain_common.slang).
    float2 g = round(patch.origin_cell_level.xy / cell) + min(grid_vertex, float2(patch.quads.xy));
    float2 p = g * cell;
    float2 d2 = abs(p - grid_lod.xy);
    float alpha = saturate((max(d2.x, d2.y) - grid_lod.z * cell) / ((grid_lod.w - grid_lod.z) * cell));
    float2 odd = g - 2.0f * floor(g * 0.5f);
    p = (g - odd * alpha) * cell;
    // Continuous across levels: a fully morphed vertex fades like the next (2x) level.
    float fade_cell = cell * (1.0f + alpha);
    if (patch.origin_cell_level.w >= shore.w - 0.5f) {
        // Outer edge of the coarsest level: skirt out toward the horizon (flat, no waves).
        float eps = 1e-3f * cell;
        float2 lo = float2(p <= outer_square.xy + eps);
        float2 hi = float2(p >= outer_square.zw - eps);
        if (any(lo + hi > 0.0f)) {
            p += (hi - lo) * grid.w;
            fade_cell = 1e6f;
        }
    }
    float2 xz = grid.xy + p;
    WaveSample ws = sample_waves(xz, sun_radiance_time.w, fade_cell);
    float3 world = float3(xz.x, grid.z, xz.y) + ws.displacement;
    WaterVertexOutput output;
    output.position = mul(view_proj, float4(world, 1.0f));
    output.world_pos = world;
    output.base_xz = xz;
    return output;
}

float2 world_to_uv(float3 p, out bool on_screen) {
    float4 clip = mul(view_proj, float4(p, 1.0f));
    float2 ndc = clip.xy / max(abs(clip.w), 1e-6f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    on_screen = clip.w > 1e-4f && all(uv > 0.0f) && all(uv < 1.0f);
    return uv;
}

float3 uv_depth_to_world(float2 uv, float d) {
    float4 wp = mul(inv_view_proj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, d, 1.0f));
    return wp.xyz / wp.w;
}

float linear_view_depth(float d) {
    return linearize_scene_depth(d, camera_pos_near.w, sun_dir_far.w, 1e-6f);
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

float value_noise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x),
                u.y);
}

// Static foam breakup pattern (time independent, so shore foam repeats exactly every swell period).
float foam_pattern(float2 xz) {
    if ((water_flags() & kFlagFoamTex) != 0u) {
        return g_foam_tex.Sample(g_linear_repeat, xz * 0.25f).r;
    }
    return saturate(0.65f * value_noise(xz * 1.7f) + 0.35f * value_noise(xz * 5.3f) + 0.15f);
}

float3 sky_reflection(float3 R) {
    if ((water_flags() & kFlagIbl) != 0u) {
        // Irradiance alpha: dynamic-sky specular scale (1 for baked IBL), see sky_sh.slang.
        float spec_scale = g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).a;
        return g_prefilter_cubemap.SampleLevel(g_linear_clamp, R, 0.06f * screen.z).rgb * spec_scale;
    }
    return lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), R.y * 0.5f + 0.5f);
}

// Interleaved gradient noise (Jimenez 2014), shifted per frame so TAA averages the SSR jitter.
float ign(float2 pixel, float frame) {
    pixel += 5.588238f * frame;
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

// Segment parameter where o + a * d leaves [0, 1] on one axis (o is inside).
float axis_exit(float o, float d) {
    return d > 1e-7f ? (1.0f - o) / d : (d < -1e-7f ? -o / d : 1e6f);
}

float2 clip_to_uv(float4 c) {
    float2 ndc = c.xy / c.w;
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}

static const int kSsrSteps = 48;
static const int kSsrRefine = 5;

// True when the ray sample (screen uv, linear depth) lies behind the opaque snapshot there.
bool ssr_behind(float2 uv, float ray_lin, out float scene_lin) {
    float d = g_depth_snapshot.SampleLevel(g_point_clamp, uv, 0.0f);
    scene_lin = is_far_depth(d) ? 1e30f : linear_view_depth(d);
    return ray_lin > scene_lin;
}

// Screen-space reflection against the opaque snapshot: perspective-correct DDA of 48 jittered steps
// clipped to the screen, then 5 binary refinements. Misses, off-screen rays and the screen border
// fade to the IBL prefilter (or the analytic sky).
float3 water_reflection(float3 P, float3 N, float3 R, float2 suv) {
    float3 sky = sky_reflection(R);
    if (reflection.x < 0.5f) {
        return sky;
    }
    float near_p = camera_pos_near.w;
    float4 c0 = mul(view_proj, float4(P, 1.0f));
    float4 dc = mul(view_proj, float4(R, 0.0f)); // clip-space change per meter along R
    float max_len = 0.25f * sun_dir_far.w;
    if (dc.w < 0.0f) {
        max_len = min(max_len, (c0.w - 2.0f * near_p) / -dc.w); // stay in front of the near plane
    }
    if (max_len <= 0.0f || c0.w <= near_p) {
        return sky;
    }
    float4 c1 = c0 + dc * max_len;
    float2 uv0 = clip_to_uv(c0);
    float2 uv1 = clip_to_uv(c1);
    float a_end = saturate(min(axis_exit(uv0.x, uv1.x - uv0.x), axis_exit(uv0.y, uv1.y - uv0.y)));
    if (a_end * length((uv1 - uv0) / screen.xy) < 1.0f) {
        return sky; // under one pixel of travel
    }
    // Screen-space parameter a: uv and 1/w interpolate linearly.
    float inv_w0 = 1.0f / c0.w;
    float inv_w1 = 1.0f / c1.w;
    float da = a_end / float(kSsrSteps);
    float jitter = ign(suv / screen.xy, reflection.z);
    float a_prev = 0.0f;
    float prev_lin = c0.w;
    float lo = 0.0f;
    float hi = -1.0f;
    for (int i = 0; i < kSsrSteps; ++i) {
        float a = (float(i) + jitter) * da;
        float ray_lin = 1.0f / lerp(inv_w0, inv_w1, a);
        float scene_lin;
        if (ssr_behind(lerp(uv0, uv1, a), ray_lin, scene_lin)) {
            // Thickness grows with distance and with the depth covered by this step.
            float thickness = max(0.25f, 0.03f * scene_lin) + abs(ray_lin - prev_lin);
            if (ray_lin - scene_lin < thickness) {
                lo = a_prev;
                hi = a;
                break;
            }
        }
        a_prev = a;
        prev_lin = ray_lin;
    }
    if (hi < 0.0f) {
        return sky;
    }
    for (int r = 0; r < kSsrRefine; ++r) {
        float mid = 0.5f * (lo + hi);
        float scene_lin;
        if (ssr_behind(lerp(uv0, uv1, mid), 1.0f / lerp(inv_w0, inv_w1, mid), scene_lin)) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    float2 hit_uv = lerp(uv0, uv1, hi);
    float2 border = min(hit_uv, 1.0f - hit_uv);
    float confidence = saturate(min(border.x, border.y) / 0.12f);
    float3 hit = g_scene_color.SampleLevel(g_linear_clamp, hit_uv, 0.0f).rgb;
    return lerp(sky, hit, confidence);
}

[shader("fragment")]
float4 fs_main(WaterVertexOutput input) : SV_Target0 {
    float2 suv = input.position.xy * screen.xy;
    float d_opaque = g_depth_snapshot.SampleLevel(g_point_clamp, suv, 0.0f);
    bool far_floor = is_far_depth(d_opaque);
    float t = sun_radiance_time.w;
    float3 P = input.world_pos;
    float3 V = normalize(camera_pos_near.xyz - P);
    float view_dist = length(camera_pos_near.xyz - P);

    // Per-pixel waves faded by the pixel footprint (anti-aliased normals toward the horizon).
    // fade_cell 0.5 px: waves fade between 2 and 4 pixels per wavelength (normal Nyquist).
    float footprint = 0.5f * max(length(fwidth(input.base_xz)), 1e-4f);
    WaveSample ws = sample_waves(input.base_xz, t, footprint);
    float3 N = ws.normal;
    if ((water_flags() & kFlagDetailNormal) != 0u) {
        float2 a = g_detail_normal_tex.Sample(g_linear_repeat, input.base_xz / 8.0f + t * float2(0.021f, 0.013f)).xy;
        float2 b = g_detail_normal_tex.Sample(g_linear_repeat, input.base_xz / 5.3f - t * float2(0.017f, 0.023f)).xy;
        float2 ripple = (a + b) * 2.0f - 2.0f;
        N = normalize(N + float3(ripple.x, 0.0f, ripple.y) * 0.25f * saturate(1.0f - view_dist / 250.0f));
    }
    if (dot(N, V) < 0.02f) {
        N = normalize(N + V * (0.02f - dot(N, V)));
    }
    float NdotV = saturate(dot(N, V));

    // Optics: vertical depth to the opaque floor and the view path through the water.
    float max_depth = absorption.w;
    float3 floor_pos = far_floor ? P - float3(0.0f, max_depth, 0.0f) : uv_depth_to_world(suv, d_opaque);
    float depth_v = far_floor ? max_depth : max(P.y - floor_pos.y, 0.0f);
    float path = far_floor ? max_depth : min(length(floor_pos - P), max_depth);

    // Refraction offset capped separately (reflection.w) from the absorption path.
    float3 refr_dir = refract(-V, N, 1.0f / 1.333f);
    if (dot(refr_dir, refr_dir) < 1e-6f) {
        refr_dir = -V;
    }
    bool on_screen = false;
    float2 refr_uv = world_to_uv(P + refr_dir * min(path, reflection.w), on_screen);
    if (!on_screen || depth_closer(g_depth_snapshot.SampleLevel(g_point_clamp, refr_uv, 0.0f), input.position.z)) {
        refr_uv = suv;
    }
    float3 background = far_floor ? float3(0.0f, 0.0f, 0.0f) : g_scene_color.SampleLevel(g_linear_clamp, refr_uv, 0.0f).rgb;

    float3 L = normalize(sun_dir_far.xyz);
    float3 sun = sun_radiance_time.rgb *
                 sample_cloud_shadow(g_cloud_shadow, g_linear_clamp, cloud_shadow_params, cloud_shadow_base.x, P, L);
    bool has_ibl = (water_flags() & kFlagIbl) != 0u;
    float3 ambient = has_ibl ? g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).rgb
                             : float3(0.12f, 0.15f, 0.2f);
    float3 light_in = ambient + sun * saturate(L.y) / PI;
    // Open ocean (no floor): infinitely deep, so only the in-scattered body color remains.
    float3 extinction = far_floor ? float3(0.0f, 0.0f, 0.0f) : exp(-absorption.rgb * path);
    float3 body = background * extinction + scatter.rgb * (1.0f - extinction) * light_in;
    // Crest subsurface glow: sun shining through thin wave tops toward the viewer.
    float crest = saturate(ws.displacement.y / max(waves[0].w + waves[2].w, 1e-3f) * 0.5f + 0.5f);
    body += scatter.rgb * sun * pow(saturate(dot(V, -normalize(L + N * 0.6f))), 4.0f) * crest * 0.5f;

    // Foam: phase-locked shoreline run-up + Jacobian crest foam.
    float foam = 0.0f;
    float pattern = foam_pattern(input.base_xz);
    float shore_depth = foam_params.x;
    if (!far_floor && shore_depth > 0.0f && depth_v < shore_depth) {
        float run = shore_runup(shore_phase(input.base_xz, shore.xy, shore.z));
        float line = shore_depth * (1.0f - run);
        float front = saturate(1.0f - abs(depth_v - line) / (0.2f * shore_depth));
        float tail = depth_v > line ? 0.6f * exp(-(depth_v - line) / (0.3f * shore_depth)) : 0.0f;
        float edge = 1.0f - smoothstep(0.0f, 0.12f * shore_depth, depth_v);
        float band = 1.0f - smoothstep(0.75f * shore_depth, shore_depth, depth_v);
        foam = saturate((max(front, tail) * pattern + edge) * band) * foam_params.y;
    }
    float crest_foam = (1.0f - smoothstep(foam_params.z, foam_params.z + 0.5f, ws.jacobian)) * foam_params.w;
    foam = saturate(foam + crest_foam * lerp(0.5f, 1.0f, pattern));

    // Reflection (SSR with IBL fallback, or IBL only) + sun glints.
    float3 F = fresnel_schlick(NdotV, float3(0.02f, 0.02f, 0.02f));
    float3 R = reflect(-V, N);
    float3 refl = water_reflection(P, N, R, suv) * reflection.y;
    float roughness = 0.06f;
    float NdotL = saturate(dot(N, L));
    float3 hv = V + L;
    float3 H = hv * rsqrt(max(dot(hv, hv), 1e-8f));
    float3 sun_spec = distribution_ggx(N, H, roughness) * geometry_smith(N, V, L, roughness) *
                      fresnel_schlick(saturate(dot(H, V)), float3(0.02f, 0.02f, 0.02f)) /
                      (4.0f * max(NdotV, 1e-4f) * NdotL + 1e-4f) * sun * NdotL;
    float3 color = (1.0f - F) * body + F * refl + sun_spec;
    float3 foam_lit = 0.9f * (ambient + sun * NdotL / PI);
    color = lerp(color, foam_lit, foam);

    // Shoreline edge: blend into the unrefracted opaque scene over edge_fade meters of depth.
    float edge_alpha = far_floor ? 1.0f : saturate(depth_v / max(scatter.w, 1e-4f));
    float3 straight = g_scene_color.SampleLevel(g_linear_clamp, suv, 0.0f).rgb;
    color = lerp(straight, color, max(edge_alpha, foam));
    color = clamp(color, float3(0.0f, 0.0f, 0.0f), float3(60000.0f, 60000.0f, 60000.0f));
    return float4(color, 1.0f);
}
