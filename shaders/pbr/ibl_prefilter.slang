static const float PI = 3.14159265358979323846f;

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[[vk::binding(0, 0)]]
cbuffer IblPrefilterConstants {
    uint face_index;
    float roughness;
    uint sample_count;
    float env_resolution;
};

[[vk::binding(1, 0)]]
TextureCube<float4> g_env_cubemap;

[[vk::binding(2, 0)]]
SamplerState g_linear_sampler;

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

float radical_inverse_vdc(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10f;
}

float2 hammersley(uint i, uint n) {
    return float2(float(i) / float(n), radical_inverse_vdc(i));
}

float3 importance_sample_ggx(float2 xi, float3 N, float r) {
    float a = max(r * r, 0.001f);
    float phi = 2.0f * PI * xi.x;
    float cos_theta = sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
    float sin_theta = sqrt(max(1.0f - cos_theta * cos_theta, 0.0f));

    float3 H = float3(cos(phi) * sin_theta, sin(phi) * sin_theta, cos_theta);
    float3 up = (abs(N.z) < 0.999f) ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tangent = normalize(cross(up, N));
    float3 bitangent = cross(N, tangent);

    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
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
    float3 N = cubemap_direction(face_index, input.uv);
    float3 R = N;
    float3 V = R;

    if (roughness <= 0.001f) {
        return float4(g_env_cubemap.SampleLevel(g_linear_sampler, R, 0.0f).rgb, 1.0f);
    }

    uint count = max(sample_count, 32u);
    float3 prefiltered_color = float3(0.0f, 0.0f, 0.0f);
    float total_weight = 0.0f;

    for (uint i = 0; i < count; ++i) {
        float2 xi = hammersley(i, count);
        float3 H = importance_sample_ggx(xi, N, roughness);
        float3 L = normalize(2.0f * dot(V, H) * H - V);

        float NdotL = max(dot(N, L), 0.0f);
        if (NdotL > 0.0f) {
            prefiltered_color += g_env_cubemap.SampleLevel(g_linear_sampler, L, 0.0f).rgb * NdotL;
            total_weight += NdotL;
        }
    }

    prefiltered_color /= max(total_weight, 0.0001f);
    return float4(prefiltered_color, 1.0f);
}
