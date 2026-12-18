// Thin-surface translucency (leaves, grass, cloth) for the deferred sun light. The G-Buffer stores
// 1 - translucency in roughness_metallic.a, so opaque surfaces (a = 1) skip this entirely.

// ponytail: fixed artistic constants; promote to material params if foliage needs per-asset tuning.
static const float kTranslucencyDistortion = 0.3f; // bends L toward N so the glow hugs silhouettes
static const float kTranslucencyPower = 4.0f;      // tightness of the view-through-to-sun lobe
static const float kTranslucencyWrap = 0.5f;       // wrap diffuse reaching around to the back face

// Colour of light that crossed a leaf (stage 2.5 bundle 4): the pigment layer filters it twice,
// so the transmitted spectrum is about albedo^2, kept at the albedo's luminance (a back-lit leaf
// glows a deeper yellow-green than its lit face, not darker). `amount` blends from the albedo.
float3 thin_transmission_tint(float3 albedo, float amount) {
    float lum = dot(albedo, float3(0.2126f, 0.7152f, 0.0722f));
    float3 tint = saturate(albedo * albedo / max(lum, 0.02f));
    return lerp(albedo, tint, saturate(amount));
}

// Light leaking through to the viewer side when the sun is behind the surface (N faces the viewer).
float3 evaluate_thin_translucency(float3 N,
                                  float3 V,
                                  float3 L,
                                  float3 radiance,
                                  float3 albedo,
                                  float metallic,
                                  float translucency) {
    float back_lobe = pow(saturate(dot(-V, normalize(L + N * kTranslucencyDistortion))), kTranslucencyPower);
    float wrap = saturate((dot(-N, L) + kTranslucencyWrap) / (1.0f + kTranslucencyWrap));
    float3 diffuse_color = albedo * (1.0f - metallic) / PI;
    return diffuse_color * radiance * translucency * (back_lobe + wrap);
}
