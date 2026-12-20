// Item 205 (Phase D1-c) forensic hologram, after tone mapping on final_ldr. fs_depth is the depth
// pre-pass (own Reversed-Z depth, fragments behind the scene depth discarded): only the nearest
// hologram surface per pixel survives. fs_color runs with depth GreaterOrEqual against it (= EQUAL here) and adds a Fresnel rim,
// world-space scanlines and a slow flicker, so overlapping hologram layers never stack. Both passes
// share vs_main (identical depth). The comparison mode without pre-pass runs fs_color with the same
// scene-depth discard and no own depth (every surface adds).
#include "../common/depth.slang"

[[vk::binding(0, 0)]]
cbuffer HoloDraw {
    float4x4 view_proj;
    float4x4 model;
    float4 color;      // rgb colour, w intensity
    float4 params;     // x fresnel power, y scanlines per metre, z flicker, w time (s)
    float4 camera_pos; // xyz, w relative depth tolerance
};

[[vk::binding(1, 0)]]
Texture2D<float> g_scene_depth;

struct HoloVaryings {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
};

[shader("vertex")]
HoloVaryings vs_main(float3 position : POSITION, float3 normal : NORMAL) {
    HoloVaryings o;
    float4 w = mul(model, float4(position, 1.0f));
    o.position = mul(view_proj, w);
    o.world = w.xyz;
    o.normal = mul((float3x3)model, normal);
    return o;
}

bool behind_scene(float4 position) {
    float scene = g_scene_depth.Load(int3(int2(position.xy), 0));
    return !is_far_depth(scene) && position.z < scene * (1.0f - camera_pos.w);
}

[shader("fragment")]
void fs_depth(HoloVaryings input) {
    if (behind_scene(input.position)) {
        discard;
    }
}

float hash11(float x) {
    return frac(sin(x * 12.9898f) * 43758.5453f);
}

[shader("fragment")]
float4 fs_color(HoloVaryings input) : SV_Target0 {
    if (behind_scene(input.position)) {
        discard;
    }
    float3 n = normalize(input.normal);
    float3 v = normalize(camera_pos.xyz - input.world);
    float rim = pow(1.0f - saturate(abs(dot(n, v))), max(params.x, 0.1f));
    float t = params.w;
    float line = 0.5f + 0.5f * sin((input.world.y * params.y - t * 2.0f) * 6.2831853f);
    line = pow(line, 12.0f);
    float sweep = frac(input.world.y * 0.35f - t * 0.25f);
    sweep = pow(saturate(1.0f - abs(sweep - 0.5f) * 8.0f), 2.0f);
    float flicker = 1.0f - params.z * hash11(floor(t * 24.0f));
    float k = (0.07f + 1.25f * rim + 0.3f * line + 0.35f * sweep) * flicker * color.w;
    return float4(color.rgb * k, 1.0f);
}
