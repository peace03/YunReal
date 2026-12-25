#include "../common/pbr.slang"
#include "../common/depth.slang"
#include "../common/normal_map.slang"
#include "../common/uv_transform.slang"

// Transparent forward pass (glass, water, alpha-blended surfaces), drawn back-to-front over
// hdr_lit after deferred lighting. Depth is tested in the shader against the opaque G-Buffer
// depth (no depth attachment, no depth write), so the same depth texture can also be sampled for
// screen-space refraction.

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD1;
    float3 world_normal : NORMAL;
    float4 world_tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

[[vk::binding(0, 0)]]
cbuffer TransparentFrameConstants {
    float4x4 view_proj;
    float4x4 view;
    float4 camera_pos_near; // xyz: camera world pos, w: near plane
    float4 sun_dir_far;     // xyz: unit vector TOWARD the sun, w: far plane
    float4 sun_radiance;    // rgb: sun radiance, w: time (seconds)
    float2 inv_resolution;
    float prefilter_max_mip;
    uint flags;             // bit0: has_ibl
    float4 ibl_params;      // x: IBL intensity (SkyAtmosphere.ibl_intensity)
};

[[vk::binding(1, 0)]]
cbuffer TransparentDrawConstants {
    float4 base_color_factor;
    float4 pbr_factors;     // x: metallic, y: roughness, z: normal map scale (0 = none), w: use_emissive_map
    float4 emissive_factor; // rgb: HDR emissive
    float4 transmission;    // x: transmission factor, y: ior, z: absorption distance (m), w: max refraction path (m)
    uint4 instance_params;  // x: index of this draw's first entry in g_instances, y: normal map is BC5
    float4 water_params;    // x: shoreline foam depth (m, 0 = off), y: normal scroll speed (0 = off),
                            // z: SSR share of the specular (0 = off), w: environment specular scale
    float4 uv_matrix;       // material UV transform (uv_transform.slang)
    float4 uv_offset;       // xy: UV offset
};

struct InstanceData {
    float4x4 model;
    float4x4 prev_model;
    float4x4 normal_matrix;
};

[[vk::binding(2, 0)]] Texture2D<float4> g_albedo_tex;
[[vk::binding(3, 0)]] Texture2D<float4> g_normal_tex;
[[vk::binding(4, 0)]] Texture2D<float4> g_metallic_roughness_tex;
[[vk::binding(5, 0)]] Texture2D<float4> g_emissive_tex;
[[vk::binding(6, 0)]] SamplerState g_material_sampler;
[[vk::binding(7, 0)]] StructuredBuffer<InstanceData> g_instances;
[[vk::binding(8, 0)]] Texture2D<float4> g_scene_color; // opaque hdr_lit snapshot
[[vk::binding(9, 0)]] Texture2D<float> g_depth_tex;    // opaque depth
[[vk::binding(10, 0)]] TextureCube<float4> g_prefilter_cubemap;
[[vk::binding(11, 0)]] TextureCube<float4> g_irradiance_cubemap;
[[vk::binding(12, 0)]] Texture2D<float2> g_brdf_lut;
[[vk::binding(13, 0)]] SamplerState g_linear_clamp_sampler;
[[vk::binding(14, 0)]] SamplerState g_point_clamp_sampler;

// ponytail: refraction/absorption path = distance to the opaque surface behind, capped per material
// (transmission.w); a back-face depth prepass would give the true thickness of closed glass objects.

float linear_view_depth(float d) {
    float n = camera_pos_near.w;
    float f = sun_dir_far.w;
    return linearize_scene_depth(d, n, f, 1e-6f);
}

float2 world_to_uv(float3 p, out bool on_screen) {
    float4 clip = mul(view_proj, float4(p, 1.0f));
    float2 ndc = clip.xy / max(abs(clip.w), 1e-6f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    on_screen = clip.w > 1e-4f && all(uv > 0.0f) && all(uv < 1.0f);
    return uv;
}

// Screen-space reflection against the opaque snapshot (same march as water_surface.slang): a
// perspective-correct DDA of 32 jittered steps clipped to the screen, then 5 binary refinements.
// Returns rgb radiance and a = confidence (0 on a miss, off-screen ray or near the screen border).
float2 clip_to_uv(float4 c) {
    float2 ndc = c.xy / c.w;
    return float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
}

float axis_exit(float o, float d) {
    return d > 1e-7f ? (1.0f - o) / d : (d < -1e-7f ? -o / d : 1e6f);
}

bool ssr_behind(float2 uv, float ray_lin, out float scene_lin) {
    float d = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    scene_lin = is_far_depth(d) ? 1e30f : linear_view_depth(d);
    return ray_lin > scene_lin;
}

static const int kGlassSsrSteps = 32;
static const int kGlassSsrRefine = 5;

float4 glass_ssr(float3 P, float3 R, float2 pixel) {
    float near_p = YR_NEAR(camera_pos_near.w);
    float4 c0 = mul(view_proj, float4(P, 1.0f));
    float4 dc = mul(view_proj, float4(R, 0.0f)); // clip-space change per meter along R
    float max_len = min(0.25f * sun_dir_far.w, 200.0f);
    if (dc.w < 0.0f) {
        max_len = min(max_len, (c0.w - 2.0f * near_p) / -dc.w); // stay in front of the near plane
    }
    if (max_len <= 0.0f || c0.w <= near_p) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    float4 c1 = c0 + dc * max_len;
    float2 uv0 = clip_to_uv(c0);
    float2 uv1 = clip_to_uv(c1);
    float a_end = saturate(min(axis_exit(uv0.x, uv1.x - uv0.x), axis_exit(uv0.y, uv1.y - uv0.y)));
    if (a_end * length((uv1 - uv0) / inv_resolution) < 1.0f) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f); // under one pixel of travel (ray toward the camera)
    }
    float inv_w0 = 1.0f / c0.w;
    float inv_w1 = 1.0f / c1.w;
    float da = a_end / float(kGlassSsrSteps);
    // Interleaved gradient noise shifted per ~frame (time) so TAA averages the step jitter.
    float2 jp = pixel + 5.588238f * floor(sun_radiance.w * 60.0f);
    float jitter = frac(52.9829189f * frac(dot(jp, float2(0.06711056f, 0.00583715f))));
    float a_prev = 0.0f;
    float prev_lin = c0.w;
    float lo = 0.0f;
    float hi = -1.0f;
    for (int i = 0; i < kGlassSsrSteps; ++i) {
        float a = (float(i) + jitter) * da;
        float ray_lin = 1.0f / lerp(inv_w0, inv_w1, a);
        float scene_lin;
        if (ssr_behind(lerp(uv0, uv1, a), ray_lin, scene_lin)) {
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
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    for (int r = 0; r < kGlassSsrRefine; ++r) {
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
    return float4(g_scene_color.SampleLevel(g_linear_clamp_sampler, hit_uv, 0.0f).rgb, confidence);
}

[shader("vertex")]
VertexOutput vs_main(VertexInput input, uint instance_id : SV_InstanceID) {
    VertexOutput output;
    InstanceData inst = g_instances[instance_params.x + instance_id];
    float4 world_pos = mul(inst.model, float4(input.position, 1.0f));
    output.position = mul(view_proj, world_pos);
    output.world_pos = world_pos.xyz;
    output.world_normal = normalize(mul((float3x3)inst.normal_matrix, input.normal));
    float3 tw = mul((float3x3)inst.model, input.tangent.xyz);
    float tw_len = length(tw);
    output.world_tangent = float4(tw_len > 1e-5f ? (tw / tw_len) : float3(1.0f, 0.0f, 0.0f),
                                  input.tangent.w >= 0.0f ? 1.0f : -1.0f);
    output.uv0 = input.uv0;
    return output;
}

#ifdef YR_TRANSPARENT_AS_FUNCTION // transparent_fx.slang calls it; Slang crashes on calls to an entry point
float4 shade_transparent(VertexOutput input) {
#else
[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target0 {
#endif
    float2 screen_uv = input.position.xy * inv_resolution;
    float opaque_depth = g_depth_tex.SampleLevel(g_point_clamp_sampler, screen_uv, 0.0f);
    float3 V = normalize(camera_pos_near.xyz - input.world_pos);
    float3 Ng = normalize(input.world_normal);
    // Depth test against opaque geometry; back faces dropped (winding-agnostic culling).
    if (depth_closer(opaque_depth, input.position.z) || dot(Ng, V) < 0.0f) {
        discard;
    }

    float2 uv = apply_uv_transform(input.uv0, uv_matrix, uv_offset.xy);
    float4 base = base_color_factor * g_albedo_tex.Sample(g_material_sampler, uv);
    float4 mr = g_metallic_roughness_tex.Sample(g_material_sampler, uv);
    float roughness = clamp(pbr_factors.y * mr.g, 0.04f, 1.0f);
    float metallic = clamp(pbr_factors.x * mr.b, 0.0f, 1.0f);

    float3 N = Ng;
    if (pbr_factors.z != 0.0f) {
        float3 T = input.world_tangent.xyz - Ng * dot(Ng, input.world_tangent.xyz);
        float t_len = length(T);
        if (t_len > 1e-5f) {
            T /= t_len;
            float3 B = cross(Ng, T) * input.world_tangent.w;
            bool bc5 = instance_params.y != 0u;
            float3 ts = decode_normal_map(g_normal_tex.Sample(g_material_sampler, uv), bc5);
            if (water_params.y > 0.0f) {
                // Two counter-scrolling samples at different scales; summed xy keeps ripples, z renormalises.
                float tsec = sun_radiance.w * water_params.y;
                float3 a = decode_normal_map(g_normal_tex.Sample(g_material_sampler, uv + tsec * float2(0.031f, 0.017f)), bc5);
                float3 b = decode_normal_map(g_normal_tex.Sample(g_material_sampler, uv * 1.7f - tsec * float2(0.023f, 0.029f)), bc5);
                ts = normalize(float3(a.xy + b.xy, max(a.z * b.z, 1e-3f)));
            }
            ts.xy = uv_transform_normal_xy(ts.xy, uv_matrix) * pbr_factors.z;
            float3 mapped = normalize(T * ts.x + B * ts.y + Ng * ts.z);
            if (all(isfinite(mapped))) {
                N = mapped;
            }
        }
    }
    float NdotV = max(dot(N, V), 1e-4f);

    // Dielectric F0 from the IOR (Schlick): 0.04 at ior 1.5, 0.02 for water.
    float ior = max(transmission.y, 1.0f);
    float f0_ior = (ior - 1.0f) / (ior + 1.0f);
    float3 F0 = lerp(float3(f0_ior * f0_ior, f0_ior * f0_ior, f0_ior * f0_ior), base.rgb, metallic);
    float3 F = fresnel_schlick(NdotV, F0);

    bool has_ibl = (flags & 1u) != 0u;
    float3 R = reflect(-V, N);
    float3 hemi_sky = lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), R.y * 0.5f + 0.5f);
    // Irradiance alpha: 1 for baked IBL, the dynamic sky's specular scale otherwise (sky_sh.slang).
    float4 irradiance_s = has_ibl ? g_irradiance_cubemap.SampleLevel(g_linear_clamp_sampler, N, 0.0f)
                                  : float4(hemi_sky, 1.0f);
    float3 prefiltered = has_ibl
        ? g_prefilter_cubemap.SampleLevel(g_linear_clamp_sampler, R, roughness * prefilter_max_mip).rgb * irradiance_s.a
        : hemi_sky;
    float3 irradiance = irradiance_s.rgb;
    float2 dfg = has_ibl ? g_brdf_lut.SampleLevel(g_linear_clamp_sampler, float2(NdotV, roughness), 0.0f)
                         : float2(1.0f, 0.0f);
    if (has_ibl) {
        irradiance *= ibl_params.x;
        prefiltered *= ibl_params.x;
    }
    // Reflection occlusion: canopy and eaves hide part of the sky a window would mirror.
    float3 env_radiance = prefiltered * max(water_params.w, 0.0f);
    if (water_params.z > 0.0f) {
        float4 ssr = glass_ssr(input.world_pos, R, input.position.xy);
        env_radiance = lerp(env_radiance, ssr.rgb, ssr.a * saturate(water_params.z));
    }
    float3 specular_ibl = env_radiance * (F0 * dfg.x + dfg.y);

    // Sun: GGX specular for every surface, Lambert only for the non-transmitted share.
    float3 L = normalize(sun_dir_far.xyz);
    float NdotL = max(dot(N, L), 0.0f);
    float3 h = V + L;
    float3 H = h * rsqrt(max(dot(h, h), 1e-8f));
    float3 F_sun = fresnel_schlick(max(dot(H, V), 0.0f), F0);
    float3 sun_spec = distribution_ggx(N, H, roughness) * geometry_smith(N, V, L, roughness) * F_sun /
                      (4.0f * NdotV * NdotL + 1e-4f) * sun_radiance.rgb * NdotL;
    float3 diffuse = base.rgb * (1.0f - metallic) * (irradiance + sun_radiance.rgb * NdotL / PI);

    float3 emissive = emissive_factor.rgb;
    if (pbr_factors.w > 0.5f) {
        emissive *= g_emissive_tex.Sample(g_material_sampler, uv).rgb;
    }

    float t = saturate(transmission.x) * (1.0f - metallic);
    float alpha = base.a;
    float3 body = diffuse;
    if (t > 0.0f) {
        // Screen-space refraction: bend the view ray by the IOR and march it to the opaque
        // surface behind; refracted samples in front of the glass fall back to the straight view.
        float raw_path = max(linear_view_depth(opaque_depth) - linear_view_depth(input.position.z), 0.0f);
        float path = min(raw_path, max(transmission.w, 1e-3f));
        float3 refr_dir = refract(-V, N, 1.0f / ior);
        if (dot(refr_dir, refr_dir) < 1e-6f) {
            refr_dir = -V;
        }
        bool on_screen = false;
        float2 refr_uv = world_to_uv(input.world_pos + refr_dir * path, on_screen);
        if (!on_screen || depth_closer(g_depth_tex.SampleLevel(g_point_clamp_sampler, refr_uv, 0.0f), input.position.z)) {
            refr_uv = screen_uv;
        }
        float3 background = g_scene_color.SampleLevel(g_linear_clamp_sampler, refr_uv, 0.0f).rgb;
        // Beer-Lambert: base color is the tint reached after absorption_distance meters.
        float3 sigma = -log(clamp(base.rgb, 1e-3f, 1.0f)) / max(transmission.z, 1e-3f);
        float3 transmitted = background * exp(-sigma * path);
        body = lerp(diffuse, transmitted, t);
        if (water_params.x > 0.0f) {
            // Shoreline foam: white lit albedo fading in where the water over the opaque floor is shallow.
            float foam = 1.0f - smoothstep(0.0f, water_params.x, raw_path);
            float3 foam_lit = 0.9f * (irradiance + sun_radiance.rgb * NdotL / PI);
            body = lerp(body, foam_lit, foam * t);
        }
        alpha = 1.0f; // refraction composites the background itself
    }

    float3 color = (1.0f - F) * body + specular_ibl + sun_spec + emissive;
    color = clamp(color, float3(0.0f, 0.0f, 0.0f), float3(60000.0f, 60000.0f, 60000.0f));
    return float4(color, saturate(alpha));
}
