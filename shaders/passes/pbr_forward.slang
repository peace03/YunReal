#include "../common/pbr.slang"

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

cbuffer FrameConstants {
    float4x4 view_proj;
    float3 camera_pos;
    float _pad0;
    float3 sun_dir;
    float _pad1;
    float3 sun_color;
    uint aov_mode;
};

cbuffer MaterialConstants {
    float4 base_color;
    float metallic;
    float roughness;
    float _pad2;
    float _pad3;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    float4 world_pos = float4(input.position, 1.0f);
    output.world_pos = world_pos.xyz;
    output.position = mul(view_proj, world_pos);
    output.normal = input.normal;
    output.tangent = input.tangent;
    output.uv0 = input.uv0;
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    float3 N = normalize(input.normal);

    // AOV modes: 0=lit, 1=albedo, 2=normal, 3=roughness_metallic, 4=depth
    if (aov_mode == 1) {
        return float4(base_color.rgb, 1.0f);
    } else if (aov_mode == 2) {
        float3 norm_vis = N * 0.5f + 0.5f;
        return float4(norm_vis, 1.0f);
    } else if (aov_mode == 3) {
        return float4(roughness, metallic, 0.0f, 1.0f);
    } else if (aov_mode == 4) {
        float d = input.position.z / input.position.w;
        return float4(d, d, d, 1.0f);
    }

    // 0 = lit
    float3 V = normalize(camera_pos - input.world_pos);
    float3 L = normalize(sun_dir);
    float3 direct = evaluate_pbr_direct(N, V, L, sun_color, base_color.rgb, metallic, roughness);
    float3 ambient = float3(0.03f, 0.03f, 0.03f) * base_color.rgb;
    return float4(direct + ambient, base_color.a);
}
