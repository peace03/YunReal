#include "../common/pbr.slang"
#include "../common/depth.slang"

// 2.5-B3 waterfall: a ribbon along the CPU-resampled path rows (waterfall_math.cpp) drawn over hdr_lit
// after the water bodies, premultiplied-alpha blended, with a manual depth test against the scene
// depth (water surfaces included). Mode 1 draws the pool foam disc at the foot.
//
// Flow: the streak pattern lives in (X, Y) = (meters across at the lip, v0 * travel time). A material
// point keeps dY/dt = v0 all the way down, so the sheet's flow is uniform in pattern space while the
// physical streak length grows with v(s) / v0 (gravity stretch). A low-frequency lateral flowmap bends
// the flow; two phases half a cycle apart, each reset while its triangle weight is zero, hide the
// reset (Vlachos 2010, "Water Flow in Portal 2"; Valve L4D2 river shader).

[[vk::binding(0, 0)]]
cbuffer WaterfallConstants {
    float4x4 view_proj;
    float4x4 light_view_proj[4];
    float4 camera_pos_near;   // xyz: camera, w: near
    float4 sun_dir_far;       // xyz: toward the sun, w: far
    float4 sun_radiance_time; // rgb: sun radiance, w: clock (s)
    float4 screen;            // xy: 1 / resolution, z: prefilter max mip, w: flags (asuint)
    float4 sky_params;        // rgb: visible sky scale, w: IBL intensity
    float4 csm_splits;        // 4 cascade far view depths
    float4 csm_params;        // x: cascade count (0 = no shadow), y: shadow texel (uv)
    float4 camera_forward;    // xyz: view direction (view depth = dot(P - cam, fwd))
};

[[vk::binding(1, 0)]]
cbuffer WaterfallDraw {
    float4 draw_params;  // x: rows, y: columns, z: mode (0 sheet, 1 pool disc), w: flow cycle (s)
    float4 look_params;  // x: streak scale (m), y: opacity, z: foam, w: foam depth (m)
    float4 water_tint;   // rgb: thin-water tint, w: lip speed v0 (m/s)
    float4 pool;         // xyz: disc centre, w: radius (m)
    float4 sheet_params; // x: bulge (m), y: total drop (m), z: lip width (m), w: seed
};

struct WaterfallRow {
    float4 pos_flow;      // xyz: centre, w: Y = v0 * travel time (m)
    float4 tangent_speed; // xyz: unit flow direction, w: speed (m/s)
    float4 side_half;     // xyz: unit across axis, w: half width (m)
    float4 normal_drop;   // xyz: unit sheet normal, w: drop below the lip (m)
};

[[vk::binding(2, 0)]] StructuredBuffer<WaterfallRow> g_rows;
[[vk::binding(3, 0)]] Texture2D<float> g_depth;
[[vk::binding(4, 0)]] TextureCube<float4> g_prefilter_cubemap;
[[vk::binding(5, 0)]] TextureCube<float4> g_irradiance_cubemap;
[[vk::binding(6, 0)]] Texture2DArray<float> g_csm;
[[vk::binding(7, 0)]] SamplerState g_linear_clamp;
[[vk::binding(8, 0)]] SamplerState g_point_clamp;
[[vk::binding(9, 0)]] SamplerComparisonState g_shadow_cmp;

static const uint kFlagIbl = 1u;

struct WfVertexOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 flow_dir : TEXCOORD2;  // world flow direction (sheet) / unused (pool)
    float4 flow : TEXCOORD3;      // xy: pattern coords (m), z: u across 0-1 (sheet), w: drop (m)
    float2 speed_ratio : TEXCOORD4; // x: v / v0 (sheet)
};

[shader("vertex")]
WfVertexOutput vs_main(uint vid : SV_VertexID) {
    WfVertexOutput o;
    // Two triangles per quad: corners (0,0) (1,0) (0,1) / (0,1) (1,0) (1,1).
    uint quad = vid / 6u;
    uint corner = vid % 6u;
    uint2 c = uint2(corner == 1u || corner == 4u || corner == 5u ? 1u : 0u,
                    corner == 2u || corner == 3u || corner == 5u ? 1u : 0u);
    if (draw_params.z > 0.5f) {
        float2 q = float2(c) * 2.0f - 1.0f;
        float3 p = pool.xyz + float3(q.x, 0.0f, q.y) * pool.w;
        o.position = mul(view_proj, float4(p, 1.0f));
        o.world_pos = p;
        o.normal = float3(0.0f, 1.0f, 0.0f);
        o.flow_dir = float3(0.0f, 0.0f, 0.0f);
        o.flow = float4(p.x - pool.x, p.z - pool.z, 0.0f, 0.0f);
        o.speed_ratio = float2(1.0f, 0.0f);
        return o;
    }
    uint cols = uint(draw_params.y);
    uint row = quad / cols + c.y;
    float u = (float(quad % cols) + float(c.x)) / float(cols);
    WaterfallRow r = g_rows[row];
    float across = u * 2.0f - 1.0f;
    float3 p = r.pos_flow.xyz + r.side_half.xyz * (across * r.side_half.w) +
               r.normal_drop.xyz * (sheet_params.x * (1.0f - across * across));
    // Bowed cross-section: the normal tilts toward the edges.
    float3 n = normalize(r.normal_drop.xyz - r.side_half.xyz * (2.0f * across * sheet_params.x / max(r.side_half.w, 1e-3f)));
    o.position = mul(view_proj, float4(p, 1.0f));
    o.world_pos = p;
    o.normal = n;
    o.flow_dir = r.tangent_speed.xyz;
    o.flow = float4((u - 0.5f) * sheet_params.z, r.pos_flow.w, u, r.normal_drop.w);
    o.speed_ratio = float2(r.tangent_speed.w / max(water_tint.w, 0.05f), 0.0f);
    return o;
}

float wf_hash(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

// Value noise with its analytic gradient (xy) in [0, 1] (Quilez).
float3 wf_noise_d(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    float2 du = 6.0f * f * (1.0f - f);
    float a = wf_hash(i);
    float b = wf_hash(i + float2(1.0f, 0.0f));
    float c = wf_hash(i + float2(0.0f, 1.0f));
    float d = wf_hash(i + float2(1.0f, 1.0f));
    float v = a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
    float2 g = du * float2(b - a + (a - b - c + d) * u.y, c - a + (a - b - c + d) * u.x);
    return float3(v, g);
}

// Streak density (x) and its gradient (yz) per meter of pattern space: long streaks along the flow
// (Y) plus rounder foam clumps.
// Mean of streak_pattern().x (half the octave weights).
static const float kStreakMean = 0.6f;

float3 streak_pattern(float2 q, float s) {
    float2 k1 = float2(1.0f / s, 0.25f / s);
    float2 k2 = float2(2.3f / s, 0.55f / s);
    float2 k3 = float2(0.9f / s, 0.9f / s);
    float2 k4 = float2(5.0f / s, 0.6f / s);
    float3 a = wf_noise_d(q * k1);
    float3 b = wf_noise_d(q * k2 + 17.3f);
    float3 c = wf_noise_d(q * k3 + 41.7f);
    float3 e = wf_noise_d(q * k4 + 63.1f);
    float v = 0.5f * a.x + 0.35f * b.x + 0.15f * c.x + 0.2f * e.x;
    float2 g = 0.5f * a.yz * k1 + 0.35f * b.yz * k2 + 0.15f * c.yz * k3 + 0.2f * e.yz * k4;
    return float3(v, g);
}

// Two-phase flowmap sample at pattern position q with flow vector `vel` (pattern m/s).
float3 flow_sample(float2 q, float2 vel, float s, float t, float cycle) {
    float ph0 = frac(t / cycle);
    float ph1 = frac(t / cycle + 0.5f);
    float w0 = 1.0f - abs(2.0f * ph0 - 1.0f);
    float w1 = 1.0f - w0;
    float3 a = streak_pattern(q - vel * (ph0 * cycle), s);
    float3 b = streak_pattern(q - vel * (ph1 * cycle) + float2(0.37f, 0.61f) * s * 3.0f, s);
    // Variance-preserving blend: the mid-cycle mix of two independent samples keeps its contrast.
    float3 m = a * w0 + b * w1;
    float k = rsqrt(max(w0 * w0 + w1 * w1, 1e-4f));
    return float3((m.x - kStreakMean) * k + kStreakMean, m.yz * k);
}

float wf_shadow(float3 P, float3 N, float view_depth) {
    uint count = uint(csm_params.x);
    if (count == 0u) {
        return 1.0f;
    }
    uint c = count - 1u;
    [unroll]
    for (uint i = 0; i < 3u; ++i) {
        if (i + 1u < count && view_depth <= csm_splits[i]) {
            c = min(c, i);
        }
    }
    float uv_per_world = max(0.5f * length(light_view_proj[c][0].xyz), 1e-6f);
    float ndc_per_world = max(length(light_view_proj[c][2].xyz), 1e-6f);
    float texel_world = csm_params.y / uv_per_world;
    float4 sc = mul(light_view_proj[c], float4(P + N * (2.0f * texel_world), 1.0f));
    float3 ndc = sc.xyz / max(abs(sc.w), 1e-6f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    if (any(uv <= 0.001f) || any(uv >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f) {
        return 1.0f;
    }
    float cmp_z = saturate(ndc.z - ndc_per_world * texel_world * 1.5f);
    float2 o = float2(csm_params.y, csm_params.y);
    float lit = g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + o * float2(-0.5f, -0.5f), float(c)), cmp_z) +
                g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + o * float2(0.5f, -0.5f), float(c)), cmp_z) +
                g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + o * float2(-0.5f, 0.5f), float(c)), cmp_z) +
                g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + o * float2(0.5f, 0.5f), float(c)), cmp_z);
    return lit * 0.25f;
}

float3 wf_ambient(float3 N) {
    if ((asuint(screen.w) & kFlagIbl) != 0u) {
        return g_irradiance_cubemap.SampleLevel(g_linear_clamp, N, 0.0f).rgb * sky_params.w;
    }
    return float3(0.12f, 0.15f, 0.2f);
}

float3 wf_sky(float3 R) {
    if ((asuint(screen.w) & kFlagIbl) != 0u) {
        float spec_scale = g_irradiance_cubemap.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).a;
        return g_prefilter_cubemap.SampleLevel(g_linear_clamp, R, 0.15f * screen.z).rgb * spec_scale * sky_params.rgb;
    }
    return lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), R.y * 0.5f + 0.5f) * sky_params.rgb;
}

// Aerated foam radiance: bright multiple-scattering white lit from both sides (wrap + transmission).
float3 foam_radiance(float3 N, float3 V, float3 L, float3 sun, float shadow) {
    float ndl = dot(N, L);
    float wrap = saturate((ndl + 0.5f) / 1.5f);
    float through = saturate(-ndl) * 0.35f * pow(saturate(dot(-V, L)), 2.0f);
    float3 amb = 0.5f * (wf_ambient(N) + wf_ambient(-N));
    return 0.85f * (amb + sun * shadow * (wrap + through) / PI);
}

[shader("fragment")]
float4 fs_main(WfVertexOutput input) : SV_Target0 {
    float2 suv = input.position.xy * screen.xy;
    float3 P = input.world_pos;
    float3 V = normalize(camera_pos_near.xyz - P);
    float view_depth = dot(P - camera_pos_near.xyz, camera_forward.xyz);

    // Manual depth test against the scene (water surfaces included) + contact gap.
    float d = g_depth.SampleLevel(g_point_clamp, suv, 0.0f);
    float gap = 1e6f;
    if (!is_far_depth(d)) {
        float scene_lin = linearize_scene_depth(d, camera_pos_near.w, sun_dir_far.w, 1e-6f);
        gap = scene_lin - view_depth;
        if (gap < -0.02f) {
            discard;
        }
    }
    float t = sun_radiance_time.w;
    float cycle = max(draw_params.w, 0.05f);
    float s = max(look_params.x, 0.02f);
    float v0 = max(water_tint.w, 0.05f);
    float3 L = normalize(sun_dir_far.xyz);
    float3 sun = sun_radiance_time.rgb;
    bool pool_mode = draw_params.z > 0.5f;

    float3 N = input.normal;
    float3 color;
    float alpha;
    if (pool_mode) {
        // Foam spreading radially from the plunge point: the same two-phase flowmap with a radial
        // velocity that slows down with distance.
        float2 q = input.flow.xy;
        float r = length(q);
        float R = max(pool.w, 1e-3f);
        if (r > R) {
            discard;
        }
        float2 dir = r > 1e-4f ? q / r : float2(0.0f, 0.0f);
        float2 vel = dir * (0.6f * v0 * (1.0f - 0.7f * r / R) + 0.15f);
        float3 f = flow_sample(q, vel, s * 1.4f, t, cycle * 1.7f);
        float fade = 1.0f - smoothstep(0.25f * R, R, r);
        float dens = saturate((f.x - kStreakMean + 0.15f) * 2.4f + 0.55f * (1.0f - r / R));
        alpha = saturate(dens * fade * look_params.z * 1.2f);
        N = normalize(float3(-f.y * 0.05f, 1.0f, -f.z * 0.05f));
        float shadow = wf_shadow(P, N, view_depth);
        color = foam_radiance(N, V, L, sun, shadow);
    } else {
        float u = input.flow.z;
        float drop = input.flow.w;
        // Flowmap: lateral meander (low-frequency field) on top of the uniform pattern-space fall.
        float2 q = input.flow.xy;
        float2 meander = float2(wf_noise_d(q * float2(0.25f, 0.08f) / s + 7.7f).x - 0.5f, 0.0f);
        float2 vel = float2(meander.x * 0.8f * v0, v0);
        float3 f = flow_sample(q, vel, s, t, cycle);
        float aer = saturate(look_params.z * (1.0f - exp(-drop / 1.2f)));
        // Streak density: dense foam ropes and thin glassy gaps between them.
        float dens = saturate((f.x - kStreakMean + 0.18f) * 3.0f);
        // Frayed edges (thin water frays further in) and a soft start where the water leaves the path top.
        float edge = 1.0f - abs(2.0f * u - 1.0f);
        float fray = smoothstep(0.0f, 0.1f + 0.4f * (1.0f - dens), edge);
        float coverage = lerp(0.6f, 1.0f, aer) * lerp(0.15f, 1.0f, dens);
        alpha = saturate(look_params.y * coverage * fray) * smoothstep(0.0f, 0.5f, drop);
        // Streak relief: pattern gradient across the sheet and down the (stretched) flow.
        float3 side = normalize(cross(input.flow_dir, N));
        float stretch = max(input.speed_ratio.x, 1.0f);
        N = normalize(N - 0.35f * s * (f.y * side + (f.z / stretch) * input.flow_dir));
        if (dot(N, V) < 0.0f) {
            N = -N;
        }
        float shadow = wf_shadow(P, N, view_depth);
        float white = saturate(aer * (0.1f + 1.0f * dens));
        float3 foam_c = foam_radiance(N, V, L, sun, shadow) * lerp(0.7f, 1.1f, dens);
        // Thin glassy water: sky / sun reflection plus tinted transmitted light.
        float ndv = saturate(dot(N, V));
        float F = 0.02f + 0.98f * pow(1.0f - ndv, 5.0f);
        float3 R = reflect(-V, N);
        float3 H = normalize(V + L);
        float spec = pow(saturate(dot(N, H)), 180.0f) * 6.0f * shadow;
        float3 glass = F * wf_sky(R) + spec * sun * F + water_tint.rgb * 0.35f * (wf_ambient(N) + sun * shadow * saturate(dot(N, L)) / PI);
        color = lerp(glass, foam_c, white);
        alpha = lerp(alpha * 0.55f, alpha, white);
    }
    // Contact foam where the water meets rocks or the pool, and a soft intersection edge.
    // (The pool disc lies on the surface it foams over: no contact band there.)
    float contact = !pool_mode && look_params.w > 0.0f && gap < 1e5f ? 1.0f - smoothstep(0.0f, look_params.w, gap) : 0.0f;
    if (contact > 0.0f) {
        float shadow = wf_shadow(P, N, view_depth);
        color = lerp(color, foam_radiance(N, V, L, sun, shadow), contact);
        alpha = max(alpha, contact * saturate(look_params.z + 0.2f));
    }
    alpha *= saturate((gap + 0.02f) / 0.08f);
    color = clamp(color, float3(0.0f, 0.0f, 0.0f), float3(60000.0f, 60000.0f, 60000.0f));
    return float4(color * alpha, alpha);
}
