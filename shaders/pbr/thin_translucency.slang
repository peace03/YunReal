// Thin-surface translucency (leaves, grass, cloth) for the deferred sun light. The G-Buffer stores
// 1 - translucency in roughness_metallic.a, so opaque surfaces (a = 1) skip this entirely.

// ponytail: fixed artistic constants; promote to material params if foliage needs per-asset tuning.
static const float kTranslucencyDistortion = 0.3f; // bends L toward N so the glow hugs silhouettes
static const float kTranslucencyPower = 4.0f;      // tightness of the view-through-to-sun lobe
static const float kTranslucencyWrap = 0.5f;       // wrap diffuse reaching around to the back face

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
