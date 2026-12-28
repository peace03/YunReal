#include "../common/pbr.slang"
#include "../common/depth.slang"
#include "thin_translucency.slang"
#include "../common/water_common.slang"
#include "../clouds/cloud_common.slang"

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

struct PointLightGpu {
    float4 position_radius;  // xyz: world pos, w: radius
    float4 color_intensity;  // rgb: color, w: physical intensity scale
};

[[vk::binding(0, 0)]]
cbuffer DeferredConstants {
    float4x4 inv_view_proj;
    float4x4 view;
    float4x4 view_proj;
    float4 camera_pos_near;       // xyz: camera world pos, w: near_plane
    float4 sun_dir_far;           // xyz: unit vector TOWARD sun, w: far_plane
    float4 sun_radiance_shadows;  // rgb: sun radiance, w: cast_shadows (0 or 1)
    float4 csm_split_depths;      // 4 cascade far view depths
    float4x4 light_view_proj[4];
    uint point_light_count;
    uint cascade_count;
    uint flags;                   // bit0: enable_csm, bit1: enable_gtao, bit2: has_ibl, bit3: custom HDRI skybox,
                                  // bit4: g_emissive_tex holds full-color HDR emissive
    float prefilter_max_mip;
    float shadow_texel_size;      // 1 / shadow map resolution (uv units)
    uint frame_index;
    float contact_shadow_max_length; // ECR-G09: sun contact-shadow march cap (m); 0 = off
    float micro_shadow_intensity;    // ECR-G09: AO micro-shadowing of the sun term; 0 = off
    float4 sky_params;               // rgb: visible sky radiance scale, w: IBL intensity (1 = authored)
    float4 ssr_params;               // x: screen-space sky-reflection occlusion 0..1 (0 = off)
};

[[vk::binding(1, 0)]]
Texture2D<float4> g_albedo_tex;

[[vk::binding(2, 0)]]
Texture2D<float4> g_normal_tex;

[[vk::binding(3, 0)]]
Texture2D<float4> g_roughness_metallic_tex;

[[vk::binding(4, 0)]]
Texture2D<float> g_depth_tex;

[[vk::binding(5, 0)]]
Texture2D<float4> g_gtao_tex;

[[vk::binding(6, 0)]]
TextureCube<float4> g_env_cubemap;

[[vk::binding(7, 0)]]
TextureCube<float4> g_irradiance_cubemap;

[[vk::binding(8, 0)]]
TextureCube<float4> g_prefilter_cubemap;

[[vk::binding(9, 0)]]
Texture2D<float2> g_brdf_lut;

[[vk::binding(10, 0)]]
Texture2DArray<float> g_csm_shadow_array;

[[vk::binding(11, 0)]]
StructuredBuffer<PointLightGpu> g_point_lights;

[[vk::binding(15, 0)]]
Texture2D<float4> g_emissive_tex;

// ECR-G06 underwater sun caustics (WaterFxConstantsGpu), one entry per water body (fx_count.x of
// them; 0 = no water, untouched output). Body 0 alone may read the FFT slope_div texture.
struct WaterFxBody {
    float4 caustics;   // x: sea level, y: intensity, z: cells per meter, w: max depth (m)
    float4 absorption; // rgb: sigma (1/m), w: wave clock (s)
    float4 wind;       // xy: unit wind direction XZ, z: 1 = FFT slope_div texture
    float4 fft;        // xyz: FFT cascade lengths (m)
    float4 rect;       // world XZ rect min xy, max zw (unbounded unless max > min)
    float4 disc;       // center xy, radius z (0 = none), edge softness w
    float4 waves[16];  // Gerstner: (dir.xz, k, A), (omega, phase, Q, 0)
};
static const uint kMaxWaterFxBodies = 8u;
[[vk::binding(16, 0)]]
cbuffer WaterFxConstants {
    float4 fx_count; // x: body count
    WaterFxBody fx_bodies[kMaxWaterFxBodies];
    float4 fx_ripple0; // xy: ripple grid corner (world XZ), z: 1 / extent, w: 1 + body with ripple light (0 = none)
    float4 fx_ripple1; // xy: refracted sun slant (m per m), z: 1 / sharpest depth, w: strength
};

[[vk::binding(17, 0)]]
Texture2DArray<float4> g_fft_slope_div; // per cascade: x = height Laplacian

[[vk::binding(18, 0)]]
SamplerState g_linear_repeat_sampler;

// ECR-G07 cloud shadow (sun transmittance through the cloud layer); params.w == 0: off.
[[vk::binding(19, 0)]]
cbuffer CloudShadowConstants {
    float4 cloud_shadow_params; // xy: map centre XZ, z: 1 / extent, w: strength
    float4 cloud_shadow_base;   // x: cloud base (m)
};

[[vk::binding(20, 0)]]
Texture2D<float> g_cloud_shadow;

// 2026 lighting (RtLightingPipeline). flags bit5: probe irradiance (rgb = E / pi with the IBL
// intensity, a = coverage); bit6: ReSTIR DI point-light radiance (replaces the point-light loop).
[[vk::binding(21, 0)]]
Texture2D<float4> g_probe_irradiance;

[[vk::binding(22, 0)]]
Texture2D<float4> g_direct_radiance;

// Sunlight focused by the interactive ripples (water_ripple.slang): x = 1 under flat water.
[[vk::binding(23, 0)]]
Texture2D<float4> g_ripple_light;

[[vk::binding(12, 0)]]
SamplerState g_linear_clamp_sampler;

[[vk::binding(13, 0)]]
SamplerState g_point_clamp_sampler;

[[vk::binding(14, 0)]]
SamplerComparisonState g_shadow_cmp_sampler;

float linear_view_depth(float d) {
    float n = camera_pos_near.w;
    float f = sun_dir_far.w;
    return linearize_scene_depth(d, n, f, 1e-6f);
}

float interleaved_gradient_noise(float2 pixel_pos) {
    float2 p = pixel_pos + 5.588238f * float(frame_index & 63u); // temporal offset for TAA
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

// GTAO runs at half resolution. Plain bilinear upsampling bleeds AO across depth edges (dark
// halos around silhouettes) and keeps its noise, so this is a 3x3 bilateral around the nearest AO
// texel: a small spatial kernel times depth similarity times normal similarity.
float sample_gtao_bilateral(float2 uv, float center_depth, float3 center_n) {
    uint ao_w;
    uint ao_h;
    g_gtao_tex.GetDimensions(ao_w, ao_h);
    float2 ao_size = float2(float(ao_w), float(ao_h));
    float2 center = floor(uv * ao_size);
    float center_z = linear_view_depth(center_depth);
    float depth_tol = max(0.05f * center_z, 1e-4f);

    float sum = 0.0f;
    float weight_sum = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 texel = clamp(center + float2(float(x), float(y)), float2(0.0f, 0.0f), ao_size - 1.0f);
            float2 tc = (texel + 0.5f) / ao_size;
            float ao = g_gtao_tex.SampleLevel(g_point_clamp_sampler, tc, 0.0f).r;
            float z = linear_view_depth(g_depth_tex.SampleLevel(g_point_clamp_sampler, tc, 0.0f));
            float3 n = g_normal_tex.SampleLevel(g_point_clamp_sampler, tc, 0.0f).xyz;
            float spatial = (x == 0 && y == 0) ? 1.0f : ((x == 0 || y == 0) ? 0.6f : 0.35f);
            float depth_w = saturate(1.0f - abs(z - center_z) / depth_tol);
            float normal_w = pow(saturate(dot(n, center_n)), 8.0f);
            float w = spatial * (depth_w * normal_w + 1e-3f);
            sum += ao * w;
            weight_sum += w;
        }
    }
    return weight_sum > 0.0f ? sum / weight_sum : 1.0f;
}

float3 fresnel_schlick_roughness(float cos_theta, float3 F0, float roughness) {
    float3 max_f = max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), F0);
    return F0 + (max_f - F0) * pow(clamp(1.0f - cos_theta, 0.0f, 1.0f), 5.0f);
}

float3 reconstruct_world_pos(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return world_h.xyz / max(abs(world_h.w), 1e-6f);
}

// ponytail: sun angular size and PCSS caps are fixed tuning knobs; expose them if art needs them.
static const float kSunTanHalfAngle = 0.0125f; // ~0.7 deg: a touch softer than the real sun
static const float kMaxPenumbraTexels = 16.0f;
static const uint kPcssTaps = 16u;

float2 vogel_disk(uint i, uint count, float rotation) {
    float r = sqrt((float(i) + 0.5f) / float(count));
    float theta = float(i) * 2.39996323f + rotation;
    return r * float2(cos(theta), sin(theta));
}

// PCSS on one cascade: blocker search -> penumbra from the average blocker distance -> rotated
// Vogel-disk PCF. Penumbrae are sized in world units, so they stay consistent across cascades.
float sample_cascade_pcss(uint c, float3 world_pos, float3 N, float NdotL, float rotation) {
    float uv_per_world = max(0.5f * length(light_view_proj[c][0].xyz), 1e-6f);
    float ndc_per_world = max(length(light_view_proj[c][2].xyz), 1e-6f);
    float texel_world = shadow_texel_size / uv_per_world;

    // Normal offset of 1-3 shadow texels (more at grazing angles) kills acne without peter-panning.
    float sin_l = sqrt(saturate(1.0f - NdotL * NdotL));
    float3 biased_pos = world_pos + N * (texel_world * (1.0f + 2.0f * sin_l));

    float4 shadow_clip = mul(light_view_proj[c], float4(biased_pos, 1.0f));
    float3 shadow_ndc = shadow_clip.xyz / max(abs(shadow_clip.w), 1e-6f);
    float2 shadow_uv = float2(shadow_ndc.x * 0.5f + 0.5f, 0.5f - shadow_ndc.y * 0.5f);
    float z = shadow_ndc.z;
    if (any(shadow_uv <= 0.001f) || any(shadow_uv >= 0.999f) || z <= 0.0f || z >= 1.0f) {
        return 1.0f;
    }

    float tan_l = min(sin_l / max(NdotL, 0.05f), 2.0f);
    float max_radius_uv = kMaxPenumbraTexels * shadow_texel_size;

    // 1. Blocker search over the largest penumbra this cascade allows.
    float search_bias = ndc_per_world * texel_world * (0.5f + 2.0f * tan_l);
    float blocker_sum = 0.0f;
    float blocker_count = 0.0f;
    for (uint i = 0; i < kPcssTaps; ++i) {
        float2 tap = shadow_uv + vogel_disk(i, kPcssTaps, rotation) * max_radius_uv;
        float d = g_csm_shadow_array.SampleLevel(g_point_clamp_sampler, float3(tap, float(c)), 0.0f);
        if (d < z - search_bias) {
            blocker_sum += d;
            blocker_count += 1.0f;
        }
    }
    if (blocker_count < 0.5f) {
        return 1.0f;
    }

    // 2. Penumbra width grows with receiver-blocker distance (directional light: parallel cone).
    float blocker_dist_world = (z - blocker_sum / blocker_count) / ndc_per_world;
    float radius_uv = clamp(blocker_dist_world * kSunTanHalfAngle * uv_per_world,
                            shadow_texel_size, max_radius_uv);

    // 3. Filter with hardware 2x2 comparison taps; the bias widens with the kernel on slopes.
    float radius_texels = radius_uv / shadow_texel_size;
    float bias = ndc_per_world * texel_world * (0.5f + tan_l * (0.5f + 0.25f * radius_texels));
    float cmp_z = saturate(z - bias);
    float lit = 0.0f;
    for (uint i = 0; i < kPcssTaps; ++i) {
        float2 tap = shadow_uv + vogel_disk(i, kPcssTaps, rotation) * radius_uv;
        lit += g_csm_shadow_array.SampleCmpLevelZero(g_shadow_cmp_sampler, float3(tap, float(c)), cmp_z);
    }
    return lit / float(kPcssTaps);
}

float evaluate_csm_shadow(float3 world_pos, float3 N, float3 L_sun, float view_depth, float rotation) {
    if ((flags & 1u) == 0u || sun_radiance_shadows.w < 0.5f || cascade_count == 0u) {
        return 1.0f;
    }

    uint c = cascade_count - 1u;
    for (uint i = 0; i + 1u < cascade_count; ++i) {
        if (view_depth <= csm_split_depths[i]) {
            c = i;
            break;
        }
    }

    float NdotL = max(dot(N, L_sun), 0.0f);
    float shadow = sample_cascade_pcss(c, world_pos, N, NdotL, rotation);

    // Cross-fade into the next cascade over the last 10% of this one so the seam does not pop.
    if (c + 1u < cascade_count) {
        float split_far = csm_split_depths[c];
        float split_near = (c == 0u) ? YR_NEAR(camera_pos_near.w) : csm_split_depths[c - 1u];
        float blend_start = split_far - 0.1f * (split_far - split_near);
        float t = saturate((view_depth - blend_start) / max(split_far - blend_start, 1e-4f));
        if (t > 0.0f) {
            shadow = lerp(shadow, sample_cascade_pcss(c + 1u, world_pos, N, NdotL, rotation), t);
        }
    }
    return shadow;
}

// Screen-space contact shadows: a short depth-buffer march toward the sun catches the small-scale
// contact that shadow-map texels and bias miss (feet, crevices, props on tables).
float evaluate_contact_shadow(float3 world_pos, float3 N, float3 L_sun, float view_depth, float jitter) {
    static const uint kSteps = 8u;
    float ray_len = clamp(0.03f * view_depth, min(0.05f, contact_shadow_max_length), contact_shadow_max_length);
    float3 origin = world_pos + N * (0.002f * view_depth);
    for (uint i = 0; i < kSteps; ++i) {
        float t = (float(i) + jitter) / float(kSteps) * ray_len;
        float4 clip = mul(view_proj, float4(origin + L_sun * t, 1.0f));
        if (clip.w <= 1e-4f) {
            return 1.0f;
        }
        float2 ndc = clip.xy / clip.w;
        float2 suv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        if (any(suv <= 0.0f) || any(suv >= 1.0f)) {
            return 1.0f;
        }
        float scene_d = g_depth_tex.SampleLevel(g_point_clamp_sampler, suv, 0.0f);
        if (is_far_depth(scene_d)) {
            continue;
        }
        // Thin-occluder test: the ray must sit just behind the surface, not far behind a wall.
        float ray_z = YR_CLIP_VIEW_DEPTH(clip, camera_pos_near.w, sun_dir_far.w);
        float dz = ray_z - linear_view_depth(scene_d);
        if (dz > 0.002f * ray_z + 0.004f && dz < 0.08f + 0.01f * ray_z) {
            return 0.0f;
        }
    }
    return 1.0f;
}

// Screen-space reflection occlusion of the environment specular: the reflected ray marches the depth
// buffer (16 jittered steps, denser near the surface, up to 60 m); on a hit, the occluder's sky-lit
// diffuse colour (its G-Buffer albedo times the irradiance at its normal) replaces the sky the
// prefiltered cubemap would reflect. rgb: occluder radiance (pre IBL intensity), a: hit weight.
float4 trace_sky_occluder(float3 world_pos, float3 N, float3 R, float view_depth, float jitter) {
    static const uint kSteps = 16u;
    float ray_len = min(60.0f, 8.0f + 1.5f * view_depth);
    float3 origin = world_pos + N * (0.004f * view_depth + 0.01f);
    for (uint i = 0; i < kSteps; ++i) {
        float s = (float(i) + jitter) / float(kSteps);
        float t = s * s * ray_len;
        float4 clip = mul(view_proj, float4(origin + R * t, 1.0f));
        if (clip.w <= camera_pos_near.w) {
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        float2 ndc = clip.xy / clip.w;
        float2 suv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        if (any(suv <= 0.0f) || any(suv >= 1.0f)) {
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        float scene_d = g_depth_tex.SampleLevel(g_point_clamp_sampler, suv, 0.0f);
        if (is_far_depth(scene_d)) {
            continue;
        }
        float scene_lin = linear_view_depth(scene_d);
        float ray_z = YR_CLIP_VIEW_DEPTH(clip, camera_pos_near.w, sun_dir_far.w);
        float dz = ray_z - scene_lin;
        if (dz > 0.01f * ray_z) { // behind on-screen geometry: occluded (no thickness limit, fewer leaf-gap misses)
            float3 hit_albedo = g_albedo_tex.SampleLevel(g_point_clamp_sampler, suv, 0.0f).rgb;
            float3 hit_n = normalize(g_normal_tex.SampleLevel(g_point_clamp_sampler, suv, 0.0f).xyz);
            float3 hit_irr = g_irradiance_cubemap.SampleLevel(g_linear_clamp_sampler, hit_n, 0.0f).rgb;
            float2 border = min(suv, 1.0f - suv);
            float conf = saturate(min(border.x, border.y) / 0.08f);
            return float4(hit_albedo * hit_irr, conf);
        }
    }
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// Sun light focused by the waves onto an underwater surface at `world_pos` (scales the direct sun
// term). The sun ray is traced back up to the sea surface; zero above water or past max depth.
float3 underwater_caustics(float3 world_pos, float3 L_sun) {
    // The nearest water surface above the point whose region covers it.
    uint body = kMaxWaterFxBodies;
    float depth = 1e30f;
    uint count = min(uint(fx_count.x), kMaxWaterFxBodies);
    for (uint i = 0; i < count; ++i) {
        float d = fx_bodies[i].caustics.x - world_pos.y;
        if ((fx_bodies[i].caustics.y > 0.0f || float(i) + 1.0f == fx_ripple0.w) && d > 0.0f && d < depth &&
            water_region_weight(world_pos.xz, fx_bodies[i].rect, fx_bodies[i].disc) > 0.0f) {
            body = i;
            depth = d;
        }
    }
    if (body >= kMaxWaterFxBodies) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    WaterFxBody b = fx_bodies[body];
    if (depth >= b.caustics.w) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float t = b.absorption.w;
    float2 xz = world_pos.xz + L_sun.xz / max(L_sun.y, 0.05f) * depth;
    float lap = 0.0f;
    if (b.wind.z > 0.5f) {
        [unroll]
        for (uint c = 0; c < 3; ++c) {
            float tile = c == 0u ? b.fft.x : (c == 1u ? b.fft.y : b.fft.z);
            lap += g_fft_slope_div.SampleLevel(g_linear_repeat_sampler, float3(xz / tile, float(c)), 0.0f).x;
        }
    } else {
        lap = gerstner_sample(b.waves, xz, t, 0.0f).slope_div;
    }
    float caustic = caustic_pattern(xz, t, b.wind.xy, b.caustics.z) * caustic_focus(lap, depth);
    // Fade in below the waterline (no seam at the shore) and out toward the max depth.
    float fade = saturate(depth * 4.0f) * saturate((b.caustics.w - depth) / (0.3f * b.caustics.w)) *
                 water_region_weight(world_pos.xz, b.rect, b.disc);
    if (float(body) + 1.0f == fx_ripple0.w) {
        // Ripples: brighter and darker sunlight on the bed (it averages to 1, so this can be negative)
        // that also modulates the caustic pattern. Shallower than the focus depth it spreads less.
        float2 uv = (world_pos.xz - fx_ripple1.xy * depth - fx_ripple0.xy) * fx_ripple0.z;
        if (all(uv > 0.0f) && all(uv < 1.0f)) {
            float light = g_ripple_light.SampleLevel(g_linear_clamp_sampler, uv, 0.0f).x;
            float gain = max((light - 1.0f) * saturate(depth * fx_ripple1.z) * fx_ripple1.w, -1.0f);
            return exp(-b.absorption.rgb * depth) * (fade * (caustic * (1.0f + gain) * b.caustics.y + gain));
        }
    }
    return exp(-b.absorption.rgb * depth) * (caustic * fade * b.caustics.y);
}

[shader("vertex")]
FullscreenOutput vs_main(uint vertex_id : SV_VulkanVertexID) {
    FullscreenOutput output;
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.uv = uv;
    output.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return output;
}

[shader("fragment")]
float4 fs_main(FullscreenOutput input) : SV_Target0 {
    float2 uv = input.uv;
    float depth = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    float4 normal_sample = g_normal_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);

    // Background / sky pixel
    if (is_far_depth(depth) || normal_sample.w < 0.1f) {
        float3 far_world = reconstruct_world_pos(uv, kFarDepth);
        float3 ray_dir = normalize(far_world - camera_pos_near.xyz);
        if ((flags & 4u) != 0u) {
            float3 env = g_env_cubemap.SampleLevel(g_linear_clamp_sampler, ray_dir, 0.0f).rgb;
            // A custom HDRI is the visible skybox at its authored radiance.
            // sky_params.rgb (SkyAtmosphere sky_intensity * sky_tint) scales the background only.
            return float4(env * (((flags & 8u) != 0u) ? 1.0f : 0.25f) * sky_params.rgb, 1.0f);
        }
        float sky_t = clamp(ray_dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
        float3 sky_bg = lerp(float3(0.03f, 0.04f, 0.05f), float3(0.08f, 0.13f, 0.22f), sky_t);
        return float4(sky_bg * sky_params.rgb, 1.0f);
    }

    float4 albedo_sample = g_albedo_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    float3 albedo = albedo_sample.rgb;
    float material_ao = albedo_sample.a; // 1 except where a material has an occlusion map
    float4 rm_sample = g_roughness_metallic_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    float emissive_strength = rm_sample.r;
    float roughness = clamp(rm_sample.g, 0.04f, 1.0f);
    float metallic = clamp(rm_sample.b, 0.0f, 1.0f);

    float3 N = normalize(normal_sample.xyz);
    float3 world_pos = reconstruct_world_pos(uv, depth);
    float3 V = normalize(camera_pos_near.xyz - world_pos);
    float3 L_sun = normalize(sun_dir_far.xyz);

    float3 view_pos = mul(view, float4(world_pos, 1.0f)).xyz;
    float view_depth = max(-view_pos.z, YR_NEAR(camera_pos_near.w));

    float NdotV = max(dot(N, V), 0.0f);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    bool has_ibl = (flags & 4u) != 0u;

    // Split-sum DFG terms. Ess = dfg.x + dfg.y is the single-scatter GGX albedo; the missing
    // 1 - Ess is the energy rough surfaces lose without multiple scattering.
    float2 dfg = has_ibl ? g_brdf_lut.SampleLevel(g_linear_clamp_sampler, float2(NdotV, roughness), 0.0f)
                         : float2(1.0f, 0.0f);
    float Ess = clamp(dfg.x + dfg.y, 0.05f, 1.0f);
    float3 energy_comp = 1.0f + F0 * (1.0f / Ess - 1.0f); // Turquin 2019

    // 0. Ambient occlusion first (GTAO, bilateral upsample): micro-shadowing needs it for the sun.
    float ao = 1.0f;
    if ((flags & 2u) != 0u) {
        ao = clamp(sample_gtao_bilateral(uv, depth, N), 0.0f, 1.0f);
    }

    // 1. Direct sun lighting: CSM PCSS soft shadows + screen-space contact shadows
    float noise = interleaved_gradient_noise(input.position.xy);
    float shadow = 1.0f;
    if (dot(N, L_sun) > 0.0f) {
        shadow = evaluate_csm_shadow(world_pos, N, L_sun, view_depth, noise * 2.0f * PI);
        if (sun_radiance_shadows.w >= 0.5f && shadow > 0.0f && contact_shadow_max_length > 0.0f) {
            shadow *= evaluate_contact_shadow(world_pos, N, L_sun, view_depth, noise);
        }
    }
    float cloud_shadow = sample_cloud_shadow(g_cloud_shadow, g_linear_clamp_sampler, cloud_shadow_params,
                                             cloud_shadow_base.x, world_pos, L_sun);
    shadow *= cloud_shadow;
    // Micro-shadowing (ECR-G09): AO also occludes the direct sun in crevices.
    float micro_shadow = 1.0f;
    if (micro_shadow_intensity > 0.0f) {
        float micro = saturate(abs(dot(N, L_sun)) + 2.0f * ao * ao - 1.0f);
        micro_shadow = lerp(1.0f, micro, saturate(micro_shadow_intensity));
    }
    float3 Lo = evaluate_pbr_direct_ms(
        N, V, L_sun, sun_radiance_shadows.rgb, albedo, metallic, roughness, energy_comp) * (shadow * micro_shadow);
    float sun_ndotl = dot(N, L_sun);
    if (fx_count.x > 0.5f && sun_ndotl > 0.0f && shadow > 0.0f) {
        // Diffuse sun light concentrated by the waves; shadowed and absorbed (red first) like the sun.
        Lo += underwater_caustics(world_pos, L_sun) * sun_radiance_shadows.rgb *
              (shadow * sun_ndotl * (1.0f - metallic) / PI) * albedo;
        if (fx_ripple0.w > 0.5f) {
            Lo = max(Lo, float3(0.0f, 0.0f, 0.0f));
        }
    }
    float translucency = saturate(1.0f - rm_sample.a);
    // Leaf transmission (PostProcessVolume.foliage_transmission, 0 = the previous term): light
    // through a leaf is pigment-tinted (thin_transmission_tint).
    float3 transmit_albedo = ssr_params.y > 0.0f ? thin_transmission_tint(albedo, ssr_params.y) : albedo;
    if (translucency > 0.0f) {
        // Back-lit side: shadow the transmitted light from the sun-facing side of the sheet.
        float back_shadow = dot(N, L_sun) > 0.0f
                                ? shadow
                                : evaluate_csm_shadow(world_pos, -N, L_sun, view_depth, noise * 2.0f * PI) * cloud_shadow;
        Lo += evaluate_thin_translucency(N, V, L_sun, sun_radiance_shadows.rgb, transmit_albedo, metallic,
                                         translucency) * back_shadow;
    }

    // 2. Direct point lights
    for (uint i = 0; i < point_light_count; ++i) {
        PointLightGpu pl = g_point_lights[i];
        float3 to_light = pl.position_radius.xyz - world_pos;
        float dist_sq = dot(to_light, to_light);
        float radius = max(pl.position_radius.w, 0.01f);
        float dist = sqrt(max(dist_sq, 1e-6f));
        if (dist < radius) {
            float3 L = to_light / dist;
            float ratio = dist / radius;
            float ratio2 = ratio * ratio;
            float window = saturate(1.0f - ratio2 * ratio2);
            float atten = (window * window) / (dist_sq + 1.0f);
            float3 radiance = pl.color_intensity.rgb * pl.color_intensity.w * atten;
            Lo += evaluate_pbr_direct_ms(N, V, L, radiance, albedo, metallic, roughness, energy_comp);
            if (translucency > 0.0f) { // ECR-G04: back-lit foliage glows under point lights too
                Lo += evaluate_thin_translucency(N, V, L, radiance, transmit_albedo, metallic, translucency);
            }
        }
    }

    if ((flags & 64u) != 0u) {
        Lo += g_direct_radiance.SampleLevel(g_point_clamp_sampler, uv, 0.0f).rgb;
    }

    // 3. Ambient occlusion (computed above): multi-bounce diffuse AO, Lagarde specular AO
    float indirect_ao = min(ao, material_ao);
    float3 diffuse_ao = multi_bounce_ao(indirect_ao, albedo);
    float specular_ao = compute_specular_occlusion(NdotV, indirect_ao, roughness);

    // 4. Image-based lighting: split-sum with Fdez-Aguera 2019 multiple-scattering compensation.
    float3 F_r = fresnel_schlick_roughness(NdotV, F0, roughness);
    float3 FssEss = F_r * dfg.x + dfg.y;
    float Ems = 1.0f - Ess;
    float3 F_avg = F0 + (1.0f - F0) / 21.0f;
    float3 FmsEms = Ems * FssEss * F_avg / (1.0f - F_avg * Ems);
    float3 k_D = albedo * (1.0f - metallic) * saturate(1.0f - FssEss - FmsEms);

    float3 ambient = float3(0.0f, 0.0f, 0.0f);
    if (has_ibl) {
        // Alpha: 1 for baked IBL; the dynamic sky's current / round-robin-set luminance ratio.
        float4 irradiance_s = g_irradiance_cubemap.SampleLevel(g_linear_clamp_sampler, N, 0.0f);
        float3 irradiance = irradiance_s.rgb;
        float3 R = reflect(-V, N);
        float mip = roughness * prefilter_max_mip;
        float3 prefiltered = g_prefilter_cubemap.SampleLevel(g_linear_clamp_sampler, R, mip).rgb * irradiance_s.a;
        if ((flags & 32u) != 0u) {
            // Probe GI: traced sky + bounce light with Chebyshev visibility. The probe/sky
            // irradiance ratio also occludes the sky reflection (interiors stop mirroring the sky).
            float4 gi = g_probe_irradiance.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
            float3 probe_irr = gi.rgb / max(sky_params.w, 1e-4f);
            const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
            float spec_vis = saturate(dot(probe_irr, kLum) / max(dot(irradiance, kLum), 1e-4f));
            irradiance = lerp(irradiance, probe_irr, gi.a);
            prefiltered *= lerp(1.0f, spec_vis, gi.a);
        }
        if (ssr_params.x > 0.0f && roughness < 0.85f && rm_sample.a > 0.99f &&
            dot(FssEss, float3(0.2126f, 0.7152f, 0.0722f)) * specular_ao > 0.04f) {
            // Only where the sky reflection is visible enough to matter (grazing roofs, glossy props);
            // thin translucent foliage (rm.a < 1) keeps the sky: its leaf sheen is not a mirror.
            float4 occ = trace_sky_occluder(world_pos, N, R, view_depth, interleaved_gradient_noise(input.position.xy + 17.0f));
            float w = occ.a * ssr_params.x * (1.0f - smoothstep(0.55f, 0.85f, roughness));
            prefiltered = lerp(prefiltered, occ.rgb, w);
        }
        ambient = ((FmsEms + k_D) * irradiance * diffuse_ao + FssEss * prefiltered * specular_ao) * sky_params.w;
        if (translucency > 0.0f && ssr_params.y > 0.0f) {
            // Sky light reaching the back face and crossing the sheet (a leaf seen from below
            // against a bright sky): irradiance from -N, the same AO, pigment-tinted.
            float3 back_irradiance = g_irradiance_cubemap.SampleLevel(g_linear_clamp_sampler, -N, 0.0f).rgb;
            ambient += transmit_albedo * (1.0f - metallic) * back_irradiance * (translucency * ssr_params.y) *
                       diffuse_ao * sky_params.w;
        }
    } else {
        float hemi = N.y * 0.5f + 0.5f;
        float3 hemi_sky = lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), hemi);
        ambient = k_D * hemi_sky * diffuse_ao + F_r * hemi_sky * (1.0f - 0.5f * roughness) * specular_ao;
    }

    // Full-color HDR emissive MRT when present; legacy scalar approximation otherwise.
    float3 emissive = ((flags & 16u) != 0u)
                          ? g_emissive_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f).rgb
                          : albedo * emissive_strength;
    float3 hdr_color = max(Lo + ambient + emissive, float3(0.0f, 0.0f, 0.0f));
    return float4(hdr_color, 1.0f);
}
