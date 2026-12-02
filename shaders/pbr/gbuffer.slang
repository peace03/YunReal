struct GbufferVertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

struct GbufferVertexOutput {
    float4 position : SV_Position;
    float3 world_normal : NORMAL;
    float4 world_tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
    float4 cur_clip : TEXCOORD1;
    float4 prev_clip : TEXCOORD2;
};

struct GbufferFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4; // full-color linear HDR emissive radiance
};

// Same layout without the emissive MRT, for callers that do not provide a gbuffer_emissive target.
struct GbufferLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

[[vk::binding(0, 0)]]
cbuffer GbufferFrameConstants {
    float4x4 view_proj;
    float4x4 prev_view_proj;
    float2 jitter;
    float2 inv_resolution;
};

[[vk::binding(1, 0)]]
cbuffer GbufferDrawConstants {
    float4 base_color_factor;
    float4 pbr_factors;     // x: metallic, y: roughness, z: normal map scale (0 = none), w: use_emissive_map
    float4 emissive_factor; // rgb: emissive color, w: alpha cutoff (0 = opaque)
    uint4 instance_params;  // x: index of this draw's first entry in g_instances
};

struct InstanceData {
    float4x4 model;
    float4x4 prev_model;
    float4x4 normal_matrix;
};

// Every instance of every draw in the pass; a draw reads [instance_params.x, + instance_count).
[[vk::binding(7, 0)]]
StructuredBuffer<InstanceData> g_instances;

[[vk::binding(2, 0)]]
Texture2D<float4> g_albedo_tex;

[[vk::binding(3, 0)]]
Texture2D<float4> g_normal_tex;

[[vk::binding(4, 0)]]
Texture2D<float4> g_metallic_roughness_tex;

[[vk::binding(5, 0)]]
Texture2D<float4> g_emissive_tex;

[[vk::binding(6, 0)]]
SamplerState g_material_sampler;

[shader("vertex")]
GbufferVertexOutput vs_main(GbufferVertexInput input, uint instance_id : SV_InstanceID) {
    GbufferVertexOutput output;
    InstanceData inst = g_instances[instance_params.x + instance_id];
    float4x4 model = inst.model;
    float4x4 prev_model = inst.prev_model;
    float4x4 normal_matrix = inst.normal_matrix;
    float4 world_pos = mul(model, float4(input.position, 1.0f));
    float4 prev_world_pos = mul(prev_model, float4(input.position, 1.0f));

    float4 cur_clip = mul(view_proj, world_pos);
    float4 prev_clip = mul(prev_view_proj, prev_world_pos);

    output.position = cur_clip;
    output.cur_clip = cur_clip;
    output.prev_clip = prev_clip;

    float3x3 nmat = (float3x3)normal_matrix;
    float3x3 mmat = (float3x3)model;
    output.world_normal = normalize(mul(nmat, input.normal));
    float3 tw = mul(mmat, input.tangent.xyz);
    float tw_len = length(tw);
    output.world_tangent = float4(tw_len > 1e-5f ? (tw / tw_len) : float3(1.0f, 0.0f, 0.0f),
                                  input.tangent.w >= 0.0f ? 1.0f : -1.0f);
    output.uv0 = input.uv0;
    return output;
}

GbufferFragmentOutput shade_gbuffer(GbufferVertexOutput input) {
    GbufferFragmentOutput output;

    float4 albedo_sample = g_albedo_tex.Sample(g_material_sampler, input.uv0);
    if (emissive_factor.w > 0.0f && albedo_sample.a * base_color_factor.a < emissive_factor.w) {
        discard; // glTF alphaMode MASK (foliage, chains)
    }
    float3 base_color = saturate(base_color_factor.rgb * albedo_sample.rgb);

    float4 mr_sample = g_metallic_roughness_tex.Sample(g_material_sampler, input.uv0);
    float roughness = clamp(pbr_factors.y * mr_sample.g, 0.04f, 1.0f);
    float metallic = clamp(pbr_factors.x * mr_sample.b, 0.0f, 1.0f);

    float3 N = normalize(input.world_normal);
    if (pbr_factors.z != 0.0f) {
        float3 T = input.world_tangent.xyz;
        T = T - N * dot(N, T);
        float t_len = length(T);
        if (t_len > 1e-5f) {
            T /= t_len;
            float3 B = cross(N, T) * input.world_tangent.w;
            float3 ts_normal = g_normal_tex.Sample(g_material_sampler, input.uv0).xyz * 2.0f - 1.0f;
            ts_normal.xy *= pbr_factors.z; // glTF normalTexture.scale
            float3 mapped = normalize(T * ts_normal.x + B * ts_normal.y + N * ts_normal.z);
            if (all(isfinite(mapped))) {
                N = mapped;
            }
        }
    }

    float3 emissive = emissive_factor.rgb;
    if (pbr_factors.w > 0.5f) {
        emissive *= g_emissive_tex.Sample(g_material_sampler, input.uv0).rgb;
    }
    emissive = max(emissive, float3(0.0f, 0.0f, 0.0f));
    // Legacy scalar kept in roughness_metallic.r for consumers without the emissive MRT.
    float emissive_strength = saturate(max(emissive.r, max(emissive.g, emissive.b)));

    float2 cur_ndc = input.cur_clip.xy / max(abs(input.cur_clip.w), 1e-6f);
    float2 prev_ndc = input.prev_clip.xy / max(abs(input.prev_clip.w), 1e-6f);
    float2 cur_uv = float2(cur_ndc.x * 0.5f + 0.5f, 0.5f - cur_ndc.y * 0.5f) - jitter * inv_resolution;
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);

    output.albedo = float4(base_color, 1.0f);
    output.normal = float4(N, 1.0f);
    output.roughness_metallic = float4(emissive_strength, roughness, metallic, 1.0f);
    output.velocity = cur_uv - prev_uv;
    output.emissive = float4(min(emissive, float3(60000.0f, 60000.0f, 60000.0f)), 1.0f); // half-float max
    return output;
}

[shader("fragment")]
GbufferFragmentOutput fs_main(GbufferVertexOutput input) {
    return shade_gbuffer(input);
}

[shader("fragment")]
GbufferLegacyFragmentOutput fs_main_legacy(GbufferVertexOutput input) {
    GbufferFragmentOutput full = shade_gbuffer(input);
    GbufferLegacyFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    return output;
}
