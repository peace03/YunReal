#pragma once

// ECR-G09 material layering shared by the mesh and terrain G-Buffer passes (PbrMaterialLayering):
//   layer0: x moss amount, y dust amount, z wetness, w up threshold (world normal.y)
//   layer1: rgb moss color, a moss roughness
//   layer2: rgb dust color, a dust roughness
//   layer3: x curvature strength, y use occlusion (1 = moss grows where occlusion is dark)
// Moss covers up-facing surfaces, more in curved (crevices) and occluded areas; dust covers
// up-facing flat areas; wetness darkens the albedo and drops the roughness like the shoreline.
// All amounts 0 returns before touching anything: the base material stays bit-identical.

// Unsigned curvature estimate |dN| / |dP| (no concave/convex sign), normalized to ~[0, 1].
float layering_curvature(float3 N, float3 world_pos) {
    float dn = length(fwidth(N));
    float dp = max(length(fwidth(world_pos)), 1e-4f);
    return saturate(dn / dp * 0.5f);
}

void apply_material_layering(float4 layer0, float4 layer1, float4 layer2, float4 layer3, float3 N, float curvature,
                             float occlusion, inout float3 albedo, inout float roughness) {
    if (layer0.x <= 0.0f && layer0.y <= 0.0f && layer0.z <= 0.0f) {
        return;
    }
    float up = saturate((N.y - layer0.w) / max(1.0f - layer0.w, 1e-3f));
    float curv = saturate(curvature * max(layer3.x, 0.0f));
    float occl = layer3.y > 0.5f ? saturate(1.0f - occlusion) : 0.0f;

    float moss = saturate(saturate(layer0.x) * up * (1.0f + curv + occl));
    albedo = lerp(albedo, layer1.rgb, moss);
    roughness = lerp(roughness, layer1.a, moss);

    float dust = saturate(saturate(layer0.y) * up * (1.0f - curv));
    albedo = lerp(albedo, layer2.rgb, dust);
    roughness = lerp(roughness, layer2.a, dust);

    float wet = saturate(layer0.z);
    albedo *= lerp(1.0f, 0.55f, wet);
    roughness = lerp(roughness, 0.08f, wet);
}
