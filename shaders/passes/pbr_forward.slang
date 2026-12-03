#include "../common/pbr.slang"
#include "../common/depth.slang"

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_pos : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

[[vk::binding(0, 0)]]
cbuffer FrameConstants {
    float4x4 view_proj;
    float3 camera_pos;
    float near_plane;
    float3 sun_dir;
    float far_plane;
    float3 sun_color;
    uint aov_mode;
};

[[vk::binding(1, 0)]]
cbuffer MaterialConstants {
    float4x4 model;
    float4x4 normal_matrix;
    float4 base_color;
    float metallic;
    float roughness;
    float _pad0;
    float _pad1;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    float4 world_pos = mul(model, float4(input.position, 1.0f));
    output.world_pos = world_pos.xyz;
    output.position = mul(view_proj, world_pos);
    output.normal = normalize(mul((float3x3)normal_matrix, input.normal));
    output.tangent = input.tangent;
    output.uv0 = input.uv0;
    return output;
}

float3 linear_to_srgb(float3 c) {
    return pow(max(c, 0.0f), 1.0f / 2.2f);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    float3 N = normalize(input.normal);

    // AOV modes: 0=lit, 1=albedo, 2=normal, 3=roughness_metallic, 4=depth, 5=wireframe
    if (aov_mode == 1) {
        return float4(linear_to_srgb(base_color.rgb), 1.0f);
    } else if (aov_mode == 2) {
        return float4(N * 0.5f + 0.5f, 1.0f);
    } else if (aov_mode == 3) {
        return float4(1.0f, roughness, metallic, 1.0f);
    } else if (aov_mode == 4) {
        float z = input.position.z;
        float linear_d = linearize_scene_depth(z, near_plane, far_plane, 1e-4f);
        float vis = clamp(1.0f - (linear_d - 2.5f) / 6.0f, 0.0f, 1.0f);
        return float4(vis, vis, vis, 1.0f);
    } else if (aov_mode == 5) {
        return float4(0.18f, 0.92f, 0.96f, 1.0f);
    }

    // 0 = lit PBR with hemisphere ambient + mirror-like Fresnel sky reflection for metals
    float3 V = normalize(camera_pos - input.world_pos);
    float3 L = normalize(sun_dir);
    float3 direct = evaluate_pbr_direct(N, V, L, sun_color, base_color.rgb, metallic, roughness);

    float hemi = N.y * 0.5f + 0.5f;
    float3 sky_env = lerp(float3(0.08f, 0.07f, 0.06f), float3(0.32f, 0.42f, 0.56f), hemi);
    float3 R = reflect(-V, N);
    float r_hemi = R.y * 0.5f + 0.5f;
    float3 spec_env = lerp(float3(0.10f, 0.09f, 0.08f), float3(0.65f, 0.78f, 0.95f), r_hemi);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), base_color.rgb, metallic);
    float3 F = fresnel_schlick(max(dot(N, V), 0.0f), F0);
    float3 env_diffuse = (1.0f - metallic) * base_color.rgb * sky_env * 0.35f;
    float3 env_spec = spec_env * F * (1.0f - 0.6f * roughness);

    float3 hdr = direct + env_diffuse + env_spec;
    float3 mapped = hdr / (hdr + 1.0f);
    return float4(linear_to_srgb(mapped), base_color.a);
}
