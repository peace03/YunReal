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
    float4 foam_mask;         // xy: mask uv (0, 0) world XZ, zw: 1 / extent (kFlagFoamMask)
    float4 bounds;            // world XZ rect: min xy, max zw (unbounded unless max > min)
    float4 disc;              // xy: disc center XZ, z: radius (0 = none), w: edge softness (m)
    float4 sky_params;        // rgb: visible sky scale (environment reflections), w: IBL intensity (ambient)
    float4 ocean_params;      // x: FFT detiling 0-1, y: shallow depth (m); 0 = off (unchanged output), z: SSR reach (m, 0 = far / 4),
                              // w: whitecap threshold shift (whitecaps_from_wind; 0 = off)
    float4 ripple;            // xy: ripple grid corner (world XZ), z: 1 / extent, w: cell (m) (kFlagRipple)
    float4 meniscus;          // x: strength (0 = off), y: width (m), z: metres per pixel per metre of depth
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
// Shore foam mask (R) over the first Terrain's splat UV; bindings 16-19 belong to WATER_RT_TRACE.
[[vk::binding(20, 0)]] Texture2D<float4> g_foam_mask;
// 2.5-B3 persistent crest foam: y = per-cascade Jacobian minimum relaxed toward 1 (water_fft_resolve).
[[vk::binding(21, 0)]] Texture2DArray<float4> g_fft_slope_div;
// Interactive ripples (water_ripple.slang): height (m), dh/dx, dh/dz around the camera.
[[vk::binding(22, 0)]] Texture2D<float4> g_ripple;
#if defined(WATER_PLANAR)
// G06 planar reflection: mirrored opaque radiance per screen pixel (water_planar.slang), a = 1 where
// a mirrored pixel landed.
[[vk::binding(15, 0)]] Texture2D<float4> g_planar_reflection;
#endif
#if defined(WATER_RT)
// G06 RT reflection for the SSR misses: radiance traced per screen pixel (cs_rt_trace), a = 1 on a hit.
[[vk::binding(15, 0)]] Texture2D<float4> g_rt_reflection;
#endif

static const uint kFlagIbl = 1u;
static const uint kFlagFoamTex = 2u;
static const uint kFlagDetailNormal = 4u;
static const uint kFlagFoamMask = 8u;
static const uint kFlagBounded = 16u;
static const uint kFlagFoamPersist = 32u;
static const uint kFlagRipple = 64u;

uint water_flags() { return asuint(screen.w); }

// Static world-space value noise in [0, 1] (FFT detiling and whitecap coverage).
float detile_hash(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

float detile_noise(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(detile_hash(i), detile_hash(i + float2(1.0f, 0.0f)), u.x),
                lerp(detile_hash(i + float2(0.0f, 1.0f)), detile_hash(i + float2(1.0f, 1.0f)), u.x), u.y);
}

// Detiling rotation of each cascade's second copy: (cos, sin) of 23, -31 and 17 degrees.
static const float2 kDetileRot[3] = { float2(0.920505f, 0.390731f), float2(0.857167f, -0.515038f),
                                      float2(0.956305f, 0.292372f) };

// FFT cascades: tiles repeating every fft.xyz meters; a cascade fades out once its longest wave
// (fft_params.yzw) gets shorter than 4 x fade_cell, exactly like a Gerstner wave of that length.
// Detiling (ocean_params.x > 0): each cascade blends, by world-space noise, with a copy of itself
// rotated by a few tens of degrees (a different, non-axis-aligned lattice, so the sum stops repeating
// every tile) and varies its amplitude; the blend is variance-preserving and the rotated copy's
// vectors and Jacobian tensor are rotated back to world axes.
WaveSample fft_sample(float2 xz, float fade_cell) {
    float4 disp = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 slope = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll]
    for (uint c = 0; c < 3; ++c) {
        float tile = c == 0u ? fft.x : (c == 1u ? fft.y : fft.z);
        float longest = c == 0u ? fft_params.y : (c == 1u ? fft_params.z : fft_params.w);
        float fade = fade_cell > 0.0f ? saturate(longest / (4.0f * fade_cell) - 1.0f) : 1.0f;
        float3 uvw = float3(xz / tile, float(c));
        float4 d0 = g_fft_disp.SampleLevel(g_linear_repeat, uvw, 0.0f);
        float4 s0 = g_fft_slope.SampleLevel(g_linear_repeat, uvw, 0.0f);
        if (ocean_params.x > 0.0f) {
            float2 q = xz / (tile * 1.37f) + float2(11.3f, 7.1f) * float(c + 1u);
            float b = ocean_params.x * smoothstep(0.3f, 0.7f, detile_noise(q));
            float2 r = kDetileRot[c];
            float2 rxz = float2(r.x * xz.x - r.y * xz.y, r.y * xz.x + r.x * xz.y);
            float3 uvw2 = float3(rxz / tile + float2(0.37f, 0.71f), float(c));
            float4 d1 = g_fft_disp.SampleLevel(g_linear_repeat, uvw2, 0.0f);
            float4 s1 = g_fft_slope.SampleLevel(g_linear_repeat, uvw2, 0.0f);
            float cc = r.x * r.x;
            float ss = r.y * r.y;
            float cs = r.x * r.y;
            float txx = s1.z * cc + 2.0f * d1.w * cs + s1.w * ss;
            float tzz = s1.z * ss - 2.0f * d1.w * cs + s1.w * cc;
            float txz = (s1.w - s1.z) * cs + d1.w * (cc - ss);
            d1 = float4(r.x * d1.x + r.y * d1.z, d1.y, -r.y * d1.x + r.x * d1.z, txz);
            s1 = float4(r.x * s1.x + r.y * s1.y, -r.y * s1.x + r.x * s1.y, txx, tzz);
            float amp = (1.0f + ocean_params.x * 0.3f * (2.0f * detile_noise(q * 0.53f + 19.1f) - 1.0f)) *
                        rsqrt((1.0f - b) * (1.0f - b) + b * b);
            d0 = lerp(d0, d1, b) * amp;
            s0 = lerp(s0, s1, b) * amp;
        }
        disp += d0 * fade;
        slope += s0 * fade;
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

// 2.5-B3 persistent Jacobian: the decayed Jacobian minimum of the two long cascades (the crests that
// break; the shortest cascade's foam is gone within a frame or two anyway), combined like the waves
// (same fades, same detiling blend; the determinant is rotation invariant, so no tensor rotation).
// The detiling copy is only fetched where it is blended in.
float fft_persistent_jacobian(float2 xz, float fade_cell) {
    float j = 1.0f;
    [unroll]
    for (uint c = 0; c < 2; ++c) {
        float tile = c == 0u ? fft.x : (c == 1u ? fft.y : fft.z);
        float longest = c == 0u ? fft_params.y : (c == 1u ? fft_params.z : fft_params.w);
        float fade = fade_cell > 0.0f ? saturate(longest / (4.0f * fade_cell) - 1.0f) : 1.0f;
        float p0 = g_fft_slope_div.SampleLevel(g_linear_repeat, float3(xz / tile, float(c)), 0.0f).y;
        float b = 0.0f;
        if (ocean_params.x > 0.0f) {
            float2 q = xz / (tile * 1.37f) + float2(11.3f, 7.1f) * float(c + 1u);
            b = ocean_params.x * smoothstep(0.3f, 0.7f, detile_noise(q));
        }
        if (b > 0.0f) {
            float2 r = kDetileRot[c];
            float2 rxz = float2(r.x * xz.x - r.y * xz.y, r.y * xz.x + r.x * xz.y);
            float p1 = g_fft_slope_div.SampleLevel(g_linear_repeat, float3(rxz / tile + float2(0.37f, 0.71f), float(c)), 0.0f).y;
            p0 = lerp(p0, p1, b);
        }
        j += (p0 - 1.0f) * fade;
    }
    return j;
}

// The only wave entry point: Gerstner, or the FFT cascades when fft.w == 1 (same bindings/PSO).
WaveSample sample_waves(float2 xz, float t, float fade_cell) {
    if (fft.w > 0.5f) {
        return fft_sample(xz, fade_cell);
    }
    return gerstner_sample(waves, xz, t, fade_cell);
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

// Shallow water (ocean_params.y > 0): wave amplitude 1 in water deeper than shallow_depth_m, down
// to 0.1 at the waterline (shore foam and the run-up take over there).
float shallow_factor(float depth) {
    return lerp(0.1f, 1.0f, smoothstep(0.0f, ocean_params.y, depth));
}

void attenuate_waves(inout WaveSample ws, float a) {
    ws.displacement *= a;
    ws.normal = normalize(float3(ws.normal.x * a, ws.normal.y, ws.normal.z * a));
    ws.jacobian = 1.0f + a * (ws.jacobian - 1.0f);
}

// Water depth under an undisplaced vertex from the opaque depth snapshot (screen space; vertices just
// off screen read the nearest border pixel so edge triangles do not jump). Ground in front of the
// water point that is low (below sea level + shallow depth: the beach) counts as dry shore; anything
// taller (rock, pier, character) only hides the water and leaves its waves alone.
float vertex_shallow_factor(float2 xz) {
    float3 p = float3(xz.x, grid.z, xz.y);
    bool on_screen = false;
    float2 uv = world_to_uv(p, on_screen);
    if (mul(view_proj, float4(p, 1.0f)).w <= camera_pos_near.w) {
        return 1.0f;
    }
    uv = clamp(uv, 0.5f * screen.xy, 1.0f - 0.5f * screen.xy);
    float d = g_depth_snapshot.SampleLevel(g_point_clamp, uv, 0.0f);
    if (is_far_depth(d)) {
        return 1.0f;
    }
    float3 f = uv_depth_to_world(uv, d);
    if (dot(f - p, p - camera_pos_near.xyz) < 0.0f && f.y > grid.z + ocean_params.y) {
        return 1.0f;
    }
    return shallow_factor(grid.z - f.y);
}

// Interactive ripple (height, dh/dx, dh/dz) at a displaced surface point; zero off the grid, whose
// border is already faded out. Read only with kFlagRipple.
float3 ripple_at(float2 xz) {
    float2 uv = (xz - ripple.xy) * ripple.z;
    if (any(uv < 0.0f) || any(uv > 1.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return g_ripple.SampleLevel(g_linear_clamp, uv, 0.0f).xyz;
}

// Tilts the wave normal by the ripple slope; ripples about 12 cells long fade like the other waves once
// they get shorter than the pixel footprint.
float3 ripple_normal(float3 N, float2 xz, float footprint) {
    float2 s = ripple_at(xz).yz * saturate(12.0f * ripple.w / (4.0f * footprint) - 1.0f);
    float ny = max(N.y, 0.05f);
    return normalize(float3(N.x - s.x * ny, N.y, N.z - s.y * ny));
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
    if ((water_flags() & kFlagBounded) != 0u) {
        // Lakes/pools: clamping the grid maps it exactly onto the rect/disc (outside cells collapse).
        xz = water_region_clamp(xz, bounds, disc);
    }
    WaveSample ws = sample_waves(xz, sun_radiance_time.w, fade_cell);
    if (ocean_params.y > 0.0f) {
        attenuate_waves(ws, vertex_shallow_factor(xz));
    }
    float3 world = float3(xz.x, grid.z, xz.y) + ws.displacement;
    if ((water_flags() & kFlagRipple) != 0u) {
        // Only patches fine enough to carry ripples move; coarser ones show them by their normals.
        float w = saturate(2.0f - fade_cell / (4.0f * ripple.w));
        if (w > 0.0f) {
            world.y += w * ripple_at(world.xz).x;
        }
    }
    WaterVertexOutput output;
    output.position = mul(view_proj, float4(world, 1.0f));
    output.world_pos = world;
    output.base_xz = xz;
    return output;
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
        // The mirrored sky matches the visible sky (SkyAtmosphere sky_intensity * sky_tint).
        return g_prefilter_cubemap.SampleLevel(g_linear_clamp, R, 0.06f * screen.z).rgb * spec_scale * sky_params.rgb;
    }
    return lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), R.y * 0.5f + 0.5f) * sky_params.rgb;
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

#if defined(WATER_PLANAR)
static const int2 kTaps[5] = { int2(0, 0), int2(0, -1), int2(0, 1), int2(-1, 0), int2(1, 0) };

// Planar reflection: looks up the mirror image of the point the reflected ray reaches at the viewing
// distance (flat water looks up its own pixel; wave normals shift the lookup by their parallax).
// Uncovered pixels (sky, off-screen sources) fall back to the IBL prefilter (or the analytic sky).
float3 water_reflection(float3 P, float3 N, float3 R, float2 suv) {
    float3 sky = sky_reflection(R);
    if (reflection.x < 0.5f) {
        return sky;
    }
    float3 M = P + R * length(camera_pos_near.xyz - P);
    M.y = 2.0f * grid.z - M.y;
    float4 c = mul(view_proj, float4(M, 1.0f));
    if (c.w <= camera_pos_near.w) {
        return sky;
    }
    float2 uv = clip_to_uv(c);
    if (any(uv < 0.0f) || any(uv >= 1.0f)) {
        return sky;
    }
    uint w;
    uint h;
    g_planar_reflection.GetDimensions(w, h);
    int2 size = int2(int(w), int(h));
    int2 px = min(int2(uv * float2(size)), size - 1);
    // Pixel projection leaves one-pixel holes where the mirror image stretches: take a neighbor.
    [unroll]
    for (int i = 0; i < 5; ++i) {
        float4 m = g_planar_reflection.Load(int3(clamp(px + kTaps[i], int2(0, 0), size - 1), 0));
        if (m.a > 0.5f) {
            return m.rgb;
        }
    }
    return sky;
}
#else
#if defined(WATER_RT)
// SSR miss: the RT radiance where cs_rt_trace hit something, else the IBL/sky fallback.
float3 water_miss(float3 sky, float2 suv) {
    float4 rt = g_rt_reflection.Load(int3(int2(suv / screen.xy), 0));
    return rt.a > 0.5f ? rt.rgb : sky;
}
#define WATER_MISS(sky, suv) water_miss(sky, suv)
#else
#define WATER_MISS(sky, suv) sky
#endif

// Screen-space reflection against the opaque snapshot: perspective-correct DDA of 48 jittered steps
// clipped to the screen, then 5 binary refinements. Misses, off-screen rays and the screen border
// fade to the IBL prefilter (or the analytic sky); with WATER_RT to the traced radiance first.
float3 water_reflection(float3 P, float3 N, float3 R, float2 suv) {
    float3 sky = sky_reflection(R);
    if (reflection.x < 0.5f) {
        return sky;
    }
    float near_p = YR_NEAR(camera_pos_near.w);
    float4 c0 = mul(view_proj, float4(P, 1.0f));
    float4 dc = mul(view_proj, float4(R, 0.0f)); // clip-space change per meter along R
    float max_len = ocean_params.z > 0.0f ? ocean_params.z : 0.25f * sun_dir_far.w;
    if (dc.w < 0.0f) {
        max_len = min(max_len, (c0.w - 2.0f * near_p) / -dc.w); // stay in front of the near plane
    }
    if (max_len <= 0.0f || c0.w <= near_p) {
        return WATER_MISS(sky, suv);
    }
    float4 c1 = c0 + dc * max_len;
    float2 uv0 = clip_to_uv(c0);
    float2 uv1 = clip_to_uv(c1);
    float a_end = saturate(min(axis_exit(uv0.x, uv1.x - uv0.x), axis_exit(uv0.y, uv1.y - uv0.y)));
    if (a_end * length((uv1 - uv0) / screen.xy) < 1.0f) {
        return WATER_MISS(sky, suv); // under one pixel of travel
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
        return WATER_MISS(sky, suv);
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
    return lerp(WATER_MISS(sky, suv), hit, confidence);
}
#endif // WATER_PLANAR

#ifdef WATER_MENISCUS
// Contact line: how close a solid stands to the surface point P. Eight points of the water plane around
// it (radius r) are looked up in the opaque depth: one lies inside a solid when something just in front of
// it hides it there. xy: direction to the solid, z: 0 (further than r) to 1 (touching).
float3 contact_ring(float3 P, float3 V, float turn, float r) {
    float4 c0 = mul(view_proj, float4(P, 1.0f));
    float4 cx = mul(view_proj, float4(1.0f, 0.0f, 0.0f, 0.0f)) * r;
    float4 cz = mul(view_proj, float4(0.0f, 0.0f, 1.0f, 0.0f)) * r;
    // The water behind a solid is hidden by more than this: no line up its silhouette.
    float reach = 1.6f * r / max(length(V.xz), 0.15f);
    float2 toward = float2(0.0f, 0.0f);
    float hits = 0.0f;
    for (int i = 0; i < 8; ++i) {
        float a = (float(i) + turn) * (2.0f * PI / 8.0f);
        float2 dir = float2(cos(a), sin(a));
        float4 c = c0 + dir.x * cx + dir.y * cz;
        float2 uv = clip_to_uv(c);
        if (any(uv < 0.0f) || any(uv > 1.0f)) {
            continue;
        }
        float d = g_depth_snapshot.SampleLevel(g_point_clamp, uv, 0.0f);
        float over = YR_CLIP_VIEW_DEPTH(c, camera_pos_near.w, sun_dir_far.w) - linear_view_depth(d);
        if (!is_far_depth(d) && over > 0.0f && over < reach) {
            toward += dir;
            hits += 1.0f;
        }
    }
    return float3(toward / max(length(toward), 1e-3f), saturate(hits / 4.0f));
}

// Fine bubbles caught at the contact line: rings of two sizes; past the pixel size only their mean is left.
float bubble_layer(float2 xz, float cell, float pixel_m) {
    float2 p = xz / cell;
    float2 id = floor(p);
    float radius = 0.24f + 0.22f * detile_hash(id + 3.1f);
    float2 center = 0.5f + (0.5f - radius) * (2.0f * float2(detile_hash(id), detile_hash(id + 17.7f)) - 1.0f);
    float d = length(p - id - center) / radius;
    float seen = smoothstep(1.0f, 0.85f, d) * (0.35f + 0.65f * smoothstep(0.35f, 0.9f, d));
    return lerp(seen, 0.32f, smoothstep(0.35f, 0.9f, pixel_m / cell));
}

float bubbles(float2 xz, float pixel_m) {
    return max(bubble_layer(xz, 0.005f, pixel_m), 0.8f * bubble_layer(xz + 0.37f, 0.009f, pixel_m));
}

// How far up a solid the water wets it (m), and the height of the surface at a world position.
float wet_reach() { return 8.0f * meniscus.y; }

float surface_height(float2 xz) {
    float h = grid.z + sample_waves(xz, sun_radiance_time.w, 0.05f).displacement.y;
    return (water_flags() & kFlagRipple) != 0u ? h + ripple_at(xz).x : h;
}

[shader("vertex")]
float4 vs_wet(uint vid : SV_VertexID) : SV_Position {
    return float4(vid == 1u ? 3.0f : -1.0f, vid == 2u ? 3.0f : -1.0f, 0.5f, 1.0f);
}

// The wet band on solids standing in the water, blended over the lit scene before the water is drawn:
// rgb is added, a darkens (premultiplied). Flat ground is left alone (the terrain has its own wet shore).
[shader("fragment")]
float4 fs_wet(float4 position : SV_Position) : SV_Target0 {
    float2 suv = position.xy * screen.xy;
    float d = g_depth_snapshot.SampleLevel(g_point_clamp, suv, 0.0f);
    if (is_far_depth(d)) {
        discard;
    }
    float3 P = uv_depth_to_world(suv, d);
    float reach = wet_reach();
    float rough_h = P.y - grid.z;
    if (rough_h > 2.0f * reach + 0.6f || rough_h < -0.6f) {
        discard;
    }
    float h = P.y - surface_height(P.xz);
    if (h > 1.5f * reach || h < -reach) {
        discard;
    }
    // Normal from the closer depth neighbour on each axis.
    float2 px = float2(screen.x, 0.0f);
    float2 py = float2(0.0f, screen.y);
    float3 r = uv_depth_to_world(suv + px, g_depth_snapshot.SampleLevel(g_point_clamp, suv + px, 0.0f)) - P;
    float3 l = P - uv_depth_to_world(suv - px, g_depth_snapshot.SampleLevel(g_point_clamp, suv - px, 0.0f));
    float3 b = uv_depth_to_world(suv + py, g_depth_snapshot.SampleLevel(g_point_clamp, suv + py, 0.0f)) - P;
    float3 u = P - uv_depth_to_world(suv - py, g_depth_snapshot.SampleLevel(g_point_clamp, suv - py, 0.0f));
    float3 n = cross(dot(b, b) < dot(u, u) ? b : u, dot(r, r) < dot(l, l) ? r : l);
    float3 V = normalize(camera_pos_near.xyz - P);
    float3 N = n / max(length(n), 1e-12f);
    N = dot(N, V) < 0.0f ? -N : N;
    float steep = 1.0f - smoothstep(0.8f, 0.96f, N.y);
    if (steep <= 0.0f) {
        discard;
    }
    // Water must really stand at its foot: open there, not a floor just above the level.
    float2 out_dir = N.xz / max(length(N.xz), 1e-3f);
    float3 foot = float3(P.x + 0.04f * out_dir.x, P.y - h, P.z + 0.04f * out_dir.y);
    float4 cf = mul(view_proj, float4(foot, 1.0f));
    float2 fuv = clip_to_uv(cf);
    if (cf.w > camera_pos_near.w && all(fuv > 0.0f) && all(fuv < 1.0f)) {
        float fd = g_depth_snapshot.SampleLevel(g_point_clamp, fuv, 0.0f);
        float over = YR_CLIP_VIEW_DEPTH(cf, camera_pos_near.w, sun_dir_far.w) - linear_view_depth(fd);
        if (!is_far_depth(fd) && over > 0.01f && over < 1.0f) {
            discard;
        }
    }
    if ((water_flags() & kFlagBounded) != 0u) {
        steep *= water_region_weight(foot.xz, bounds, disc);
    }
    // An uneven upper edge: the last waves did not all reach as high.
    float along = 0.8f * detile_noise(P.xz * 7.0f) + 0.2f * detile_noise(P.xz * 23.0f + 9.3f);
    float top = reach * (0.7f + 0.6f * along);
    float strength = min(meniscus.x, 2.0f);
    float wet = steep * (1.0f - smoothstep(0.45f * top, top, h));
    float film = steep * exp(-max(h, 0.0f) / max(meniscus.y, meniscus.z * cf.w)); // the climbing surface itself
    float3 L = normalize(sun_dir_far.xyz);
    float3 sun = sun_radiance_time.rgb *
                 sample_cloud_shadow(g_cloud_shadow, g_linear_clamp, cloud_shadow_params, cloud_shadow_base.x, P, L);
    float NdotL = saturate(dot(N, L));
    // The sun glint only where the solid is lit: its own brightness tells.
    float lit = saturate(dot(g_scene_color.SampleLevel(g_point_clamp, suv, 0.0f).rgb, float3(0.33f, 0.34f, 0.33f)) /
                         max(0.33f * dot(sun, float3(1.0f, 1.0f, 1.0f)) * NdotL * 0.1f, 1e-4f));
    float3 Nf = normalize(N + float3(0.0f, 0.9f * film, 0.0f));
    float3 F = fresnel_schlick(saturate(dot(Nf, V)), float3(0.03f, 0.03f, 0.03f));
    F = min(F, 0.08f); // the band stays darker than the dry solid at grazing angles
    float3 H = normalize(V + L);
    float3 gloss = F * sky_reflection(reflect(-V, Nf)) +
                   min(distribution_ggx(Nf, H, 0.16f) * 0.012f, 1.5f) * sun * NdotL * lit * smoothstep(0.5f, 1.0f, lit);
    return float4(gloss * wet * strength, saturate(0.52f * wet * strength));
}
#endif // WATER_MENISCUS

[shader("fragment")]
float4 fs_main(WaterVertexOutput input) : SV_Target0 {
    float2 suv = input.position.xy * screen.xy;
    float d_opaque = g_depth_snapshot.SampleLevel(g_point_clamp, suv, 0.0f);
    bool far_floor = is_far_depth(d_opaque);
    float t = sun_radiance_time.w;
    float3 P = input.world_pos;
    float3 V = normalize(camera_pos_near.xyz - P);
    float view_dist = length(camera_pos_near.xyz - P);

    // Optics: vertical depth to the opaque floor and the view path through the water.
    float max_depth = absorption.w;
    float3 floor_pos = far_floor ? P - float3(0.0f, max_depth, 0.0f) : uv_depth_to_world(suv, d_opaque);
    float depth_v = far_floor ? max_depth : max(P.y - floor_pos.y, 0.0f);
    float path = far_floor ? max_depth : min(length(floor_pos - P), max_depth);

    // Per-pixel waves faded by the pixel footprint (anti-aliased normals toward the horizon).
    // fade_cell 0.5 px: waves fade between 2 and 4 pixels per wavelength (normal Nyquist).
    float footprint = 0.5f * max(length(fwidth(input.base_xz)), 1e-4f);
    WaveSample ws = sample_waves(input.base_xz, t, footprint);
    float shoal = 1.0f;          // 0 at the waterline, 1 deeper than the shallow depth
    float deep_j = ws.jacobian;  // Jacobian before the shallow fade (surf foam)
    if (ocean_params.y > 0.0f) {
        shoal = far_floor ? 1.0f : smoothstep(0.0f, ocean_params.y, depth_v);
        attenuate_waves(ws, lerp(0.1f, 1.0f, shoal));
    }
    float3 N = ws.normal;
    if ((water_flags() & kFlagRipple) != 0u) {
        N = ripple_normal(N, P.xz, footprint);
    }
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
    float3 ambient = has_ibl ? g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).rgb * sky_params.w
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
        if ((water_flags() & kFlagFoamMask) != 0u) {
            foam *= g_foam_mask.SampleLevel(g_linear_clamp, (input.base_xz - foam_mask.xy) * foam_mask.zw, 0.0f).r;
        }
    }
    float crest_threshold = foam_params.z + ocean_params.w;
    if (ocean_params.x > 0.0f) {
        // Whitecap coverage varies across the sea (gust patches) with the FFT detiling.
        crest_threshold += ocean_params.x * 0.35f * (2.0f * detile_noise(input.base_xz / (fft.x * 2.3f) + 31.7f) - 1.0f);
    }
    float crest_foam = (1.0f - smoothstep(crest_threshold, crest_threshold + 0.5f, ws.jacobian)) * foam_params.w;
    if ((water_flags() & kFlagFoamPersist) != 0u && foam_params.w > 0.0f) {
        // Foam left behind by crests that already broke: thins out (pattern erosion) as it decays.
        float jp = 1.0f + shoal * (fft_persistent_jacobian(input.base_xz, footprint) - 1.0f);
        float old_foam = 1.0f - smoothstep(crest_threshold, crest_threshold + 0.8f, jp);
        crest_foam = max(crest_foam, old_foam * saturate(pattern * 1.8f - 0.45f + 0.6f * old_foam) * foam_params.w);
    }
    if (ocean_params.y > 0.0f) {
        // Surf zone: the crests that would break (low Jacobian before the fade) foam mid-way to the
        // shore, where the shore foam takes over.
        float surf = 0.7f * saturate(4.0f * shoal * (1.0f - shoal)) *
                     (1.0f - smoothstep(foam_params.z + 0.4f, foam_params.z + 0.9f, deep_j));
        crest_foam = max(crest_foam, surf * foam_params.w);
    }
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
#ifdef WATER_MENISCUS
    // The surface climbs a solid it touches. From the solid outward: a dark groove (light under the slope is
    // bent away), a rim where the slope mirrors the sky, and fine bubbles caught in patches along it.
    float pixel_m = meniscus.z * max(mul(view_proj, float4(P, 1.0f)).w, 0.0f);
    float w_out = max(3.0f * meniscus.y, 3.0f * pixel_m); // never thinner than a few pixels: weaker instead
    float fade = 3.0f * meniscus.y / w_out;
    if (fade > 0.15f && camera_pos_near.y > P.y) {
        float turn = ign(input.position.xy, reflection.z);
        float3 outer = contact_ring(P, V, turn, w_out);
        if (outer.z > 0.0f) {
            float groove = contact_ring(P, V, frac(turn + 0.5f), max(meniscus.y, 1.3f * pixel_m)).z * (1.0f - foam);
            float rim = outer.z * (1.0f - 0.8f * groove) * (1.0f - foam);
            float m = max(groove, 0.6f * rim);
            float3 Nm = normalize(float3(N.x - 1.3f * m * outer.x, N.y, N.z - 1.3f * m * outer.y));
            float3 Fm = fresnel_schlick(saturate(dot(Nm, V)), float3(0.02f, 0.02f, 0.02f));
            float NdotLm = saturate(dot(Nm, L));
            float3 sky = sky_reflection(float3(0.0f, 1.0f, 0.0f));
            float3 line = color * (1.0f - 0.5f * groove) + max(Fm - F, 0.0f) * m * sky_reflection(reflect(-V, Nm)) +
                          0.14f * rim * sky + min(distribution_ggx(Nm, H, 0.15f) * 0.01f, 3.0f) * m * sun * NdotLm;
            float patch_noise = detile_noise(input.base_xz * 9.0f + 0.02f * t) * 0.7f + detile_noise(input.base_xz * 31.0f) * 0.3f;
            float caught = outer.z * outer.z * smoothstep(0.4f, 0.75f, patch_noise) * bubbles(input.base_xz, pixel_m);
            line = lerp(line, foam_lit, 0.8f * caught);
            color = lerp(color, max(line, 0.0f), saturate(meniscus.x * fade));
        }
    }
#endif
    if ((water_flags() & kFlagBounded) != 0u) {
        // Soft lake/pool rim: fade into the unrefracted scene over the last edge-softness meters.
        color = lerp(straight, color, water_region_weight(input.base_xz, bounds, disc));
    }
    color = clamp(color, float3(0.0f, 0.0f, 0.0f), float3(60000.0f, 60000.0f, 60000.0f));
    return float4(color, 1.0f);
}

#if defined(WATER_RT_TRACE)
// G06 RT reflection pass (compute, before the water draw): for every pixel whose view ray reaches the
// sea in front of the opaque snapshot, rebuild the displaced surface under it (plane hit + 3
// fixed-point steps that undo the horizontal wave displacement), reflect off its normal and trace the
// RT-GI TLAS. a = 1 on a hit; misses keep a = 0 so the water shader uses its own IBL/sky fallback.
// A compute pass because the TLAS read barrier only covers the compute/ray tracing stages.
struct WaterRtInstance {
    float4 albedo;   // rgb: base color
    float4 emissive; // rgb: emissive radiance
    float4 params;   // x: roughness, y: metallic
};
[[vk::binding(16, 0)]] RaytracingAccelerationStructure g_rt_tlas;
[[vk::binding(17, 0)]] StructuredBuffer<WaterRtInstance> g_rt_instances;
[[vk::binding(18, 0)]]
cbuffer WaterRtConstants {
    float4 rt_params; // x: max ray distance (m), y: max radiance, z: normal bias (m)
};
[[vk::image_format("rgba16f")]]
[[vk::binding(19, 0)]] RWTexture2D<float4> g_rt_out;

static const float kRtIblAmbientScale = 0.45f; // rt_sky.slang / deferred_lighting IBL ambient scale

bool rt_closest(float3 origin, float3 dir, out uint instance_id, out float hit_t) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = 0.0f;
    ray.Direction = dir;
    ray.TMax = rt_params.x;
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(g_rt_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    instance_id = 0u;
    hit_t = rt_params.x;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    instance_id = q.CommittedInstanceID();
    hit_t = q.CommittedRayT();
    return true;
}

bool rt_occluded(float3 origin, float3 dir) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = 0.0f;
    ray.Direction = dir;
    ray.TMax = rt_params.x;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_rt_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

// Radiance leaving the hit toward the water, shaded like rt_common.slang hit_radiance: Lambert sun
// (shadow-ray tested) + IBL ambient + emissive, metals reflect the sky.
// ponytail: same facing-the-ray normal as RT-GI (no vertex fetch); upgrade both together.
float3 rt_hit_radiance(uint instance_id, float3 origin, float3 dir, float hit_t) {
    WaterRtInstance inst = g_rt_instances[instance_id];
    float3 n = -dir;
    float3 L = normalize(sun_dir_far.xyz);
    float3 albedo = saturate(inst.albedo.rgb);
    float metallic = saturate(inst.params.y);
    float n_dot_l = saturate(dot(n, L));
    float3 direct = float3(0.0f, 0.0f, 0.0f);
    if (n_dot_l > 0.0f && !rt_occluded(origin + dir * hit_t + n * rt_params.z, L)) {
        direct = sun_radiance_time.rgb * (n_dot_l / PI);
    }
    float3 ambient = (water_flags() & kFlagIbl) != 0u
                         ? g_irradiance_cubemap.SampleLevel(g_linear_clamp, n, 0.0f).rgb * kRtIblAmbientScale * sky_params.w
                         : float3(0.12f, 0.15f, 0.2f);
    float3 c = inst.emissive.rgb + albedo * (1.0f - metallic) * (direct + ambient) +
               albedo * metallic * sky_reflection(reflect(dir, n));
    if (any(isnan(c)) || any(isinf(c))) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    c = max(c, float3(0.0f, 0.0f, 0.0f));
    float lum = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lum > rt_params.y ? c * (rt_params.y / lum) : c;
}

// Where the view ray through `uv` meets the plane y = h.
float3 sea_plane_hit(float2 uv, float h) {
    float3 cam = camera_pos_near.xyz;
    float3 dir = uv_depth_to_world(uv, 0.5f) - cam;
    return cam + dir * ((h - cam.y) / dir.y);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_rt_trace(uint3 tid : SV_DispatchThreadID) {
    uint w;
    uint h;
    g_rt_out.GetDimensions(w, h);
    if (tid.x >= w || tid.y >= h) {
        return;
    }
    float2 suv = (float2(tid.xy) + 0.5f) * screen.xy;
    float3 cam = camera_pos_near.xyz;
    float3 dir = normalize(uv_depth_to_world(suv, 0.5f) - cam);
    float sea = grid.z;
    float4 result = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (dir.y < -1e-4f && cam.y > sea) {
        float t = sun_radiance_time.w;
        // One pixel's plane footprint (the fragment shader's fwidth(base_xz)).
        float3 p0 = sea_plane_hit(suv, sea);
        float3 px = sea_plane_hit(suv + float2(screen.x, 0.0f), sea);
        float3 py = sea_plane_hit(suv + float2(0.0f, screen.y), sea);
        float footprint = 0.5f * max(length(abs(px.xz - p0.xz) + abs(py.xz - p0.xz)), 1e-4f);
        float2 b = p0.xz;
        WaveSample ws = sample_waves(b, t, footprint);
        [unroll]
        for (int i = 0; i < 3; ++i) {
            float s = (sea + ws.displacement.y - cam.y) / dir.y;
            b = (cam + dir * s).xz - ws.displacement.xz;
            ws = sample_waves(b, t, footprint);
        }
        float3 P = float3(b.x, sea, b.y) + ws.displacement;
        float4 pc = mul(view_proj, float4(P, 1.0f));
        float d_opaque = g_depth_snapshot.SampleLevel(g_point_clamp, suv, 0.0f);
        bool occluded = !is_far_depth(d_opaque) && depth_closer(d_opaque, pc.z / max(pc.w, 1e-6f));
        if (ocean_params.y > 0.0f && !is_far_depth(d_opaque)) {
            // 2.5-B3: the same shallow-water fade as the fragment shader, so the traced reflection
            // follows the calmed surface near the shore instead of the open-sea normals.
            float depth_v = max(P.y - uv_depth_to_world(suv, d_opaque).y, 0.0f);
            attenuate_waves(ws, lerp(0.1f, 1.0f, smoothstep(0.0f, ocean_params.y, depth_v)));
        }
        if (!occluded && pc.w > 0.0f) {
            float3 V = normalize(cam - P);
            float view_dist = length(cam - P);
            float3 N = ws.normal;
            if ((water_flags() & kFlagRipple) != 0u) {
                N = ripple_normal(N, P.xz, footprint);
            }
            if ((water_flags() & kFlagDetailNormal) != 0u) {
                float2 a = g_detail_normal_tex.SampleLevel(g_linear_repeat, b / 8.0f + t * float2(0.021f, 0.013f), 0.0f).xy;
                float2 c = g_detail_normal_tex.SampleLevel(g_linear_repeat, b / 5.3f - t * float2(0.017f, 0.023f), 0.0f).xy;
                float2 ripple = (a + c) * 2.0f - 2.0f;
                N = normalize(N + float3(ripple.x, 0.0f, ripple.y) * 0.25f * saturate(1.0f - view_dist / 250.0f));
            }
            if (dot(N, V) < 0.02f) {
                N = normalize(N + V * (0.02f - dot(N, V)));
            }
            float3 R = reflect(-V, N);
            float3 origin = P + N * rt_params.z;
            uint inst;
            float hit_t;
            if (rt_closest(origin, R, inst, hit_t)) {
                result = float4(rt_hit_radiance(inst, origin, R, hit_t), 1.0f);
            }
        }
    }
    g_rt_out[tid.xy] = result;
}
#endif // WATER_RT_TRACE
