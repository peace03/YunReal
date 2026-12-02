static const float PI = 3.14159265358979323846f;

float3 fresnel_schlick(float cos_theta, float3 F0) {
    return F0 + (1.0f - F0) * pow(clamp(1.0f - cos_theta, 0.0f, 1.0f), 5.0f);
}

float distribution_ggx(float3 N, float3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0f);
    float NdotH2 = NdotH * NdotH;

    float denom = (NdotH2 * (a2 - 1.0f) + 1.0f);
    denom = PI * denom * denom;

    return a2 / max(denom, 0.0000001f);
}

float geometry_schlick_ggx(float NdotV, float roughness) {
    float r = roughness + 1.0f;
    float k = (r * r) / 8.0f;
    return NdotV / (NdotV * (1.0f - k) + k);
}

float geometry_smith(float3 N, float3 V, float3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0f);
    float NdotL = max(dot(N, L), 0.0f);
    float ggx2 = geometry_schlick_ggx(NdotV, roughness);
    float ggx1 = geometry_schlick_ggx(NdotL, roughness);
    return ggx1 * ggx2;
}

// `energy_compensation` = 1 + F0 * (1 / Ess - 1) (Turquin 2019): restores the energy single-scatter
// GGX loses on rough surfaces. Pass 1 when no BRDF LUT is available.
float3 evaluate_pbr_direct_ms(float3 N,
                              float3 V,
                              float3 L,
                              float3 radiance,
                              float3 albedo,
                              float metallic,
                              float roughness,
                              float3 energy_compensation) {
    float3 H = normalize(V + L);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);

    float NDF = distribution_ggx(N, H, roughness);
    float G = geometry_smith(N, V, L, roughness);
    float3 F = fresnel_schlick(max(dot(H, V), 0.0f), F0);

    float3 numerator = NDF * G * F;
    float NdotV = max(dot(N, V), 0.0f);
    float NdotL = max(dot(N, L), 0.0f);
    float denominator = 4.0f * NdotV * NdotL + 0.0001f;
    float3 specular = numerator / denominator * energy_compensation;

    float3 kS = F;
    float3 kD = (float3(1.0f, 1.0f, 1.0f) - kS) * (1.0f - metallic);

    return (kD * albedo / PI + specular) * radiance * NdotL;
}

float3 evaluate_pbr_direct(float3 N,
                           float3 V,
                           float3 L,
                           float3 radiance,
                           float3 albedo,
                           float metallic,
                           float roughness) {
    return evaluate_pbr_direct_ms(N, V, L, radiance, albedo, metallic, roughness, float3(1.0f, 1.0f, 1.0f));
}

// Lagarde & de Rousiers 2014 (Moving Frostbite to PBR): specular visibility from diffuse AO.
float compute_specular_occlusion(float NdotV, float ao, float roughness) {
    return saturate(pow(NdotV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
}

// Jimenez et al. 2016 (GTAO): fits the inter-reflected light AO alone throws away, so occluded
// creases keep the surface's own tint instead of going grey-black.
float3 multi_bounce_ao(float ao, float3 albedo) {
    float3 a = 2.0404f * albedo - 0.3324f;
    float3 b = -4.7951f * albedo + 0.6417f;
    float3 c = 2.7552f * albedo + 0.6903f;
    return max(float3(ao, ao, ao), ((ao * a + b) * ao + c) * ao);
}
