#pragma once

// Item 176 low-cost photoreal finish, procedural and texture-free (world space, so it needs no UVs
// and works on every generated asset):
//  - surface finish (meshes, PostProcessVolume.surface_detail): macro albedo / roughness variation
//    that breaks tiling repeats at distance, a micro detail normal up close, and an imperfection
//    layer (smudges, fine scratches, dust on up-facing parts) that keeps smooth surfaces from
//    reflecting like perfect CG mirrors.
//  - rock detail (terrain cliffs, PostProcessVolume.rock_detail): world-aligned strata bands with
//    ledge creases, a fracture network and vertical weathering streaks on steep slopes.
// Both are no-ops at strength 0 (callers branch around them, so the shading is unchanged).
#include "../common/proc_noise.slang"

// Smooth fade of a feature of `size_m` once the pixel footprint reaches a fraction of it.
float sd_footprint_fade(float footprint_m, float size_m) {
    return saturate(1.5f - 3.0f * footprint_m / max(size_m, 1e-4f));
}

void apply_surface_detail(float3 world_pos, float3 geo_n, float footprint_m, float strength, inout float3 n,
                          inout float3 albedo, inout float roughness, float metallic) {
    float s = saturate(strength);
    // Macro variation: two octaves at ~4 m and ~1 m, slightly warm/cool and rough/glossy.
    float m = pn_value3(world_pos * 0.25f, 11u) * 0.6f + pn_value3(world_pos * 0.9f + 3.7f, 12u) * 0.4f;
    m = m * 2.0f - 1.0f;
    float tint = pn_value3(world_pos * 0.13f + 9.1f, 13u) * 2.0f - 1.0f;
    albedo *= (1.0f + 0.16f * s * m) * (1.0f + 0.05f * s * tint * float3(1.0f, 0.0f, -1.0f));
    roughness += 0.07f * s * m;

    // Micro detail normal (~3 cm bumps), surface-gradient perturbation, gone before it aliases.
    float micro_fade = sd_footprint_fade(footprint_m, 0.03f);
    if (micro_fade > 0.0f) {
        float4 g = pn_value3_grad(world_pos * 33.0f, 14u);
        float3 grad = g.xyz - n * dot(n, g.xyz);
        // Rough surfaces get the strongest relief; polished ones stay nearly flat.
        float amp = 0.035f * s * micro_fade * lerp(0.25f, 1.0f, saturate(roughness * 1.4f));
        float3 perturbed = normalize(n - amp * grad);
        if (all(isfinite(perturbed))) {
            n = perturbed;
        }
    }

    // Imperfections: strongest on smooth dielectrics and metals (glass, varnish, tiles, steel).
    float smooth_k = saturate((0.65f - roughness) * 2.0f);
    float smudge = saturate(pn_fbm2(world_pos * 6.5f, 15u) * 1.8f - 0.55f);
    float scratch_fade = sd_footprint_fade(footprint_m, 0.01f);
    float scratch = 0.0f;
    if (scratch_fade > 0.0f) {
        // Thin ridge lines of noise stretched along a slowly turning world direction.
        float ang = pn_value3(world_pos * 2.0f, 16u) * 6.2831853f;
        float3 d = float3(cos(ang), 0.35f, sin(ang));
        float3 q = world_pos * 90.0f;
        float line = 1.0f - abs(pn_value3(float3(dot(q, d), dot(q, d.zyx) * 0.04f, q.y * 0.04f), 17u) * 2.0f - 1.0f);
        scratch = pow(saturate(line), 24.0f) * saturate(pn_value3(world_pos * 3.0f, 18u) * 2.0f - 0.6f) * scratch_fade;
    }
    float imperfection = smudge * 0.22f + scratch * lerp(0.15f, 0.45f, metallic);
    roughness += s * smooth_k * imperfection;

    // Dust settles on up-facing parts (geometric normal, so bumps do not flicker it).
    float up = saturate(geo_n.y * 2.5f - 1.4f);
    float dust = up * saturate(pn_fbm2(world_pos * 1.7f, 19u) * 1.6f - 0.45f) * s;
    albedo = lerp(albedo, float3(0.42f, 0.39f, 0.35f), dust * 0.18f);
    roughness = lerp(roughness, 0.85f, dust * 0.5f * smooth_k);
    roughness = clamp(roughness, 0.04f, 1.0f);
    albedo = saturate(albedo);
}

// ECR-G16: weight of the rock detail at `world_pos`. On a large crater wall the world-horizontal
// strata line up into contour bands seen from afar and the joints into a tile grid: fade them with
// camera distance (from fade_m to 2 fade_m) and in ~40 m low-frequency patches. 0 / 0 = 1.
float rock_detail_fade(float3 world_pos, float3 camera_pos, float fade_m, float patchiness) {
    float w = 1.0f;
    if (fade_m > 0.0f) {
        w *= saturate(2.0f - length(world_pos - camera_pos) / fade_m);
    }
    if (patchiness > 0.0f) {
        float patch = pn_value3(world_pos * 0.025f + 17.3f, 28u) * 0.7f + pn_value3(world_pos * 0.07f, 29u) * 0.3f;
        w *= lerp(1.0f, smoothstep(0.35f, 0.65f, patch), saturate(patchiness));
    }
    return w;
}

// Rock detail of steep terrain (strength * steep weight `w`): strata, fracture network, streaks.
// `scale` multiplies every feature size (1 = ~1.5 m strata, ~2.5 m fracture cells).
void apply_rock_detail(float3 world_pos, float3 geo_n, float footprint_m, float strength, float scale, float w,
                       inout float3 n, inout float3 albedo, inout float roughness) {
    float s = saturate(strength) * saturate(w);
    if (s <= 0.0f) {
        return;
    }
    float inv = 1.0f / max(scale, 0.05f);
    float3 p = world_pos * inv;
    // Horizontal coordinate along the face: the dominant horizontal axis of the slope normal.
    float2 hn = abs(geo_n.xz);
    float along = hn.x > hn.y ? p.z : p.x;

    // Strata: warped horizontal bands of varying thickness and tone.
    float warp = (pn_value3(p * 0.045f, 21u) * 2.0f - 1.0f) * 3.0f + (pn_value3(p * 0.35f, 22u) * 2.0f - 1.0f) * 0.35f;
    float y = (p.y + warp) / 1.5f;
    float band = floor(y);
    float t = y - band;
    float tone = pn_hash01(int3(int(band), 0, 0), 23u);
    float tone2 = pn_hash01(int3(int(band), 1, 0), 23u);
    // ECR-G16: the band tone follows strength * weight like every other term (it was applied at
    // full contrast, so rock_detail 0.4 and 1.0 showed the same contour-like rings and the steep /
    // fade weight could not remove them).
    float3 band_tone = lerp(0.82f, 1.12f, tone) * (1.0f + 0.06f * (tone2 * 2.0f - 1.0f) * float3(1.0f, 0.2f, -0.8f));
    albedo *= lerp(float3(1.0f, 1.0f, 1.0f), band_tone, s);
    // Ledge crease at the band bottom: dark seam plus a normal kink (overhang shading).
    float seam_w = max(0.06f, footprint_m * inv / 1.5f * 1.5f);
    float seam = 1.0f - saturate(t / seam_w);
    float band_fade = sd_footprint_fade(footprint_m * inv, 0.25f);
    albedo *= 1.0f - 0.45f * seam * lerp(0.4f, 1.0f, band_fade) * s;

    // Joints: sub-vertical fractures inside each bed, staggered from bed to bed (sedimentary
    // jointing). A Voronoi net here reads as crackle glaze, not rock.
    float jx = along / 3.2f + pn_hash01(int3(int(band), 2, 0), 24u) * 7.0f;
    jx += (pn_value3(float3(along * 0.4f, p.y * 0.7f, 3.0f), 24u) - 0.5f) * 0.3f; // wavy joint line
    float jcell = floor(jx);
    float jd = min(jx - jcell, jcell + 1.0f - jx) * 3.2f; // distance to the joint (scaled meters)
    float exists = step(0.4f, pn_hash01(int3(int(band), int(jcell), 3), 25u));
    float crack_w = max(0.03f, footprint_m * inv);
    float crack_fade = sd_footprint_fade(footprint_m * inv, 0.6f);
    float crack = (1.0f - saturate(jd / crack_w)) * exists * lerp(0.35f, 1.0f, crack_fade);
    crack *= saturate(pn_value3(p * 0.5f, 26u) * 2.0f); // joints open and close along their length
    float shade = exp(-jd / 0.3f) * exists;            // slightly recessed block edges
    albedo *= (1.0f - 0.55f * crack * s) * (1.0f - 0.12f * shade * s);
    roughness = lerp(roughness, 1.0f, crack * s * 0.5f);
    // Per-block tone (each jointed block weathered a little differently).
    float block = pn_hash01(int3(int(band), int(jcell), 4), 25u);
    albedo *= lerp(1.0f, lerp(0.9f, 1.08f, block), s);

    // Weathering streaks: dark vertical runs below the seams.
    float streak = pn_value3(float3(along * 2.2f, p.y * 0.12f, 0.0f), 27u);
    streak = saturate(streak * 2.2f - 1.15f) * saturate(1.0f - t * 1.2f + 0.3f);
    albedo *= 1.0f - 0.3f * streak * s;
    roughness = lerp(roughness, 0.55f, streak * s * 0.4f);

    // Relief: tilt the normal up at the ledge (band top faces sky) and into the cracks.
    float3 up_t = float3(0.0f, 1.0f, 0.0f) - n * n.y;
    float ledge = (seam * 0.5f) * band_fade;
    float3 perturbed = normalize(n + up_t * ledge * 0.6f * s);
    if (all(isfinite(perturbed))) {
        n = perturbed;
    }
    albedo = saturate(albedo);
    roughness = clamp(roughness, 0.04f, 1.0f);
}
