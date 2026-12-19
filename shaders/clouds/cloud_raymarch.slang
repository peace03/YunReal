#include "../postfx/postfx_common.slang"
#include "../atmosphere/atmosphere_common.slang"
#include "cloud_common.slang"

// ECR-G07 volumetric clouds (PostFX, before the sky composite). cs_cloud_trace marches one pixel of
// every 4x4 block per frame (4x4 Bayer order, so 16 frames cover every pixel): up to 64 view steps
// with early exit, 6 light steps, dual-lobe HG, powder and a 3-octave multiple-scattering
// approximation. cs_cloud_resolve rebuilds full resolution: the pixel traced this frame takes its
// sample, the others reproject the history along the cloud's representative distance (wind
// included), clamped to the current 3x3 trace neighbourhood; off-screen, previously-occluded or
// reset history falls back to the upsampled current trace.
// ponytail: the camera and terrain are assumed below the layer top; flying through or above the
// clouds needs a depth-limited march and an inside/above entry case.

[[vk::binding(0, 0)]]
cbuffer CloudTraceConstants {
    AtmosphereGpu atmo;
    CloudGpu cloud;
    float4x4 inv_view_proj;
    float4x4 prev_view_proj;
    float4 camera_pos;  // xyz: camera (m)
    uint4 dims;         // xy: trace size, zw: full size
    uint4 frame;        // x, y: Bayer pixel of this frame, z: trace divisor (4 or 1), w: history valid
    float4 motion;      // xy: cloud drift since the previous frame (m), z: max march distance (m), w: weather overcast 0-1
};

[[vk::binding(1, 0)]] Texture2D<float> g_depth;
[[vk::binding(2, 0)]] Texture3D<float4> g_shape;
[[vk::binding(3, 0)]] Texture3D<float4> g_detail;
[[vk::binding(4, 0)]] Texture2D<float4> g_weather;
[[vk::binding(5, 0)]] Texture2D<float4> g_transmittance;
[[vk::binding(6, 0)]] Texture2D<float4> g_sky_view;
[[vk::binding(7, 0)]] SamplerState g_linear_repeat;
[[vk::binding(8, 0)]] SamplerState g_linear_clamp;
[[vk::binding(9, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_trace_out;
[[vk::binding(10, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> g_dist_out;
[[vk::binding(11, 0)]] Texture2D<float4> g_trace;
[[vk::binding(12, 0)]] Texture2D<float> g_dist;
[[vk::binding(13, 0)]] Texture2D<float4> g_history;
[[vk::binding(14, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_history_out;

float3 pixel_ray(uint2 px) {
    float2 uv = (float2(px) + 0.5f) / float2(dims.zw);
    return reconstruct_world_ray(uv, inv_view_proj, camera_pos.xyz);
}

float hg(float c, float g) {
    return henyey_greenstein_phase(c, g);
}

// Planet-centred camera frame in metres for the shell intersections.
float4 trace_clouds(float3 d, float jitter, out float rep_dist) {
    float R = cloud.wind.z;
    float3 oc = float3(0.0f, R + max(camera_pos.y, 0.0f), 0.0f);
    float r_in = R + cloud.layer.x;
    float r_out = r_in + cloud.layer.y;
    rep_dist = motion.z;
    if (atmo_ray_sphere(oc, d, R) >= 0.0f) {
        return float4(0.0f, 0.0f, 0.0f, 1.0f); // ground first
    }
    float t0 = camera_pos.y < cloud.layer.x ? atmo_ray_sphere(oc, d, r_in) : 0.0f;
    float t1 = atmo_ray_sphere(oc, d, r_out);
    if (t0 < 0.0f || t1 <= t0) {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }
    rep_dist = t0;
    t1 = min(t1, t0 + motion.z);
    const uint kViewSteps = 64u;
    float dt = (t1 - t0) / float(kViewSteps);
    float3 L = normalize(cloud.sun.xyz);
    float cos_t = dot(d, L);
    // Mid-layer sun light, zero once the planet shadows it (night: no horizon-transmittance glow).
    float mid_alt_km = (cloud.layer.x + 0.5f * cloud.layer.y) * 0.001f;
    float3 sun_rad = atmo_sun_transmittance_at(g_transmittance, g_linear_clamp, atmo,
                                               float3(0.0f, atmo.radii.x + mid_alt_km, 0.0f), L) * atmo.sun.w;
    float3 sky_up = atmo_sky_view_radiance(g_sky_view, g_linear_clamp, atmo, float3(0.0f, 1.0f, 0.0f));
    float3 ambient = sky_up; // isotropic in-scatter of a (roughly) uniform sky
    if (motion.w > 0.0f) {
        // Item 181 weather overcast: inside a closed deck the in-scatter is sun and sky light scattered
        // many times (grey, sun-tinted), not the blue zenith the deck itself hides.
        float lum = dot(sky_up, float3(0.2126f, 0.7152f, 0.0722f));
        float3 deck = lum.xxx + 0.05f * sun_rad * saturate(L.y);
        ambient = lerp(sky_up, deck, motion.w);
    }
    float3 scatter = float3(0.0f, 0.0f, 0.0f);
    float trans = 1.0f;
    float dist_acc = 0.0f;
    float w_acc = 0.0f;
    float light_step0 = cloud.layer.y / 6.0f / max(L.y, 0.25f) * 0.25f;
    for (uint i = 0; i < kViewSteps; ++i) {
        float t = t0 + (float(i) + jitter) * dt;
        float3 p = camera_pos.xyz + d * t;
        float alt = cloud_altitude(cloud, p, camera_pos.xz);
        float sigma = cloud_density(cloud, g_shape, g_detail, g_weather, g_linear_repeat, p, alt, true);
        if (sigma <= 1e-6f) {
            continue;
        }
        float od_l = 0.0f;
        float tl = 0.0f;
        float step_l = light_step0;
        for (uint j = 0; j < 6u; ++j) {
            float3 pl = p + L * (tl + 0.5f * step_l);
            od_l += cloud_density(cloud, g_shape, g_detail, g_weather, g_linear_repeat, pl,
                                  cloud_altitude(cloud, pl, camera_pos.xz), false) * step_l;
            tl += step_l;
            step_l *= 1.6f;
        }
        // Wrenninge multiple-scattering octaves (a = b = c = 0.5) and Schneider powder.
        float ms = 0.0f;
        float a = 1.0f;
        float b = 1.0f;
        float g_scale = 1.0f;
        for (uint k = 0; k < 3u; ++k) {
            ms += b * exp(-a * od_l) * lerp(hg(cos_t, 0.8f * g_scale), hg(cos_t, -0.3f * g_scale), 0.3f);
            a *= 0.5f;
            b *= 0.5f;
            g_scale *= 0.5f;
        }
        float powder = lerp(1.0f, 1.0f - exp(-2.0f * (od_l + sigma * dt)), 0.5f);
        float h = saturate((alt - cloud.layer.x) / cloud.layer.y);
        float3 S = sigma * (sun_rad * ms * powder + ambient * (0.4f + 0.6f * h));
        float step_t = exp(-sigma * dt);
        scatter += trans * (S - S * step_t) / sigma;
        dist_acc += t * (trans - trans * step_t);
        w_acc += trans - trans * step_t;
        trans *= step_t;
        if (trans < 0.01f) {
            break;
        }
    }
    rep_dist = w_acc > 1e-4f ? dist_acc / w_acc : 0.5f * (t0 + t1);
    // Distant haze: far clouds fade into the sky instead of ending at the march limit.
    float fade = exp(-rep_dist / (0.6f * motion.z));
    return float4(scatter * fade, lerp(1.0f, trans, fade));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_cloud_trace(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dims.xy)) {
        return;
    }
    uint div = frame.z;
    uint2 px = min(id.xy * div + frame.xy, dims.zw - 1u);
    // Whole block covered by geometry: nothing of it will be composited.
    bool any_sky = false;
    for (uint y = 0; y < div && !any_sky; ++y) {
        for (uint x = 0; x < div; ++x) {
            uint2 q = min(id.xy * div + uint2(x, y), dims.zw - 1u);
            if (is_far_depth(g_depth.Load(int3(q, 0)))) {
                any_sky = true;
                break;
            }
        }
    }
    if (!any_sky) {
        g_trace_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        g_dist_out[id.xy] = motion.z;
        return;
    }
    float jitter = frac(52.9829189f * frac(dot(float2(px), float2(0.06711056f, 0.00583715f))));
    float dist;
    float4 c = trace_clouds(pixel_ray(px), jitter, dist);
    g_trace_out[id.xy] = float4(sanitize_hdr(c.rgb), saturate(c.a));
    g_dist_out[id.xy] = min(dist, 60000.0f);
}

// Bilinear history fetch that ignores texels written for geometry (a < 0); false = disoccluded.
bool fetch_history(float2 uv, out float4 result) {
    float2 pos = uv * float2(dims.zw) - 0.5f;
    int2 base = int2(floor(pos));
    float2 f = pos - float2(base);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    for (int i = 0; i < 4; ++i) {
        int2 o = int2(i & 1, i >> 1);
        int2 q = clamp(base + o, int2(0, 0), int2(dims.zw) - 1);
        float4 h = g_history.Load(int3(q, 0));
        float w = (o.x == 1 ? f.x : 1.0f - f.x) * (o.y == 1 ? f.y : 1.0f - f.y);
        if (h.a >= 0.0f && w > 0.0f) {
            sum += h * w;
            wsum += w;
        }
    }
    result = wsum > 1e-3f ? sum / wsum : float4(0.0f, 0.0f, 0.0f, 1.0f);
    return wsum > 0.25f;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_cloud_resolve(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dims.zw)) {
        return;
    }
    uint2 px = id.xy;
    if (!is_far_depth(g_depth.Load(int3(px, 0)))) {
        g_history_out[px] = float4(0.0f, 0.0f, 0.0f, -1.0f); // geometry: never composited
        return;
    }
    uint div = frame.z;
    uint2 block = min(px / div, dims.xy - 1u);
    if (div == 1u || all(px % div == frame.xy)) {
        g_history_out[px] = g_trace.Load(int3(block, 0));
        return;
    }
    float2 uv = (float2(px) + 0.5f) / float2(dims.zw);
    float4 current = g_trace.SampleLevel(g_linear_clamp, uv, 0.0f);
    float4 result = current;
    if (frame.w != 0u) {
        float3 world = camera_pos.xyz + pixel_ray(px) * g_dist.Load(int3(block, 0));
        float3 prev_world = world - float3(motion.x, 0.0f, motion.y);
        float4 clip = mul(prev_view_proj, float4(prev_world, 1.0f));
        if (clip.w > 1e-4f) {
            float2 ndc = clip.xy / clip.w;
            float2 prev_uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            float4 hist;
            if (all(prev_uv >= 0.0f) && all(prev_uv <= 1.0f) && fetch_history(prev_uv, hist)) {
                float4 lo = float4(1e9f, 1e9f, 1e9f, 1e9f);
                float4 hi = -lo;
                for (int y = -1; y <= 1; ++y) {
                    for (int x = -1; x <= 1; ++x) {
                        int2 q = clamp(int2(block) + int2(x, y), int2(0, 0), int2(dims.xy) - 1);
                        float4 s = g_trace.Load(int3(q, 0));
                        lo = min(lo, s);
                        hi = max(hi, s);
                    }
                }
                float4 pad = (hi - lo) * 0.1f;
                result = clamp(hist, lo - pad, hi + pad);
            }
        }
    }
    g_history_out[px] = float4(sanitize_hdr(result.rgb), saturate(result.a));
}
