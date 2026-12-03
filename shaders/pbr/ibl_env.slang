#include "../atmosphere/atmosphere_common.slang"

static const float PI = 3.14159265358979323846f;

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[[vk::binding(0, 0)]]
cbuffer IblEnvConstants {
    uint face_index;
    uint preset_id;
    float sun_intensity;
    float pad0;
    float3 sun_dir;
    float pad1;
    AtmosphereGpu atmo; // fs_sky only
    float4 cloud;       // fs_sky: x = overcast blend
};

// Equirectangular source for custom HDRI bakes (fs_equirect only).
[[vk::binding(1, 0)]]
Texture2D<float4> g_equirect;
[[vk::binding(2, 0)]]
SamplerState g_equirect_sampler;

float3 cubemap_direction(uint face, float2 uv) {
    float s = uv.x * 2.0f - 1.0f;
    float t = 1.0f - uv.y * 2.0f;
    if (face == 0) return normalize(float3( 1.0f,  t, -s));
    if (face == 1) return normalize(float3(-1.0f,  t,  s));
    if (face == 2) return normalize(float3( s,  1.0f, -t));
    if (face == 3) return normalize(float3( s, -1.0f,  t));
    if (face == 4) return normalize(float3( s,  t,  1.0f));
    return normalize(float3(-s,  t, -1.0f));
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
    float3 dir = cubemap_direction(face_index, input.uv);
    float3 sun_l = normalize(sun_dir);
    float up = clamp(dir.y, -1.0f, 1.0f);
    float sky_t = pow(clamp(up, 0.0f, 1.0f), 0.55f);
    float ground_t = clamp(-up, 0.0f, 1.0f);

    float3 zenith_color;
    float3 horizon_color;
    float3 ground_color;
    float3 sun_color;

    if (preset_id == 1) {
        // Sunset preset
        zenith_color = float3(0.06f, 0.08f, 0.22f);
        horizon_color = float3(0.95f, 0.42f, 0.18f);
        ground_color = float3(0.05f, 0.04f, 0.04f);
        sun_color = float3(1.0f, 0.65f, 0.35f);
    } else if (preset_id == 2) {
        // Neutral studio preset
        zenith_color = float3(0.55f, 0.58f, 0.62f);
        horizon_color = float3(0.32f, 0.34f, 0.36f);
        ground_color = float3(0.10f, 0.10f, 0.11f);
        sun_color = float3(1.0f, 0.99f, 0.97f);
    } else {
        // Default daylight physical sky preset
        zenith_color = float3(0.12f, 0.28f, 0.62f);
        horizon_color = float3(0.58f, 0.70f, 0.85f);
        ground_color = float3(0.09f, 0.08f, 0.07f);
        sun_color = float3(1.0f, 0.95f, 0.85f);
    }

    float3 sky = lerp(horizon_color, zenith_color, sky_t);
    float3 env = (up >= 0.0f) ? sky : lerp(horizon_color * 0.45f, ground_color, pow(ground_t, 0.6f));

    // Soft Mie scattering halo and crisp solar disk
    float sun_dot = max(dot(dir, sun_l), 0.0f);
    float mie_halo = pow(sun_dot, 16.0f) * 0.35f;
    float sun_disk = smoothstep(0.9985f, 0.9996f, sun_dot) * sun_intensity;
    env += sun_color * (mie_halo + sun_disk);

    return float4(max(env, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}

// Longitude from +X toward +Z, latitude 0 at +Y (top row of the image = straight up).
[shader("fragment")]
float4 fs_equirect(FullscreenOutput input) : SV_Target0 {
    float3 dir = cubemap_direction(face_index, input.uv);
    float2 uv = float2(atan2(dir.z, dir.x) / (2.0f * PI) + 0.5f, acos(clamp(dir.y, -1.0f, 1.0f)) / PI);
    float3 env = g_equirect.SampleLevel(g_equirect_sampler, uv, 0.0f).rgb;
    return float4(max(env, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}

// ECR-G07 dynamic env face: the Sky-View LUT (bound as g_equirect) without the sun disc, so the
// direct sun is never counted twice in the specular IBL; clouds grey the upper hemisphere.
[shader("fragment")]
float4 fs_sky(FullscreenOutput input) : SV_Target0 {
    float3 dir = cubemap_direction(face_index, input.uv);
    float3 env = atmo_sky_view_radiance(g_equirect, g_equirect_sampler, atmo, dir);
    if (cloud.x > 0.0f && dir.y > 0.0f) {
        float grey = dot(env, float3(0.2126f, 0.7152f, 0.0722f));
        env = lerp(env, float3(grey, grey, grey) * 0.6f, 0.7f * saturate(cloud.x) * saturate(dir.y * 4.0f));
    }
    return float4(max(env, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}
