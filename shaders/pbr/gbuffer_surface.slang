#pragma once

// 2.5-B2 extended mesh surface (gbuffer.slang fs_main_ext*; draws whose material sets
// terrain_blend_height_m or parallax_depth_m, PbrMaterialData::needs_surface_ext):
//   * terrain blend: below terrain_blend_height_m above the terrain under it, a mesh (rock, root,
//     log) takes on the terrain's splatted layers (top two, height-blended like the terrain, macro
//     tinted, triplanar on the mesh normal) through a height-lerp against the mesh's own crevices
//     (material occlusion): soil and leaf litter creep up into the cracks first, and the contact line
//     carries the terrain's own colour, so there is no hard seam;
//   * parallax occlusion mapping over the material height map (R, 1 = top) with the physical relief
//     depth parallax_depth_m, the view ray stepped in the surface's own UV gradient frame (no vertex
//     tangents needed, the UV transform included), linear refinement at the hit;
//   * pixel depth offset: the hit point is written to the depth buffer (fs_main_ext_pdo), so grass,
//     GTAO, SSR and fog see the relief, not the flat card.
// Included by gbuffer.slang after its constant buffers (tb_* / surface* constants).

#include "terrain_antitiling.slang"

[[vk::binding(11, 0)]]
Texture2D<float4> g_height_tex; // material height map (R, 1 = top); white when absent

[[vk::binding(12, 0)]]
Texture2D<float> g_tb_heights; // terrain heights (R32_FLOAT, meters), Load only

[[vk::binding(13, 0)]]
Texture2D<float4> g_tb_splat0;

[[vk::binding(14, 0)]]
Texture2D<float4> g_tb_splat1;

[[vk::binding(15, 0)]]
Texture2DArray<float4> g_tb_layer_albedo_height;

[[vk::binding(16, 0)]]
Texture2DArray<float4> g_tb_layer_normal;

[[vk::binding(17, 0)]]
Texture2DArray<float4> g_tb_layer_orm;

[[vk::binding(18, 0)]]
Texture2D<float4> g_tb_macro;

[[vk::binding(19, 0)]]
SamplerState g_clamp_sampler;

// ---------------------------------------------------------------- terrain under a mesh

float tb_height_texel(int2 t) {
    int2 max_t = int2(tb_extent.zw) - 1;
    return g_tb_heights.Load(int3(clamp(t, int2(0, 0), max_t), 0));
}

float tb_height_bilinear(float2 uv) {
    int2 i = int2(floor(uv));
    float2 f = uv - float2(i);
    float a = tb_height_texel(i);
    float b = tb_height_texel(i + int2(1, 0));
    float c = tb_height_texel(i + int2(0, 1));
    float d = tb_height_texel(i + int2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Same central differences as terrain_common.slang terrain_normal (uv in samples).
float3 tb_normal(float2 uv) {
    float hl = tb_height_bilinear(uv - float2(1.0f, 0.0f));
    float hr = tb_height_bilinear(uv + float2(1.0f, 0.0f));
    float hd = tb_height_bilinear(uv - float2(0.0f, 1.0f));
    float hu = tb_height_bilinear(uv + float2(0.0f, 1.0f));
    float inv = 1.0f / (2.0f * tb_origin_spacing.w);
    return normalize(float3((hl - hr) * inv, 1.0f, (hd - hu) * inv));
}

float tb_tiling(uint layer) {
    return max(tb_tiling_m[layer >> 2u][layer & 3u], 1e-3f);
}

struct TbTexel {
    float4 albedo_height;
    float3 tangent_normal;
    float3 orm;
};

TbTexel tb_fetch(uint layer, float2 uv, float2 dx, float2 dy) {
    float3 coord = float3(uv, float(layer));
    TbTexel t;
    t.albedo_height = g_tb_layer_albedo_height.SampleGrad(g_material_sampler, coord, dx, dy);
    t.tangent_normal = g_tb_layer_normal.SampleGrad(g_material_sampler, coord, dx, dy).xyz * 2.0f - 1.0f;
    t.orm = g_tb_layer_orm.SampleGrad(g_material_sampler, coord, dx, dy).rgb;
    return t;
}

struct TbLayerSample {
    float3 albedo; // AO folded like the terrain
    float height;  // layer height (albedo alpha)
    float3 normal; // world normal
    float roughness;
    float micro;   // min(height, occlusion): low = crevice
};

// One terrain layer on the mesh: top-down (Y) projection as the terrain draws it (anti-tiling offset
// included) onto the terrain normal, plus X / Z projections onto the mesh normal where it faces
// sideways (no vertical streaks on rock walls). `tw` = triplanar weights of the mesh normal.
TbLayerSample tb_layer(uint layer, float3 P, float3 wdx, float3 wdy, float3 tw, float3 N_terrain, float3 N_mesh) {
    float inv_t = 1.0f / tb_tiling(layer);
    float2 uv_y = P.xz * inv_t;
    float2 off = tb_misc.x > 0.5f ? anti_tiling_offset(uv_y, layer) : float2(0.0f, 0.0f);
    TbTexel ty = tb_fetch(layer, uv_y + off, wdx.xz * inv_t, wdy.xz * inv_t);
    float3 albedo = ty.albedo_height.rgb;
    float3 orm = ty.orm;
    float height = ty.albedo_height.a;
    float3 ny = normalize(float3(ty.tangent_normal.x + N_terrain.x, abs(ty.tangent_normal.z) * N_terrain.y,
                                 ty.tangent_normal.y + N_terrain.z));
    float3 n = ny;
    float side = tw.x + tw.z;
    if (side > 0.05f) {
        TbTexel tx = tb_fetch(layer, P.zy * inv_t, wdx.zy * inv_t, wdy.zy * inv_t);
        TbTexel tz = tb_fetch(layer, P.xy * inv_t, wdx.xy * inv_t, wdy.xy * inv_t);
        float3 nx = float3(tx.tangent_normal.xy + N_mesh.zy, abs(tx.tangent_normal.z) * N_mesh.x).zyx;
        float3 nz = float3(tz.tangent_normal.xy + N_mesh.xy, abs(tz.tangent_normal.z) * N_mesh.z);
        albedo = albedo * tw.y + tx.albedo_height.rgb * tw.x + tz.albedo_height.rgb * tw.z;
        orm = orm * tw.y + tx.orm * tw.x + tz.orm * tw.z;
        height = height * tw.y + tx.albedo_height.a * tw.x + tz.albedo_height.a * tw.z;
        n = normalize(ny * tw.y + normalize(nx) * tw.x + normalize(nz) * tw.z);
    }
    TbLayerSample s;
    s.albedo = albedo * lerp(1.0f, orm.r, 0.5f);
    s.height = height;
    s.normal = all(isfinite(n)) ? n : N_terrain;
    s.roughness = orm.g;
    s.micro = min(height, orm.r);
    return s;
}

// Tile average of a terrain layer (terrain_material.slang layer_tile_average).
float3 tb_tile_average(uint layer) {
    float3 coord = float3(0.5f, 0.5f, float(layer));
    float3 albedo = g_tb_layer_albedo_height.SampleLevel(g_clamp_sampler, coord, 32.0f).rgb;
    return albedo * lerp(1.0f, g_tb_layer_orm.SampleLevel(g_clamp_sampler, coord, 32.0f).r, 0.5f);
}

struct TerrainBlend {
    float weight; // 0 = mesh untouched
    float3 albedo;
    float3 normal;
    float roughness;
};

// Height-lerp of the mesh against the terrain under it. `mesh_height` = the mesh's crevice signal
// (material occlusion, 1 = exposed). surface0: x band height (m), y blend depth, z normal share,
// w up bias (soil settles on up-facing parts first).
TerrainBlend terrain_blend(float3 P, float3 N_mesh, float3 wdx, float3 wdy, float mesh_height) {
    TerrainBlend r;
    r.weight = 0.0f;
    r.albedo = float3(0.0f, 0.0f, 0.0f);
    r.normal = N_mesh;
    r.roughness = 1.0f;
    float spacing = tb_origin_spacing.w;
    if (spacing <= 0.0f || surface0.x <= 0.0f || tb_material.x < 0.5f) {
        return r;
    }
    float2 local = P.xz - tb_origin_spacing.xz;
    if (any(local < float2(0.0f, 0.0f)) || any(local > tb_extent.xy)) {
        return r;
    }
    float2 huv = local / spacing;
    float above = P.y - (tb_origin_spacing.y + tb_height_bilinear(huv));
    float band = surface0.x;
    if (above >= band) {
        return r;
    }
    // Ground share: 1 at the contact, 0.5 at mid band, 0 at the top; up-facing parts gain, overhangs lose.
    float a = saturate(1.0f - saturate(above / band) + 0.5f * saturate(surface0.w) * N_mesh.y);

    // Top two splat layers (the terrain blends its top four; past two the weights are small).
    float2 splat_uv = local / max(tb_extent.xy, float2(1e-3f, 1e-3f));
    float4 s0 = tb_material.w > 0.5f ? g_tb_splat0.SampleLevel(g_clamp_sampler, splat_uv, 0.0f) : float4(1.0f, 0.0f, 0.0f, 0.0f);
    float4 s1 = tb_material.w > 1.5f ? g_tb_splat1.SampleLevel(g_clamp_sampler, splat_uv, 0.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    float w[8] = { s0.r, s0.g, s0.b, s0.a, s1.r, s1.g, s1.b, s1.a };
    uint layers = min(uint(tb_material.x), 8u);
    uint id0 = 0u, id1 = 0u;
    float w0 = -1.0f, w1 = -1.0f;
    for (uint i = 0u; i < layers; ++i) {
        if (w[i] > w0) {
            w1 = w0; id1 = id0;
            w0 = w[i]; id0 = i;
        } else if (w[i] > w1) {
            w1 = w[i]; id1 = i;
        }
    }
    w0 = max(w0, 1e-3f);
    w1 = layers > 1u ? max(w1, 0.0f) : 0.0f;

    float3 N_terrain = tb_normal(huv);
    float3 tw = pow(abs(N_mesh), float3(4.0f, 4.0f, 4.0f));
    tw /= max(tw.x + tw.y + tw.z, 1e-5f);
    TbLayerSample l0 = tb_layer(id0, P, wdx, wdy, tw, N_terrain, N_mesh);
    TbLayerSample l1 = l0;
    float b0 = 1.0f, b1 = 0.0f;
    if (w1 > 1e-3f) {
        l1 = tb_layer(id1, P, wdx, wdy, tw, N_terrain, N_mesh);
        float h0 = l0.height + w0;
        float h1 = l1.height + w1;
        float hmax = max(h0, h1);
        b0 = saturate(h0 - hmax + tb_material.y);
        b1 = saturate(h1 - hmax + tb_material.y);
        float bs = max(b0 + b1, 1e-5f);
        b0 /= bs;
        b1 /= bs;
    }
    float3 albedo = l0.albedo * b0 + l1.albedo * b1;
    float micro = l0.micro * b0 + l1.micro * b1;
    if (tb_material.z > 0.5f && tb_misc.y > 0.0f) {
        // Near-field macro tint, as the terrain applies it (without its blur floor).
        float3 macro = g_tb_macro.SampleLevel(g_clamp_sampler, splat_uv, 0.0f).rgb;
        float3 avg = tb_tile_average(id0) * b0 + tb_tile_average(id1) * b1;
        float3 ratio = min(macro / max(avg, float3(1.0f / 64.0f, 1.0f / 64.0f, 1.0f / 64.0f)), float3(4.0f, 4.0f, 4.0f));
        albedo *= lerp(float3(1.0f, 1.0f, 1.0f), ratio, saturate(tb_misc.y));
    }

    // Height-lerp: ground (share a, terrain micro height) against the mesh (share 1 - a, its crevices),
    // heights centered on 0.5 so equal shares meet at mid band whatever the mean height.
    float wt = a + (micro - 0.5f) * 0.5f;
    float wm = (1.0f - a) + (saturate(mesh_height) - 0.5f) * 0.5f;
    float m = max(wt, wm) - max(surface0.y, 1e-3f);
    float bt = max(wt - m, 0.0f);
    float bm = max(wm - m, 0.0f);
    r.weight = bt / max(bt + bm, 1e-5f);
    r.albedo = albedo;
    r.normal = normalize(l0.normal * b0 + l1.normal * b1);
    r.roughness = l0.roughness * b0 + l1.roughness * b1;
    return r;
}

// ---------------------------------------------------------------- parallax occlusion mapping

struct ParallaxHit {
    float2 uv;
    float depth_m; // below the surface along -N
};

// March the view ray through the height field: relief depth depth_m (meters), height map R (1 = top)
// sampled with the pixel's own gradients. Gradients of u, v over the surface from the screen
// derivatives (cotangent frame), so any UV layout and the material UV transform are handled.
ParallaxHit parallax_occlusion(float2 uv, float2 duv_dx, float2 duv_dy, float3 P, float3 N, float3 wdx, float3 wdy,
                               float depth_m, float max_steps) {
    ParallaxHit hit;
    hit.uv = uv;
    hit.depth_m = 0.0f;
    float3 dp2perp = cross(wdy, N);
    float3 dp1perp = cross(N, wdx);
    float det = dot(wdx, dp2perp);
    if (abs(det) < 1e-14f || depth_m <= 0.0f) {
        return hit;
    }
    float3 gu = (dp2perp * duv_dx.x + dp1perp * duv_dy.x) / det;
    float3 gv = (dp2perp * duv_dx.y + dp1perp * duv_dy.y) / det;
    float3 V = normalize(P - camera_pos.xyz); // eye -> surface
    float cos_v = max(-dot(V, N), 0.08f);
    float2 duv_per_m = float2(dot(gu, V), dot(gv, V)) / cos_v;
    float steps = round(lerp(max(max_steps, 4.0f), 4.0f, cos_v * cos_v));
    float step_d = depth_m / steps;
    float2 step_uv = duv_per_m * step_d;

    float d = 0.0f;
    float2 cur = uv;
    float surf = (1.0f - g_height_tex.SampleGrad(g_material_sampler, cur, duv_dx, duv_dy).r) * depth_m;
    float prev_surf = surf;
    for (uint i = 0u; i < 64u && float(i) < steps && d < surf; ++i) {
        prev_surf = surf;
        d += step_d;
        cur += step_uv;
        surf = (1.0f - g_height_tex.SampleGrad(g_material_sampler, cur, duv_dx, duv_dy).r) * depth_m;
    }
    if (d <= 0.0f) {
        return hit; // the surface point itself is the top
    }
    // Linear refinement between the last step above and the first below the height field.
    float after = surf - d;                  // <= 0 at the hit
    float before = prev_surf - (d - step_d); // > 0 one step earlier
    float t = saturate(after / min(after - before, -1e-6f));
    hit.uv = cur - step_uv * t;
    hit.depth_m = d - step_d * t;
    return hit;
}

// Depth-buffer value of the point depth_m below P along the view ray (jittered view_proj, as
// rasterized), never in front of the rasterized depth.
float parallax_depth_value(float3 P, float3 N, float depth_m, float raster_depth) {
    float3 V = normalize(P - camera_pos.xyz);
    float cos_v = max(-dot(V, N), 0.08f);
    float4 clip = mul(view_proj, float4(P + V * (depth_m / cos_v), 1.0f));
    float z = clip.z / max(clip.w, 1e-6f);
    return tb_misc.z > 0.5f ? min(z, raster_depth) : max(z, raster_depth);
}
