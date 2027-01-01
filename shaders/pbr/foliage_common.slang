// ECR-G03/G04 foliage: shared constants, instance fetch and LOD dither (CPU layouts:
// engine/render/pbr/src/foliage_internal.hpp, mirrors: engine/render/pbr/src/foliage_wind_math.cpp).
#pragma once

struct FoliageInstance {
    float3 position; // world-space base
    float scale;
    float yaw;       // radians around +Y
    uint seed;
    uint species;
    uint pad;
};

struct FoliageWind {
    float4 dir_strength; // xy: normalized XZ direction, z: strength, w: gust strength
    float4 offset_time;  // xy: CPU-integrated gust scroll offset (m), z: time (s), w: turbulence scale (m)
    float4 params;       // x: interaction strength, y: interactor count, z: flags (1 item-191 hierarchy motion,
                         // 2 animated normals), w: debug view (0 off, 1 hierarchy, 2 motion weight)
};

// Rotation around +Y (mirror: foliage::instance_local_to_world).
float3 foliage_rotate_yaw(float3 v, float yaw) {
    float s = sin(yaw);
    float c = cos(yaw);
    return float3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

// Hemi-octahedral impostor mapping (mirror: foliage::hemi_oct_encode / hemi_oct_decode): upper
// hemisphere direction <-> [0, 1]^2, an 8x8 grid of view cells.
#ifndef YR_IMPOSTOR_GRID
#define YR_IMPOSTOR_GRID 8
#endif
static const uint kImpostorGrid = YR_IMPOSTOR_GRID;

float2 foliage_hemi_oct_encode(float3 d) {
    float3 p = d / max(abs(d.x) + abs(d.y) + abs(d.z), 1e-6f);
    return float2(p.x + p.z, p.x - p.z) * 0.5f + 0.5f;
}

float3 foliage_hemi_oct_decode(float2 uv) {
    float2 e = uv * 2.0f - 1.0f;
    float px = (e.x + e.y) * 0.5f;
    float pz = (e.x - e.y) * 0.5f;
    return normalize(float3(px, 1.0f - abs(px) - abs(pz), pz));
}

float3 foliage_impostor_cell_direction(uint2 cell) {
    return foliage_hemi_oct_decode((float2(cell) + 0.5f) / float(kImpostorGrid));
}

// Billboard basis of a view direction (toward the viewer): right = up x d, up' = d x right.
void foliage_impostor_basis(float3 d, out float3 right, out float3 up) {
    float3 r = cross(float3(0.0f, 1.0f, 0.0f), d);
    right = dot(r, r) > 1e-8f ? normalize(r) : float3(1.0f, 0.0f, 0.0f);
    up = cross(d, right);
}

// Interleaved gradient noise of a pixel, without the per-frame rotation (stable dither).
float foliage_ign(float2 pixel) {
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

// Alpha-test threshold of the impostor atlas, whose mips are alpha-weighted box filters (alpha
// is the covered fraction). At mip 0 the alpha is an edge: the threshold is 0.5, hashed by
// `edge_hash` * 0.25 around it. A fixed 0.5 erases sparse crowns with distance (filtered alpha
// 0.3 < 0.5), so the threshold blends to the uniform `noise` by mip 2: the expected kept
// fraction then equals the filtered alpha, i.e. the baked leaf density, at every distance.
float foliage_coverage_threshold(float mip, float noise, float edge_hash) {
    float edge = 0.5f + (noise - 0.5f) * 0.5f * edge_hash;
    return max(lerp(edge, noise, saturate(mip * 0.5f)), 1.0f / 255.0f);
}

// Value the mesh-material alpha tests compare with a uniform [0, 1) noise. At texture LOD 0 the
// alpha is sharpened to a one-pixel ramp around the cutoff: thin leaves stay solid and only the
// edge pixel dithers (TAA resolves it like alpha to coverage; the G-Buffer has no MSAA). By LOD 1
// it is the filtered alpha itself, the covered share of the texel footprint: far mips of thin
// foliage are nearly uniform (every texel ~ that share), where no fixed threshold can keep a
// partial coverage (asset::generate_mip_chain leaves such levels box-filtered).
float foliage_coverage_value(float alpha, float cutoff, float width, float mip) {
    float sharp = (alpha - cutoff) / max(width, 1e-4f) + 0.5f;
    return lerp(sharp, alpha, saturate(mip));
}

// Footprint LOD of `uv` on `tex` along its major axis (unclamped). Unlike the hardware LOD of an
// anisotropic sampler (minor axis), it tracks how many texels the filtered alpha averages, so
// grazing cards switch to the covered-share test like distant ones.
float foliage_alpha_lod(Texture2D<float4> tex, float2 uv) {
    uint w;
    uint h;
    uint levels;
    tex.GetDimensions(0u, w, h, levels);
    float2 dx = ddx(uv) * float2(w, h);
    float2 dy = ddy(uv) * float2(w, h);
    return 0.5f * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8f));
}

// Raster bindings (compute culling defines FOLIAGE_NO_RASTER_BINDINGS: it owns set 0 itself).
#ifndef FOLIAGE_NO_RASTER_BINDINGS
// Frame constants: view_proj is the jittered camera (G-Buffer) or a cascade light view-proj (CSM).
[[vk::binding(0, 0)]]
cbuffer FoliageFrameConstants {
    float4x4 view_proj;
    float4x4 prev_view_proj;
    float4 jitter_inv_res; // xy: TAA jitter (pixels), zw: 1 / resolution
    float4 camera_pos;     // xyz: LOD camera, w: frame index
    float4 frame_flags;    // x: hashed alpha (TAA on), y: total instances
    FoliageWind wind;
    FoliageWind prev_wind;
    float4 interactors[8];      // xyz: position, w: radius
    float4 prev_interactors[8];
    float4 light_dir;           // xyz: unit direction toward the sun (CSM casters only)
};

[[vk::binding(1, 0)]]
cbuffer FoliageDrawConstants {
    float4 base_color;
    float4 pbr_params;  // x: metallic, y: roughness, z: normal map scale (0 = none), w: alpha cutoff
    float4 lod_params;  // x: fade-in transition (< 0 = none), y: fade-out transition, z: fade width, w: translucency
    uint4 draw_info;    // x: first list entry, y: flags (1 vertex colors, 2 trust winding, 4 double sided, 8 BC5 normal,
                        // 16 pivot wind), z: LOD, w: first pivot element entry of g_pivots
    float4 species0;    // x: height, y: trunk sway, z: branch flutter, w: leaf jitter
    float4 species1;    // xyz: bounds center (scale 1), w: bounds radius
    float4 uv_matrix;   // material UV transform of mesh draws (../common/uv_transform.slang)
    float4 uv_offset;   // xy: UV offset
    float4 wind_lod;    // xy: wind (WPO) fade band in camera distance (y <= x: no fade)
};

[[vk::binding(2, 0)]]
StructuredBuffer<FoliageInstance> g_instances;

// Visible instance ids of this draw's (phase, LOD, species) bucket start at draw_info.x.
[[vk::binding(3, 0)]]
StructuredBuffer<uint> g_visible;

// Pivot Painter data of the drawn mesh (draw_info.y & 16), as uint4: element id per vertex (4 per
// entry) before word draw_info.w (a multiple of 4), element e = entries draw_info.w / 4 + 2 e and
// + 1 (CPU layout: render::FoliagePivotElement).
[[vk::binding(8, 0)]]
StructuredBuffer<uint4> g_pivots;

FoliageInstance foliage_instance(uint instance_id) {
    return g_instances[g_visible[draw_info.x + instance_id]];
}

// Wind amplitude of an instance at camera distance d (mirror: foliage::wind_lod_fade).
float foliage_wind_lod_fade(float d) {
    if (wind_lod.y <= wind_lod.x) {
        return 1.0f;
    }
    float x = saturate((d - wind_lod.x) / (wind_lod.y - wind_lod.x));
    return 1.0f - x * x * (3.0f - 2.0f * x);
}

float foliage_lod_fade(float d, float transition, float width) {
    float w = max(width, 1e-3f);
    return saturate((d - (transition - w)) / w);
}

// (fade-in, fade-out) of this draw's LOD at instance distance d: a pixel is kept when
// fade_out <= noise < fade_in. The neighbouring LOD uses the same value with the opposite test,
// so the cross-fade has neither holes nor double coverage.
float2 foliage_lod_fades(float d) {
    float fade_in = lod_params.x < 0.0f ? 1.0f : foliage_lod_fade(d, lod_params.x, lod_params.z);
    return float2(fade_in, foliage_lod_fade(d, lod_params.y, lod_params.z));
}

// Interleaved gradient noise, rotated per frame so TAA integrates the dither.
float foliage_noise(float2 pixel, float offset) {
    float2 p = pixel + (camera_pos.w + offset) * 5.588238f;
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

bool foliage_dither_keep(float2 fades, float2 pixel) {
    float n = foliage_noise(pixel, 0.0f);
    return n < fades.x && n >= fades.y;
}

float2 foliage_velocity(float4 cur_clip, float4 prev_clip) {
    float2 cur_ndc = cur_clip.xy / max(abs(cur_clip.w), 1e-6f);
    float2 prev_ndc = prev_clip.xy / max(abs(prev_clip.w), 1e-6f);
    float2 cur_uv = float2(cur_ndc.x * 0.5f + 0.5f, 0.5f - cur_ndc.y * 0.5f) - jitter_inv_res.xy * jitter_inv_res.zw;
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);
    return cur_uv - prev_uv;
}
#endif // FOLIAGE_NO_RASTER_BINDINGS
