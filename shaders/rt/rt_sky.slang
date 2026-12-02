// Sky / environment lighting seen by the RT passes and the composite. With the baked IBL bound
// it is the same environment, at the same scale, the deferred pass lights the scene with, so
// traced light and the composite's environment estimate agree with the rasterised frame.
// Without IBL an analytic gradient sky stands in.
[[vk::binding(8, 0)]] TextureCube<float4> g_env_cube;        // IBL environment (radiance)
[[vk::binding(9, 0)]] TextureCube<float4> g_irradiance_cube; // IBL cosine-convolved radiance
[[vk::binding(10, 0)]] SamplerState g_linear_sampler;

static const float kIblAmbientScale = 0.45f; // matches deferred_lighting's IBL ambient scale

float3 analytic_sky(float t) {
    return lerp(float3(0.55f, 0.62f, 0.72f), float3(0.20f, 0.40f, 0.90f), saturate(t));
}

// Radiance arriving from direction `dir`.
float3 sky_radiance(float3 dir, bool has_ibl) {
    if (has_ibl) {
        return g_env_cube.SampleLevel(g_linear_sampler, dir, 0.0f).rgb * kIblAmbientScale;
    }
    return analytic_sky(dir.y * 0.5f + 0.5f);
}

// Cosine-weighted mean sky radiance over the hemisphere around n (= irradiance / PI of an
// unoccluded sky). The analytic sky is linear in dir.y and E[dir.y] = 2/3 * n.y.
float3 sky_hemisphere_avg(float3 n, bool has_ibl) {
    if (has_ibl) {
        return g_irradiance_cube.SampleLevel(g_linear_sampler, n, 0.0f).rgb * kIblAmbientScale;
    }
    return analytic_sky(0.5f + n.y / 3.0f);
}
