static const float PI = 3.14159265358979323846f;

[[vk::binding(0, 0)]]
cbuffer IblBrdfConstants {
    uint width;
    uint height;
    uint sample_count;
    uint pad0;
};

[[vk::binding(1, 0)]]
[[vk::image_format("rg16f")]]
RWTexture2D<float2> g_brdf_lut;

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

float3 importance_sample_ggx(float2 xi, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0f * PI * xi.x;
    float cos_theta = sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
    float sin_theta = sqrt(max(1.0f - cos_theta * cos_theta, 0.0f));
    return float3(cos(phi) * sin_theta, sin(phi) * sin_theta, cos_theta);
}

float geometry_schlick_ggx_ibl(float NdotV, float roughness) {
    float k = (roughness * roughness) * 0.5f;
    return NdotV / max(NdotV * (1.0f - k) + k, 0.0001f);
}

float geometry_smith_ibl(float NdotV, float NdotL, float roughness) {
    return geometry_schlick_ggx_ibl(NdotV, roughness) * geometry_schlick_ggx_ibl(NdotL, roughness);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }

    float NdotV = (float(tid.x) + 0.5f) / float(width);
    float roughness = (float(tid.y) + 0.5f) / float(height);
    NdotV = max(NdotV, 0.001f);
    roughness = max(roughness, 0.02f);

    float3 V = float3(sqrt(max(1.0f - NdotV * NdotV, 0.0f)), 0.0f, NdotV);

    float A = 0.0f;
    float B = 0.0f;
    uint count = max(sample_count, 64u);

    for (uint i = 0; i < count; ++i) {
        float2 xi = hammersley(i, count);
        float3 H = importance_sample_ggx(xi, roughness);
        float3 L = normalize(2.0f * dot(V, H) * H - V);

        float NdotL = max(L.z, 0.0f);
        float NdotH = max(H.z, 0.0f);
        float VdotH = max(dot(V, H), 0.0f);

        if (NdotL > 0.0f) {
            float G = geometry_smith_ibl(NdotV, NdotL, roughness);
            float G_vis = (G * VdotH) / max(NdotH * NdotV, 0.0001f);
            float Fc = pow(1.0f - VdotH, 5.0f);

            A += (1.0f - Fc) * G_vis;
            B += Fc * G_vis;
        }
    }

    float inv_count = 1.0f / float(count);
    g_brdf_lut[tid.xy] = float2(A * inv_count, B * inv_count);
}
