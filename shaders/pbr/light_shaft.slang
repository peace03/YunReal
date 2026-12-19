// Item 176 light shaft cards: a cheap, art-directed beam of sunlight (window light, gaps in a
// forest canopy) without volumetric fog. One unit box per shaft, drawn by its far faces (front
// faces culled, no depth test) so it still shows with the camera inside. Each pixel intersects the
// view ray with the box, clips it at the opaque depth and integrates a soft beam profile (light
// travels along local -Y) with drifting dust streaks; the result adds to hdr_lit before TAA.
#include "../common/depth.slang"
#include "../common/proc_noise.slang"

[[vk::binding(0, 0)]]
cbuffer ShaftFrameConstants {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 camera_pos;     // xyz: camera world position, w: time (s)
    float4 inv_resolution; // xy: 1 / render size
};

[[vk::binding(1, 0)]]
cbuffer ShaftConstants {
    float4x4 model;
    float4x4 inv_model;
    float4 radiance;  // rgb: in-scattered radiance per meter of beam (sun-scaled), w: phase g
    float4 shape;     // x softness, y noise strength, z near fade (m), w seed
    float4 axis;      // xyz: light travel direction (world, unit), w: unused
};

[[vk::binding(2, 0)]]
Texture2D<float> g_depth_tex;

struct ShaftVertexOutput {
    float4 position : SV_Position;
};

[shader("vertex")]
ShaftVertexOutput vs_main(float3 position : POSITION) {
    ShaftVertexOutput output;
    output.position = mul(view_proj, mul(model, float4(position, 1.0f)));
    return output;
}

float3 shaft_world(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return h.xyz / max(abs(h.w), 1e-6f);
}

// Beam density at a local point: soft rounded-square cross-section, fade-in at the source (+Y)
// and fade-out toward the far end, dusty streaks along the beam.
float shaft_density(float3 p, float softness, float noise_k, float t, uint seed) {
    float2 c = abs(p.xz) * 2.0f; // 0 centre .. 1 edge
    float edge = max(c.x, c.y) * 0.6f + length(c) * 0.4f;
    float s = max(softness, 0.02f);
    float cross_section = saturate((1.0f - edge) / s);
    cross_section *= cross_section;
    float along = p.y + 0.5f; // 0 far end .. 1 source
    float ends = saturate(along * 3.0f) * saturate((1.0f - along) * 12.0f) * lerp(0.55f, 1.0f, along);
    float streak = pn_value3(float3(p.x * 9.0f, p.z * 9.0f, p.y * 0.6f + t * 0.05f), seed);
    float motes = pn_value3(float3(p.xz * 3.0f, p.y * 2.0f - t * 0.08f), seed + 1u);
    float n = lerp(1.0f, (0.35f + 1.3f * streak) * (0.7f + 0.6f * motes), saturate(noise_k));
    return cross_section * ends * n;
}

[shader("fragment")]
float4 fs_main(ShaftVertexOutput input) : SV_Target0 {
    int2 pixel = int2(input.position.xy);
    float depth = g_depth_tex.Load(int3(pixel, 0));
    float2 uv = input.position.xy * inv_resolution.xy;
    float3 cam = camera_pos.xyz;
    float3 far_world = shaft_world(uv, depth);
    float scene_dist = is_far_depth(depth) ? 1e9f : length(far_world - cam);
    float3 dir = normalize(far_world - cam);
    if (is_far_depth(depth)) {
        dir = normalize(shaft_world(uv, 0.5f) - cam);
    }

    // Ray / unit box in local space.
    float3 lo = mul(inv_model, float4(cam, 1.0f)).xyz;
    float3 ld = mul((float3x3)inv_model, dir); // not normalized: t stays in world meters
    float3 inv = 1.0f / ld;
    float3 t0 = (float3(-0.5f, -0.5f, -0.5f) - lo) * inv;
    float3 t1 = (float3(0.5f, 0.5f, 0.5f) - lo) * inv;
    float3 tn = min(t0, t1);
    float3 tf = max(t0, t1);
    float t_in = max(max(max(tn.x, tn.y), tn.z), 0.0f);
    float t_out = min(min(min(tf.x, tf.y), tf.z), scene_dist);
    if (!(t_out > t_in)) {
        discard;
    }

    const int kSteps = 8;
    float dt = (t_out - t_in) / float(kSteps);
    // Per-pixel jitter (TAA resolves it) instead of more steps.
    float jitter = pn_hash01(int3(pixel, int(camera_pos.w * 60.0f) & 1023), 91u);
    float sum = 0.0f;
    uint seed = uint(shape.w);
    for (int i = 0; i < kSteps; ++i) {
        float t = t_in + (float(i) + jitter) * dt;
        sum += shaft_density(lo + ld * t, shape.x, shape.y, camera_pos.w, seed);
    }
    float optical = sum * dt;
    // Fade when the camera is inside / very near the beam (no blown-out screen fill).
    float near_fade = saturate(0.35f + t_in / max(shape.z, 1e-3f));
    // Henyey-Greenstein phase relative to isotropic: brighter looking toward the light.
    float g = clamp(radiance.w, 0.0f, 0.9f);
    float cos_t = dot(dir, -axis.xyz);
    float hg = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cos_t, 1e-4f), 1.5f);
    float3 l = radiance.rgb * optical * hg * near_fade;
    return float4(min(l, float3(60000.0f, 60000.0f, 60000.0f)), 1.0f);
}
