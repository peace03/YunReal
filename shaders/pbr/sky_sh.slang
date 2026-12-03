#include "../atmosphere/atmosphere_common.slang"

// ECR-G07 Sky-SH: the Sky-View LUT projected onto L2 spherical harmonics every frame (one 64-thread
// group, 512 equal-solid-angle samples), then evaluated as cosine-convolved irradiance into the
// 32^2 irradiance cube (one fullscreen draw per face). The cube keeps the E / pi convention of
// ibl_irradiance.slang: a constant sky of radiance L stores L.

[[vk::binding(0, 0)]]
cbuffer SkyShConstants {
    AtmosphereGpu atmo;
    float4 constant_radiance; // w > 0: project rgb instead of the LUT (tests)
    float4 cloud;             // x: overcast blend of the upper hemisphere
    uint4 face;               // x: cube face of the irradiance draw, y: bit0 cycle start, bit1 swap
};

[[vk::binding(1, 0)]] Texture2D<float4> g_sky_view;
[[vk::binding(2, 0)]] SamplerState g_linear_clamp;
// [0..8] L2 coefficients, [9] sky DC of the front specular set, [10] of the set in progress,
// [11] x: current / front sky luminance (scales the specular IBL until the next swap).
[[vk::binding(3, 0)]] RWStructuredBuffer<float4> g_sh_out;
[[vk::binding(4, 0)]] StructuredBuffer<float4> g_sh;

static const uint kShThreads = 64u;
static const uint kShPhi = 32u;
static const uint kShCosTheta = 16u;

void sh_basis(float3 d, out float b[9]) {
    b[0] = 0.282095f;
    b[1] = 0.488603f * d.y;
    b[2] = 0.488603f * d.z;
    b[3] = 0.488603f * d.x;
    b[4] = 1.092548f * d.x * d.y;
    b[5] = 1.092548f * d.y * d.z;
    b[6] = 0.315392f * (3.0f * d.z * d.z - 1.0f);
    b[7] = 1.092548f * d.x * d.z;
    b[8] = 0.546274f * (d.x * d.x - d.y * d.y);
}

// Sky radiance used for ambient: the LUT (no sun disc), the upper hemisphere greyed by clouds.
float3 ambient_sky_radiance(float3 d) {
    if (constant_radiance.w > 0.0f) {
        return constant_radiance.rgb;
    }
    float3 l = atmo_sky_view_radiance(g_sky_view, g_linear_clamp, atmo, d);
    if (cloud.x > 0.0f && d.y > 0.0f) {
        float grey = dot(l, float3(0.2126f, 0.7152f, 0.0722f));
        l = lerp(l, float3(grey, grey, grey) * 0.6f, 0.7f * saturate(cloud.x) * saturate(d.y * 4.0f));
    }
    return l;
}

groupshared float3 gs_sh[kShThreads][9];

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_sky_sh(uint3 tid : SV_GroupThreadID) {
    float3 acc[9];
    for (uint k = 0; k < 9u; ++k) {
        acc[k] = float3(0.0f, 0.0f, 0.0f);
    }
    const uint total = kShPhi * kShCosTheta;
    for (uint i = tid.x; i < total; i += kShThreads) {
        float phi = 2.0f * kAtmoPi * (float(i % kShPhi) + 0.5f) / float(kShPhi);
        float ct = 1.0f - 2.0f * (float(i / kShPhi) + 0.5f) / float(kShCosTheta);
        float st = sqrt(max(1.0f - ct * ct, 0.0f));
        float3 d = float3(st * cos(phi), ct, st * sin(phi));
        float3 l = ambient_sky_radiance(d);
        float b[9];
        sh_basis(d, b);
        for (uint k = 0; k < 9u; ++k) {
            acc[k] += l * b[k];
        }
    }
    for (uint k = 0; k < 9u; ++k) {
        gs_sh[tid.x][k] = acc[k];
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid.x < 9u) {
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        for (uint t = 0; t < kShThreads; ++t) {
            sum += gs_sh[t][tid.x];
        }
        // Equal solid angle per sample (uniform cos(theta) x phi grid).
        g_sh_out[tid.x] = float4(sum * (4.0f * kAtmoPi / float(total)), 0.0f);
        if (tid.x == 0u) {
            float3 dc = sum * (4.0f * kAtmoPi / float(total));
            if ((face.y & 1u) != 0u) {
                g_sh_out[10] = float4(dc, 0.0f);
            }
            if ((face.y & 2u) != 0u) {
                g_sh_out[9] = g_sh_out[10];
            }
            const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
            float front = dot(g_sh_out[9].rgb, kLum);
            float ratio = front > 1e-8f ? clamp(dot(dc, kLum) / front, 0.0f, 8.0f) : 1.0f;
            g_sh_out[11] = float4(ratio, 0.0f, 0.0f, 0.0f);
        }
    }
}

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 cube_dir(uint f, float2 uv) {
    float s = uv.x * 2.0f - 1.0f;
    float t = 1.0f - uv.y * 2.0f;
    if (f == 0u) return normalize(float3(1.0f, t, -s));
    if (f == 1u) return normalize(float3(-1.0f, t, s));
    if (f == 2u) return normalize(float3(s, 1.0f, -t));
    if (f == 3u) return normalize(float3(s, -1.0f, t));
    if (f == 4u) return normalize(float3(s, t, 1.0f));
    return normalize(float3(-s, t, -1.0f));
}

[shader("vertex")]
FullscreenOutput vs_main(uint vertex_id : SV_VulkanVertexID) {
    FullscreenOutput o;
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    o.uv = uv;
    o.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return o;
}

// Ramamoorthi & Hanrahan 2001: E(n) = sum A_l L_lm Y_lm(n), A = (pi, 2pi/3, pi/4); stores E / pi.
[shader("fragment")]
float4 fs_irradiance(FullscreenOutput input) : SV_Target0 {
    float3 n = cube_dir(face.x, input.uv);
    float b[9];
    sh_basis(n, b);
    const float a[9] = {kAtmoPi, 2.0944f, 2.0944f, 2.0944f, 0.785398f, 0.785398f, 0.785398f, 0.785398f, 0.785398f};
    float3 e = float3(0.0f, 0.0f, 0.0f);
    for (uint k = 0; k < 9u; ++k) {
        e += a[k] * g_sh[k].rgb * b[k];
    }
    return float4(max(e / kAtmoPi, float3(0.0f, 0.0f, 0.0f)), g_sh[11].x);
}
