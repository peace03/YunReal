// ECR-G05 FFT waves, pass 3: undo the centered-k phase ((-1)^(x+y), k index n - N/2) and unpack the
// real fields into the arrays water_surface.slang samples.

[[vk::binding(0, 0)]]
cbuffer FftConstants {
    float4 lengths_time;
    float4 params;
};

[[vk::image_format("rgba32f")]] [[vk::binding(1, 0)]] RWTexture2DArray<float4> g_spec0;
[[vk::image_format("rgba32f")]] [[vk::binding(2, 0)]] RWTexture2DArray<float4> g_spec1;
[[vk::image_format("rgba16f")]] [[vk::binding(3, 0)]] RWTexture2DArray<float4> g_disp;  // Dx, Dy, Dz, Dxz
[[vk::image_format("rgba16f")]] [[vk::binding(4, 0)]] RWTexture2DArray<float4> g_slope; // dh/dx, dh/dz, Dxx, Dzz

[shader("compute")]
[numthreads(16, 16, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    float sign = ((id.x + id.y) & 1u) != 0u ? -1.0f : 1.0f;
    float4 a = g_spec0[id] * sign;
    float4 b = g_spec1[id] * sign;
    g_disp[id] = float4(a.y, a.x, a.z, a.w);
    g_slope[id] = b;
}
