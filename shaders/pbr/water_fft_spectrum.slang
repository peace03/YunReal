// ECR-G05 FFT waves, pass 1: h0(k) -> h(k, t) and the derivative spectra of every cascade.
// Each output channel pair packs two real fields A + iB (the inverse FFT of two Hermitian spectra):
//   spec0 = (h + i Dx, Dz + i Dxz), spec1 = (dh/dx + i dh/dz, Dxx + i Dzz)
// with Dx = i kx/|k| h (toward the crests), dh/dx = i kx h, Dxx = -kx^2/|k| h, ...

[[vk::binding(0, 0)]]
cbuffer FftConstants {
    float4 lengths_time; // xyz: cascade lengths (m), w: wrapped wave clock (s)
    float4 params;       // x: wave speed scale, y: FFT axis
    float4 weather;      // x: item 181 amplitude scale of h(k, t)
};

[[vk::binding(1, 0)]] Texture2DArray<float4> g_h0; // xy: h0(k), zw: conj(h0(-k))
[[vk::image_format("rgba32f")]] [[vk::binding(2, 0)]] RWTexture2DArray<float4> g_spec0;
[[vk::image_format("rgba32f")]] [[vk::binding(3, 0)]] RWTexture2DArray<float4> g_spec1;

static const float kTwoPi = 6.28318530718f;
static const float kRepeatSeconds = 240.0f; // water::kRepeatSeconds

float2 cmul(float2 a, float2 b) {
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

// i * z
float2 times_i(float2 z) {
    return float2(-z.y, z.x);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    float tile = id.z == 0u ? lengths_time.x : (id.z == 1u ? lengths_time.y : lengths_time.z);
    float2 k = (float2(id.xy) - 128.0f) * (kTwoPi / tile);
    float kl = length(k);
    float4 h0 = g_h0.Load(int4(int3(id), 0));
    // omega = sqrt(g k) snapped to multiples of 2 pi / 240 s (same rule as the Gerstner waves), so
    // the phase is 2 pi frac(q t / 240) and wraps seamlessly with the wave clock.
    float step = kTwoPi / kRepeatSeconds;
    float q = (kl > 0.0f && params.x > 0.0f) ? max(round(sqrt(9.81f * kl) * params.x / step), 1.0f) : 0.0f;
    float phase = kTwoPi * frac(q * lengths_time.w / kRepeatSeconds);
    float2 e = float2(cos(phase), sin(phase));
    float2 h = (cmul(h0.xy, e) + cmul(h0.zw, float2(e.x, -e.y))) * weather.x;
    float inv_k = kl > 1e-6f ? 1.0f / kl : 0.0f;
    float2 ih = times_i(h);
    float2 dx = ih * (k.x * inv_k);
    float2 dz = ih * (k.y * inv_k);
    float2 dxz = -h * (k.x * k.y * inv_k);
    float2 sx = ih * k.x;
    float2 sz = ih * k.y;
    float2 dxx = -h * (k.x * k.x * inv_k);
    float2 dzz = -h * (k.y * k.y * inv_k);
    g_spec0[id] = float4(h + times_i(dx), dz + times_i(dxz));
    g_spec1[id] = float4(sx + times_i(sz), dxx + times_i(dzz));
}
