static const float PI = 3.14159265358979323846f;

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[[vk::binding(0, 0)]]
cbuffer IblIrradianceConstants {
    uint face_index;
    uint phi_steps;
    uint theta_steps;
    uint pad0;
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
    float3 up = (abs(N.y) < 0.999f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 right = normalize(cross(up, N));
    float3 tangent_up = cross(N, right);

    uint n_phi = max(phi_steps, 16u);
    uint n_theta = max(theta_steps, 8u);
    float d_phi = (2.0f * PI) / float(n_phi);
    float d_theta = (0.5f * PI) / float(n_theta);

    float3 irradiance = float3(0.0f, 0.0f, 0.0f);
    float sample_count = 0.0f;

    for (uint i = 0; i < n_phi; ++i) {
        float phi = (float(i) + 0.5f) * d_phi;
        float cos_phi = cos(phi);
        float sin_phi = sin(phi);
        for (uint j = 0; j < n_theta; ++j) {
            float theta = (float(j) + 0.5f) * d_theta;
            float sin_theta = sin(theta);
            float cos_theta = cos(theta);

            float3 tangent_sample = float3(sin_theta * cos_phi, sin_theta * sin_phi, cos_theta);
            float3 sample_vec = tangent_sample.x * right + tangent_sample.y * tangent_up + tangent_sample.z * N;

            float3 env_radiance = g_env_cubemap.SampleLevel(g_linear_sampler, sample_vec, 0.0f).rgb;
            irradiance += env_radiance * cos_theta * sin_theta;
            sample_count += 1.0f;
        }
    }

    irradiance = PI * irradiance / max(sample_count, 1.0f);
    return float4(irradiance, 1.0f);
}
