// ECR-G05 FFT waves, pass 3: undo the centered-k phase ((-1)^(x+y), k index n - N/2) and unpack the
// real fields into the arrays water_surface.slang samples, plus the height Laplacian (caustic focus,
// sampled by deferred_lighting.slang) from central differences of the periodic slope field.
// 2.5-B3 foam persistence (params.w >= 0): y holds this cascade's Jacobian minimum, relaxed back toward
// 1 by params.w per frame (exp(-dt / decay)), so foam stays where a crest broke and fades (tile space:
// the waves move through the tile while the foam stays put, like real whitecap patches).

[[vk::binding(0, 0)]]
cbuffer FftConstants {
    float4 lengths_time;
    float4 params;
    float4 weather;      // x: item 181 amplitude scale of h(k, t)
};

[[vk::image_format("rgba32f")]] [[vk::binding(1, 0)]] RWTexture2DArray<float4> g_spec0;
[[vk::image_format("rgba32f")]] [[vk::binding(2, 0)]] RWTexture2DArray<float4> g_spec1;
[[vk::image_format("rgba16f")]] [[vk::binding(3, 0)]] RWTexture2DArray<float4> g_disp;  // Dx, Dy, Dz, Dxz
[[vk::image_format("rgba16f")]] [[vk::binding(4, 0)]] RWTexture2DArray<float4> g_slope; // dh/dx, dh/dz, Dxx, Dzz
[[vk::image_format("rgba16f")]] [[vk::binding(5, 0)]] RWTexture2DArray<float4> g_slope_div; // x: d2h/dx2 + d2h/dz2

[shader("compute")]
[numthreads(16, 16, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    float sign = ((id.x + id.y) & 1u) != 0u ? -1.0f : 1.0f;
    float4 a = g_spec0[id] * sign;
    float4 b = g_spec1[id] * sign;
    g_disp[id] = float4(a.y, a.x, a.z, a.w);
    g_slope[id] = b;
    // Neighbors have the opposite (-1)^(x+y) sign; the tile is 256 texels of `tile` meters.
    float tile = id.z == 0u ? lengths_time.x : (id.z == 1u ? lengths_time.y : lengths_time.z);
    uint3 xp = uint3((id.x + 1u) & 255u, id.y, id.z);
    uint3 xm = uint3((id.x + 255u) & 255u, id.y, id.z);
    uint3 zp = uint3(id.x, (id.y + 1u) & 255u, id.z);
    uint3 zm = uint3(id.x, (id.y + 255u) & 255u, id.z);
    float diff = g_spec1[xp].x - g_spec1[xm].x + g_spec1[zp].y - g_spec1[zm].y;
    float persist = 0.0f;
    if (params.w >= 0.0f) {
        float lambda = params.z;
        float jxx = 1.0f + lambda * b.z;
        float jzz = 1.0f + lambda * b.w;
        float jxz = lambda * a.w;
        float j = jxx * jzz - jxz * jxz;
        // params.w == 0: reset (first frame, new spectrum, clock jump).
        persist = params.w > 0.0f ? min(j, lerp(1.0f, g_slope_div[id].y, params.w)) : min(j, 1.0f);
    }
    g_slope_div[id] = float4(-sign * diff * (256.0f / (2.0f * tile)), persist, 0.0f, 0.0f);
}
