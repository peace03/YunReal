#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer TonemapConstants {
    uint width;
    uint height;
    float exposure_scale;
    float bloom_intensity;
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_hdr;

[[vk::binding(2, 0)]]
Texture2D<float4> bloom_tex;

[[vk::binding(3, 0)]]
SamplerState linear_clamp;

[[vk::binding(4, 0)]]
[[vk::image_format("rgba8")]]
RWTexture2D<float4> out_ldr;

// Troy Sobotka AgX tonemapping (Rec.709 inset, log2 encoding, 6th-order contrast curve, outset).
float3 agx_default_contrast_approx(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5f    * x4 * x2
           - 40.14f   * x4 * x
           + 31.96f   * x4
           - 6.868f   * x2 * x
           + 0.4298f  * x2
           + 0.1191f  * x
           - 0.00232f;
}

float3 tonemap_agx_linear(float3 color) {
    static const float3x3 kAgxInset = float3x3(
        0.842479062253094f,  0.0784335999999992f, 0.0792237451477643f,
        0.0423282422610123f, 0.878468636469772f,  0.0791661274605434f,
        0.0423756549057051f, 0.0784336f,          0.879142973793104f
    );
    static const float3x3 kAgxOutset = float3x3(
         1.19687900512017f,   -0.0980208811401368f, -0.0990297440797205f,
        -0.0528968517574562f,  1.15190312990417f,   -0.0989611768448433f,
        -0.0529716355144438f, -0.0980434501171241f,  1.15107367264116f
    );

    const float kMinEv = -12.47393f;
    const float kMaxEv = 4.026069f;

    float3 val = mul(kAgxInset, max(color, 0.0f));
    val = clamp(log2(max(val, 1e-10f)), kMinEv, kMaxEv);
    val = (val - kMinEv) / (kMaxEv - kMinEv);
    val = agx_default_contrast_approx(val);
    val = mul(kAgxOutset, val);
    val = saturate(val);
    // AgX contrast curve output is display-referred (~2.2); guard against pow(0, y) UB in SPIR-V.
    float3 safe_val = max(val, float3(1e-7f, 1e-7f, 1e-7f));
    float3 linear_rgb = pow(safe_val, float3(2.2f, 2.2f, 2.2f));
    return float3(
        val.r <= 0.0f ? 0.0f : linear_rgb.r,
        val.g <= 0.0f ? 0.0f : linear_rgb.g,
        val.b <= 0.0f ? 0.0f : linear_rgb.b
    );
}

float linear_channel_to_srgb(float c) {
    float x = saturate(c);
    if (x <= 0.0031308f) {
        return x * 12.92f;
    }
    return 1.055f * pow(x, 1.0f / 2.4f) - 0.055f;
}

float3 linear_to_srgb(float3 rgb) {
    return float3(
        linear_channel_to_srgb(rgb.r),
        linear_channel_to_srgb(rgb.g),
        linear_channel_to_srgb(rgb.b)
    );
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_tonemap_agx(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    float3 hdr = sanitize_hdr(src_hdr.Load(int3(gid.xy, 0)).rgb);
    float3 bloom = sanitize_hdr(bloom_tex.SampleLevel(linear_clamp, uv, 0.0f).rgb);

    float3 exposed = max(hdr + bloom * max(bloom_intensity, 0.0f), 0.0f) * max(exposure_scale, 0.0f);
    float3 mapped_linear = tonemap_agx_linear(exposed);
    float3 srgb = linear_to_srgb(mapped_linear);

    out_ldr[gid.xy] = float4(saturate(srgb), 1.0f);
}
