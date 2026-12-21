// ECR-G01/G02 terrain material: height-blended splat layers (top 4 of up to 8), a triplanar cliff
// layer with whiteout normal blending, and a detail -> macro albedo fade with distance.
// Included after terrain_common.slang (material0/material1/layer_tiling constants).

#include "terrain_antitiling.slang"

[[vk::binding(3, 0)]]
Texture2D<float4> g_splat0; // weights of layers 0-3

[[vk::binding(4, 0)]]
Texture2D<float4> g_splat1; // weights of layers 4-7

[[vk::binding(5, 0)]]
Texture2DArray<float4> g_layer_albedo_height; // rgb albedo (sRGB), a height

[[vk::binding(6, 0)]]
Texture2DArray<float4> g_layer_normal;

[[vk::binding(7, 0)]]
Texture2DArray<float4> g_layer_orm; // r occlusion, g roughness, b metallic

[[vk::binding(8, 0)]]
Texture2D<float4> g_macro_albedo;

[[vk::binding(9, 0)]]
SamplerState g_layer_sampler; // linear repeat, anisotropic

[[vk::binding(10, 0)]]
SamplerState g_clamp_sampler;

// SVT (ECR-G02): per page and mip the physical slice (r + 256 g) and resident mip (b); missing
// pages point at their nearest resident ancestor (the root page is always resident).
[[vk::binding(11, 0)]]
Texture2D<float4> g_vt_indirection;

[[vk::binding(12, 0)]]
Texture2DArray<float4> g_vt_physical; // 136 px pages: 128 px payload + 4 px border per side

// Detail normal over the whole terrain (Terrain.macro_normal), UV = splat UV: rgb = t * 0.5 + 0.5 of a
// tangent normal relative to the heightmap surface, top-down projected like the planar layers: r = +X,
// g = +Z, b = up; (128, 128, 255) is flat up to the 8-bit offset (~0.3 degrees). Sampled directly in the SVT path as well (the SVT
// holds the macro albedo only).
[[vk::binding(13, 0)]]
Texture2D<float4> g_macro_normal;

#ifdef YR_TERRAIN_CONTROL
// Item 213 (Terrain3D-style control map, compiled with -D YR_TERRAIN_CONTROL only): one uint per height
// sample - base layer bits 27-31, overlay layer 22-26, overlay blend 14-21, hole bit 2.
[[vk::binding(14, 0)]]
Texture2D<uint> g_control_map;

[[vk::binding(15, 0)]]
cbuffer TerrainControlConstants {
    float4 control_tiling[8]; // tiling (m) of layers 0-31
    float4 control_params;    // x: layer count (<= 32), y: some texel has the hole bit
};
#endif

static const float kVtPageTexels = 128.0f;
static const float kVtBorder = 4.0f;
static const float kVtPayload = 136.0f;

// Virtual mip a pixel needs (terrain_vt_feedback.slang requests pages with the same rule).
uint vt_mip(float2 duv_dx, float2 duv_dy) {
    float texels = vt_params.y * kVtPageTexels;
    float2 dx = duv_dx * texels;
    float2 dy = duv_dy * texels;
    float rho2 = max(dot(dx, dx), dot(dy, dy));
    return uint(clamp(floor(0.5f * log2(max(rho2, 1e-12f))), 0.0f, vt_params.z - 1.0f));
}

float3 sample_virtual_albedo(float2 uv, uint mip) {
    uv = clamp(uv, float2(0.0f, 0.0f), float2(0.999999f, 0.999999f));
    uint pages0 = uint(vt_params.y);
    int2 page = int2(uv * float(pages0 >> mip));
    float4 e = g_vt_indirection.Load(int3(page, int(mip)));
    uint slice = uint(e.r * 255.0f + 0.5f) + 256u * uint(e.g * 255.0f + 0.5f);
    uint resident = uint(e.b * 255.0f + 0.5f);
    // Position inside the resident (possibly coarser) page; the border keeps bilinear in-page.
    float2 in_page = frac(uv * float(pages0 >> resident));
    float2 puv = (kVtBorder + in_page * kVtPageTexels) / kVtPayload;
    return g_vt_physical.SampleLevel(g_clamp_sampler, float3(puv, float(slice)), 0.0f).rgb;
}

struct TerrainSurface {
    float3 albedo;
    float3 normal;
    float roughness;
    float metallic;
    float micro; // blended layer min(height, occlusion), 1 = no relief (rain puddle edges)
};

struct LayerTexel {
    float4 albedo_height;
    float3 tangent_normal; // [-1, 1], z up
    float3 orm;
};

float layer_tiling_m(uint layer) {
#ifdef YR_TERRAIN_CONTROL
    return max(control_tiling[layer >> 2u][layer & 3u], 1e-3f);
#else
    return max(layer_tiling[layer >> 2u][layer & 3u], 1e-3f);
#endif
}

// Tile-pattern floor (ECR-G01). A tile period of 4-16 px is below Nyquist, so the mips filter it
// correctly; what remains is the tile-scale repetition itself, a regular grid that reads as moire
// with a seamed / high-contrast layer texture (and past the 16x anisotropy clamp at grazing angles).
// Once a tile shrinks from kPatternStartPx to kPatternFullPx screen pixels the layer fades to its
// tile average. Deliberately in screen pixels: at 4K the fade sits ~3x farther than at 720p, in a
// small AOV capture much closer.
static const float kPatternStartPx = 16.0f;
static const float kPatternFullPx = 4.0f;

// 0 while a tile spans >= kPatternStartPx pixels, 1 at <= kPatternFullPx, smooth in log2(tile px).
// tile_uv_per_px is a pixel footprint in tile units (1 / tile size in pixels).
float detail_pattern_fade(float tile_uv_per_px) {
    float tile_px_log2 = -log2(max(tile_uv_per_px, 1e-6f));
    return 1.0f - smoothstep(log2(kPatternFullPx), log2(kPatternStartPx), tile_px_log2);
}

// Per screen axis: lengthens a tile-space gradient g (never shortens it) to len^(1 - w), a log-space
// step toward one tile per pixel, where w comes from that axis's own tile size. At w = 1 the axis
// samples the ~1x1 mip (the tile average); an axis with large tiles keeps its gradient, so grazing
// ground stays sharp across the view while the compressed axis is averaged.
float2 pattern_floor_grad(float2 g) {
    float len = max(length(g), 1e-6f);
    return len < 1.0f ? g * pow(len, -detail_pattern_fade(len)) : g;
}

LayerTexel fetch_layer(uint layer, float2 uv, float2 duv_dx, float2 duv_dy) {
    float3 coord = float3(uv, float(layer));
    LayerTexel t;
    t.albedo_height = g_layer_albedo_height.SampleGrad(g_layer_sampler, coord, duv_dx, duv_dy);
    t.tangent_normal = g_layer_normal.SampleGrad(g_layer_sampler, coord, duv_dx, duv_dy).xyz * 2.0f - 1.0f;
    t.orm = g_layer_orm.SampleGrad(g_layer_sampler, coord, duv_dx, duv_dy).rgb;
    return t;
}

// All layer samples go through here (planar and triplanar). uv / gradients are in tile units, so
// the pattern floor sees the same footprint with or without anti-tiling.
// Anti-tiling: low-frequency noise picks one of kAntiTilingLevels random UV offsets; pixels in the
// transition band between two levels blend both offsets, the rest fetch one. Albedo / height,
// normal and ORM share the offsets, and an offset leaves the gradients unchanged: no rotation of
// tangent normals and no mip seams. Off = the single fetch below, bit for bit.
LayerTexel sample_layer(uint layer, float2 uv, float2 duv_dx, float2 duv_dy) {
    duv_dx = pattern_floor_grad(duv_dx);
    duv_dy = pattern_floor_grad(duv_dy);
    if (detail0.x <= 0.5f) {
        return fetch_layer(layer, uv, duv_dx, duv_dy);
    }
    float k = anti_tiling_noise(uv + float(layer) * 17.0f) * kAntiTilingLevels;
    int ia = int(floor(k));
    float t = smoothstep(0.35f, 0.65f, k - float(ia));
    int2 lv = int2(ia, ia + 1);
    float2 oa = float2(anti_tiling_hash(int2(lv.x, int(layer))), anti_tiling_hash(int2(int(layer), lv.x + 64)));
    float2 ob = float2(anti_tiling_hash(int2(lv.y, int(layer))), anti_tiling_hash(int2(int(layer), lv.y + 64)));
    if (t <= 0.0f || t >= 1.0f) { // ~70% of pixels: one offset, one fetch per texture
        return fetch_layer(layer, uv + (t <= 0.0f ? oa : ob), duv_dx, duv_dy);
    }
    LayerTexel a = fetch_layer(layer, uv + oa, duv_dx, duv_dy);
    LayerTexel b = fetch_layer(layer, uv + ob, duv_dx, duv_dy);
    // Height-sharpened transition: the higher texel wins earlier.
    t = saturate(t + 0.5f * (b.albedo_height.a - a.albedo_height.a));
    LayerTexel r;
    r.albedo_height = lerp(a.albedo_height, b.albedo_height, t);
    r.tangent_normal = lerp(a.tangent_normal, b.tangent_normal, t);
    r.orm = lerp(a.orm, b.orm, t);
    return r;
}

// Tile average of a layer's shaded albedo: albedo and occlusion from their last (~1 x 1) mips with
// the same AO fold as the layer texels, i.e. the color the pattern floor fades a layer to.
// Independent of any per-sample UV transform (anti-tiling rotation / offset, two-scale mix).
float3 layer_tile_average(uint layer) {
    float3 coord = float3(0.5f, 0.5f, float(layer));
    float3 albedo = g_layer_albedo_height.SampleLevel(g_layer_sampler, coord, 32.0f).rgb;
    return albedo * lerp(1.0f, g_layer_orm.SampleLevel(g_layer_sampler, coord, 32.0f).r, 0.5f);
}

// Low-frequency macro color for the near-field tint: the macro at a texel floor of tint_holes.y
// meters (never finer than the pixel footprint); 0 = the regular macro sample. SVT: the floor mip
// is tint_holes.w, which terrain_vt_feedback.slang requests as well.
float3 macro_tint_color(float3 macro, float2 splat_uv, float2 duv_dx, float2 duv_dy, uint vt_pixel_mip) {
    if (tint_holes.y <= 0.0f) {
        return macro;
    }
    if (vt_params.x > 0.5f) {
        return sample_virtual_albedo(splat_uv, max(vt_pixel_mip, uint(tint_holes.w)));
    }
    uint w, h, levels;
    g_macro_albedo.GetDimensions(0u, w, h, levels);
    float2 texels = float2(float(w), float(h));
    float2 dx = duv_dx * texels;
    float2 dy = duv_dy * texels;
    float pixel_lod = 0.5f * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-12f));
    float floor_lod = log2(max(tint_holes.y * texels.x / max(extent_samples.x, 1e-3f), 1.0f));
    return g_macro_albedo.SampleLevel(g_clamp_sampler, splat_uv, max(pixel_lod, floor_lod)).rgb;
}

// Steep-slope weight of the triplanar cliff layer (heightmap normal: stable slope masks).
float terrain_cliff_weight(float3 N) {
    return 1.0f - smoothstep(material0.z - 0.03f, material0.z + 0.03f, abs(N.y));
}

// Unit tangent normal of `layer` (no anti-tiling); the pattern floor fades it to the tile average,
// which normalizes to (0, 0, 1): an unperturbed base normal, so far / grazing tiles cannot moire.
float3 steep_detail_tap(uint layer, float2 uv, float2 duv_dx, float2 duv_dy) {
    float3 t = g_layer_normal.SampleGrad(g_layer_sampler, float3(uv, float(layer)), pattern_floor_grad(duv_dx),
                                         pattern_floor_grad(duv_dy)).xyz * 2.0f - 1.0f;
    return dot(t, t) > 1e-8f ? normalize(t) : float3(0.0f, 0.0f, 1.0f);
}

// Base shading normal (before the layers): the heightmap normal N with the macro detail normal
// whiteout-blended on top (tangent xy scaled by detail0.y) and, on cliff-layer slopes, perturbed by the cliff layer's normal map triplanar at
// detail0.z meters per tile (detail0.w strength). Independent of the camera distance, so the
// detail -> macro fade has no seam; both off = N, bit for bit.
float3 terrain_base_normal(float3 N, float2 splat_uv, float3 world_pos, float3 wdx, float3 wdy) {
    float3 B = N;
    if (detail0.y > 0.0f) {
        float3 t = g_macro_normal.Sample(g_clamp_sampler, splat_uv).xyz * 2.0f - 1.0f;
        t = dot(t, t) > 1e-8f ? normalize(t) : float3(0.0f, 0.0f, 1.0f); // like steep_detail_tap
        t.xy *= saturate(detail0.y);
        float3 r = normalize(float3(t.x + N.x, abs(t.z) * N.y, t.y + N.z));
        B = all(isfinite(r)) ? r : N;
    }
    uint cliff = uint(material0.y);
    float cliff_w = terrain_cliff_weight(N);
#ifdef YR_TERRAIN_CONTROL
    uint base_layers = min(uint(control_params.x), 32u);
#else
    uint base_layers = min(uint(material0.x), 8u);
#endif
    if (detail0.z > 0.0f && detail0.w > 0.0f && cliff < base_layers && cliff_w > 0.0f) {
        float inv_tiling = 1.0f / detail0.z;
        float3 tw = pow(abs(N), float3(4.0f, 4.0f, 4.0f));
        tw /= max(tw.x + tw.y + tw.z, 1e-5f);
        float3 lx = steep_detail_tap(cliff, world_pos.zy * inv_tiling, wdx.zy * inv_tiling, wdy.zy * inv_tiling);
        float3 ly = steep_detail_tap(cliff, world_pos.xz * inv_tiling, wdx.xz * inv_tiling, wdy.xz * inv_tiling);
        float3 lz = steep_detail_tap(cliff, world_pos.xy * inv_tiling, wdx.xy * inv_tiling, wdy.xy * inv_tiling);
        float3 tx = float3(lx.xy + B.zy, abs(lx.z) * B.x);
        float3 ty = float3(ly.xy + B.xz, abs(ly.z) * B.y);
        float3 tz = float3(lz.xy + B.xy, abs(lz.z) * B.z);
        float3 steep = normalize(tx.zyx * tw.x + ty.xzy * tw.y + tz.xyz * tw.z);
        float3 r = normalize(lerp(B, steep, cliff_w * saturate(detail0.w)));
        B = all(isfinite(r)) ? r : B;
    }
    return B;
}

#ifdef YR_TERRAIN_CONTROL
// Item 213 (Terrain3D-style blending): the four control texels around the pixel each give a base and an
// overlay layer (overlay share = blend); bilinear texel weight x (1 - blend, blend) is summed per layer
// id and the four heaviest ids go on to the same height blend as the splat path (at most 4 layer
// samples + the cliff, like 8-layer splatting). Ids >= the layer count are dropped.
void terrain_control_top4(float2 local_xz, uint layer_count, out uint top_id[4], out float top_w[4]) {
    float2 max_texel = extent_samples.zw - 1.0f;
    float2 uv = clamp(local_xz / origin_spacing.w, float2(0.0f, 0.0f), max_texel);
    int2 i0 = min(int2(uv), int2(max_texel) - 1);
    float2 f = uv - float2(i0);
    uint ids[8];
    float ws[8];
    [unroll]
    for (uint q = 0u; q < 4u; ++q) {
        uint ox = q & 1u;
        uint oy = q >> 1u;
        uint c = g_control_map.Load(int3(i0 + int2(int(ox), int(oy)), 0));
        float bw = (ox == 1u ? f.x : 1.0f - f.x) * (oy == 1u ? f.y : 1.0f - f.y);
        float blend = float((c >> 14u) & 255u) / 255.0f;
        ids[2u * q] = c >> 27u;
        ids[2u * q + 1u] = (c >> 22u) & 31u;
        ws[2u * q] = bw * (1.0f - blend);
        ws[2u * q + 1u] = bw * blend;
    }
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        top_id[k] = 0u;
        top_w[k] = 0.0f;
    }
    [unroll]
    for (uint e = 0u; e < 8u; ++e) {
        // Summed weight of this id; only its first weighted occurrence competes for the top 4.
        float v = 0.0f;
        bool first = true;
        [unroll]
        for (uint j = 0u; j < 8u; ++j) {
            bool same = ids[j] == ids[e];
            v += same ? ws[j] : 0.0f;
            if (j < e && same && ws[j] > 0.0f) {
                first = false;
            }
        }
        if (!first || ws[e] <= 0.0f || ids[e] >= layer_count) {
            v = 0.0f;
        }
        uint id = ids[e];
        [unroll]
        for (uint k = 0u; k < 4u; ++k) {
            if (v > top_w[k]) {
                float tv = top_w[k]; top_w[k] = v; v = tv;
                uint ti = top_id[k]; top_id[k] = id; id = ti;
            }
        }
    }
}

// Nearest control texel carries the hole bit (Terrain3D holes; G-Buffer only, casters keep the ground).
bool terrain_control_hole(float2 local_xz) {
    float2 max_texel = extent_samples.zw - 1.0f;
    int2 t = int2(clamp(local_xz / origin_spacing.w + 0.5f, float2(0.0f, 0.0f), max_texel));
    return control_params.y > 0.5f && ((g_control_map.Load(int3(t, 0)) >> 2u) & 1u) != 0u;
}
#endif

// Layer blending over the base shading normal NB; slope weights use the heightmap N.
TerrainSurface terrain_surface_over(float3 world_pos, float2 local_xz, float3 N, float3 NB) {
    // Implicit-derivative work stays in uniform control flow; the branches below use SampleGrad.
    float3 wdx = ddx(world_pos);
    float3 wdy = ddy(world_pos);
    float2 splat_uv = local_xz / max(extent_samples.xy, float2(1e-3f, 1e-3f));
#ifndef YR_TERRAIN_CONTROL
    float4 s0 = g_splat0.Sample(g_clamp_sampler, splat_uv);
    float4 s1 = g_splat1.Sample(g_clamp_sampler, splat_uv);
#endif
    float2 splat_dx = ddx(splat_uv);
    float2 splat_dy = ddy(splat_uv);
    float3 macro;
    uint macro_mip = 0u;
    if (vt_params.x > 0.5f) {
        macro_mip = vt_mip(splat_dx, splat_dy);
        macro = sample_virtual_albedo(splat_uv, macro_mip);
    } else {
        macro = g_macro_albedo.Sample(g_clamp_sampler, splat_uv).rgb;
    }

#ifdef YR_TERRAIN_CONTROL
    uint layer_count = min(uint(control_params.x), 32u);
#else
    uint layer_count = min(uint(material0.x), 8u);
#endif
    bool has_macro = material1.z > 0.5f;
    // Detail fade: layers (and their normals) give way to the macro albedo / heightmap normal by
    // distance (material1.xy) and, below, by the tile-pattern floor of the layers painted here.
    float fade = saturate((length(world_pos - camera_pos.xyz) - material1.x) / max(material1.y - material1.x, 1e-3f));

    TerrainSurface s;
    s.albedo = has_macro ? macro : float3(0.5f, 0.5f, 0.5f);
    s.normal = NB;
    s.roughness = 0.85f;
    s.metallic = 0.0f;
    s.micro = 1.0f;
    if (layer_count == 0u || (has_macro && fade >= 1.0f)) {
        return s; // far field: macro color only, no layer samples
    }

#ifdef YR_TERRAIN_CONTROL
    uint top_id[4];
    float top_w[4];
    terrain_control_top4(local_xz, layer_count, top_id, top_w);
#else
    // Splat weights (no splat map = layer 0 everywhere), top 4 by weight.
    float w[8] = { s0.r, s0.g, s0.b, s0.a, s1.r, s1.g, s1.b, s1.a };
    if (material1.w < 0.5f) {
        w[0] = 1.0f;
    }
    if (material1.w < 1.5f) {
        w[4] = 0.0f; w[5] = 0.0f; w[6] = 0.0f; w[7] = 0.0f;
    }
    uint top_id[4] = { 0u, 0u, 0u, 0u };
    float top_w[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    [unroll]
    for (uint i = 0u; i < 8u; ++i) {
        float v = i < layer_count ? w[i] : 0.0f;
        uint id = i;
        [unroll]
        for (uint k = 0u; k < 4u; ++k) {
            if (v > top_w[k]) {
                float tv = top_w[k]; top_w[k] = v; v = tv;
                uint ti = top_id[k]; top_id[k] = id; id = ti;
            }
        }
    }
#endif

    // Steep slopes blend in the triplanar cliff layer (sampled further below).
    uint cliff = uint(material0.y);
    float cliff_w = terrain_cliff_weight(N);
    bool use_cliff = cliff < layer_count && cliff_w > 0.0f;

    // Pattern fade to the macro by the coarsest layer painted here (+ the cliff layer when it shows),
    // measured on the longer screen-axis footprint (a slope compressed on one axis counts): the
    // per-sample floors already average the compressed axis; this hands the remaining layer pattern
    // over to the macro albedo, and past it skips the layer samples.
    float max_tiling = use_cliff ? layer_tiling_m(cliff) : 0.0f;
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        if (top_w[k] > 1e-3f) {
            max_tiling = max(max_tiling, layer_tiling_m(top_id[k]));
        }
    }
    if (max_tiling > 0.0f) {
        fade = max(fade, detail_pattern_fade(max(length(wdx), length(wdy)) / max_tiling));
    }
    if (has_macro && fade >= 1.0f) {
        return s;
    }

    // Height blend over painted layers only: w' = saturate((h + w) - max(h + w) + depth),
    // zero-weight layers excluded from both the max and the sum, then normalized.
    LayerTexel texel[4];
    float hw[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float hmax = -1e9f;
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        texel[k] = (LayerTexel)0;
        if (top_w[k] > 1e-3f) {
            float inv_tiling = 1.0f / layer_tiling_m(top_id[k]);
            texel[k] = sample_layer(top_id[k], world_pos.xz * inv_tiling, wdx.xz * inv_tiling, wdy.xz * inv_tiling);
            hw[k] = texel[k].albedo_height.a + top_w[k];
            hmax = max(hmax, hw[k]);
        }
    }
    // Near-field macro tint (tint_holes.x, macro only): `average` follows the same blend weights
    // with each layer's AO-folded tile average, so (AO-folded) albedo * macro / average keeps the
    // layer detail and averages to the macro color, the color the pattern / distance fades end in.
    bool tint = has_macro && tint_holes.x > 0.0f;
    float3 albedo = float3(0.0f, 0.0f, 0.0f);
    float3 average = float3(0.0f, 0.0f, 0.0f);
    float3 tn = float3(0.0f, 0.0f, 0.0f);
    float3 orm = float3(0.0f, 0.0f, 0.0f);
    float relief = 0.0f;
    float bsum = 0.0f;
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        float b = top_w[k] > 1e-3f ? saturate(hw[k] - hmax + material0.w) : 0.0f;
        albedo += texel[k].albedo_height.rgb * b;
        tn += texel[k].tangent_normal * b;
        orm += texel[k].orm * b;
        relief += texel[k].albedo_height.a * b;
        bsum += b;
        if (tint && b > 0.0f) {
            average += layer_tile_average(top_id[k]) * b;
        }
    }
    if (bsum > 1e-5f) {
        albedo /= bsum;
        tn /= bsum;
        orm /= bsum;
        relief /= bsum;
        average /= bsum;
    } else {
        albedo = s.albedo;
        tn = float3(0.0f, 0.0f, 1.0f);
        orm = float3(1.0f, s.roughness, 0.0f);
        average = s.albedo;
        relief = 1.0f;
    }
    // Planar (top-down) layers: whiteout onto the heightmap normal (Y projection).
    float3 n = normalize(float3(tn.x + NB.x, abs(tn.z) * NB.y, tn.y + NB.z));

    // Steep slopes: cliff layer projected on the three world axes (no stretching on walls).
    if (use_cliff) {
        float inv_tiling = 1.0f / layer_tiling_m(cliff);
        float3 tw = pow(abs(N), float3(4.0f, 4.0f, 4.0f));
        tw /= max(tw.x + tw.y + tw.z, 1e-5f);
        LayerTexel lx = sample_layer(cliff, world_pos.zy * inv_tiling, wdx.zy * inv_tiling, wdy.zy * inv_tiling);
        LayerTexel ly = sample_layer(cliff, world_pos.xz * inv_tiling, wdx.xz * inv_tiling, wdy.xz * inv_tiling);
        LayerTexel lz = sample_layer(cliff, world_pos.xy * inv_tiling, wdx.xy * inv_tiling, wdy.xy * inv_tiling);
        float3 tx = float3(lx.tangent_normal.xy + NB.zy, abs(lx.tangent_normal.z) * NB.x);
        float3 ty = float3(ly.tangent_normal.xy + NB.xz, abs(ly.tangent_normal.z) * NB.y);
        float3 tz = float3(lz.tangent_normal.xy + NB.xy, abs(lz.tangent_normal.z) * NB.z);
        float3 cliff_n = normalize(tx.zyx * tw.x + ty.xzy * tw.y + tz.xyz * tw.z);
        float3 cliff_albedo = lx.albedo_height.rgb * tw.x + ly.albedo_height.rgb * tw.y + lz.albedo_height.rgb * tw.z;
        float3 cliff_orm = lx.orm * tw.x + ly.orm * tw.y + lz.orm * tw.z;
        albedo = lerp(albedo, cliff_albedo, cliff_w);
        orm = lerp(orm, cliff_orm, cliff_w);
        if (tint) {
            average = lerp(average, layer_tile_average(cliff), cliff_w);
        }
        n = normalize(lerp(n, cliff_n, cliff_w));
    }

    // AO has no G-Buffer channel: fold a gentle share of it into the albedo.
    albedo *= lerp(1.0f, orm.r, 0.5f);
    if (tint) {
        float3 ratio = min(macro_tint_color(s.albedo, splat_uv, splat_dx, splat_dy, macro_mip) /
                               max(average, float3(1.0f / 64.0f, 1.0f / 64.0f, 1.0f / 64.0f)),
                           float3(4.0f, 4.0f, 4.0f));
        albedo *= lerp(float3(1.0f, 1.0f, 1.0f), ratio, saturate(tint_holes.x));
    }

    s.albedo = has_macro ? lerp(albedo, s.albedo, fade) : albedo;
    s.normal = all(isfinite(n)) ? normalize(lerp(n, NB, fade)) : NB;
    s.roughness = lerp(orm.g, s.roughness, fade);
    s.metallic = lerp(orm.b, 0.0f, fade);
    s.micro = lerp(min(relief, orm.r), 1.0f, fade);
    return s;
}

// Two call sites on purpose: with macro normal and steep detail both off, NB is N itself (not a value
// merged from a branch), so the compiler generates the same math as without the features. A merged
// value changed the rounding of a few pixels by one 8-bit step.
TerrainSurface terrain_surface(float3 world_pos, float2 local_xz, float3 N) {
    if (detail0.y > 0.0f || detail0.z > 0.0f) {
        float2 splat_uv = local_xz / max(extent_samples.xy, float2(1e-3f, 1e-3f));
        float3 NB = terrain_base_normal(N, splat_uv, world_pos, ddx(world_pos), ddy(world_pos));
        return terrain_surface_over(world_pos, local_xz, N, NB);
    }
    return terrain_surface_over(world_pos, local_xz, N, N);
}
