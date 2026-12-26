#pragma once

// Phase I-4 per-object effects (ecs::SurfaceFx, render/surface_fx.hpp), shared by the G-Buffer, the
// shadow casters and the transparent pass. Included only by the *_fx.slang entry files: the ordinary
// pipelines never see it.

#include "../common/proc_noise.slang"
#include "../common/fluid_sample.slang"

[[vk::binding(23, 0)]]
cbuffer SurfaceFxConstants {
    float4x4 fx_object_from_world; // entity space in metres (no scale)
    float4 fx_mask;       // x threshold t, y glowing band, z kind (0 noise 1 fluid 2 sweep 3 radial 4 cutaway 5 screen dither, G-Buffer only), w space (0 uv 1 object 2 world)
    float4 fx_noise;      // x 1 / feature size, y noise share of shaped masks, z invert, w seed
    float4 fx_axis;       // xyz sweep direction / radial origin / cutaway target (world), w lowest value / cutaway radius
    float4 fx_eye;        // xyz camera position (cutaway), w 1 / value range
    float4 fx_edge;       // rgb edge radiance, w dissolve enabled
    float4 fx_fluid;      // x frame, y intensity, z opacity, w fresnel
    float4 fx_fluid_uv;   // xy tiling, zw scroll offset
    float4 fx_fluid_mode; // x enabled, y space (0 uv 1 object 2 world), z 1 = plume (its density cuts it out)
    float4 fx_color_a;    // rgb, w stealth amount
    float4 fx_color_b;    // rgb, w stealth refraction
    float4 fx_see;        // rgb radiance, w opacity
    float4 fx_see_window; // xy centre (uv), z radius (0 = everywhere), w aspect
    uint4 fx_mode;        // x: 0 surface, 1 cloak, 2 see-through
};

[[vk::binding(24, 0)]]
Texture2DArray<float4> g_fx_fluid;

float3 fx_position(float3 world_pos, float space) {
    return space > 1.5f ? world_pos : mul(fx_object_from_world, float4(world_pos, 1.0f)).xyz;
}

// Fluid layer at a surface point. Derivatives are taken here: call it before any discard.
float2 fx_fluid_at(SamplerState samp, float2 uv, float3 world_pos, float3 world_normal) {
    if (fx_fluid_mode.y < 0.5f) {
        float2 p = uv * fx_fluid_uv.xy + fx_fluid_uv.zw;
        return fluid_sample(g_fx_fluid, samp, p, fx_fluid.x, ddx(p), ddy(p));
    }
    float3 q = fx_position(world_pos, fx_fluid_mode.y);
    float3 n = fx_fluid_mode.y > 1.5f ? world_normal : mul((float3x3)fx_object_from_world, world_normal);
    float3 qx = ddx(q), qy = ddy(q);
    float3 w = pow(abs(n), float3(4.0f, 4.0f, 4.0f));
    w /= max(w.x + w.y + w.z, 1e-5f);
    // Image v grows downwards: -y keeps plumes upright on walls.
    float2 s = float2(fx_fluid_uv.x, -fx_fluid_uv.y);
    float2 o = fx_fluid_uv.zw;
    float2 r = float2(0.0f, 0.0f);
    if (w.x > 0.01f) r += w.x * fluid_sample(g_fx_fluid, samp, q.zy * s + o, fx_fluid.x, qx.zy * s, qy.zy * s);
    if (w.y > 0.01f) r += w.y * fluid_sample(g_fx_fluid, samp, q.xz * s + o, fx_fluid.x, qx.xz * s, qy.xz * s);
    if (w.z > 0.01f) r += w.z * fluid_sample(g_fx_fluid, samp, q.xy * s + o, fx_fluid.x, qx.xy * s, qy.xy * s);
    return r;
}

// Mask value of a point: gone where it is below fx_mask.x. 0..1 (cutaway: 0 at the axis, 1 at its rim).
float fx_mask_value(float2 uv, float3 world_pos, float2 fluid) {
    if (fx_mask.z > 4.5f) {
        return 1e3f;
    }
    float3 p = fx_mask.w < 0.5f ? float3(uv, 0.0f) : fx_position(world_pos, fx_mask.w);
    float noise = saturate((pn_fbm2(p * fx_noise.x, uint(fx_noise.w)) - 0.2f) / 0.6f);
    float kind = fx_mask.z;
    if (kind < 0.5f) {
        return noise;
    }
    if (kind < 1.5f) {
        return saturate(fluid.y * 0.75f + fluid.x * 0.25f);
    }
    if (kind > 3.5f) {
        // Hole along the line of sight to the target; what stands behind the target stays.
        float3 axis = fx_axis.xyz - fx_eye.xyz;
        float len = max(length(axis), 1e-3f);
        axis /= len;
        float3 d = world_pos - fx_eye.xyz;
        float along = dot(d, axis);
        float radius = max(fx_axis.w, 1e-3f);
        if (along > len - 0.25f || fx_axis.w <= 0.0f) {
            return 1e3f;
        }
        return length(d - axis * along) / radius + (noise - 0.5f) * fx_noise.y;
    }
    float v = kind < 2.5f ? dot(p, fx_axis.xyz) : length(p - fx_axis.xyz);
    v = saturate((v - fx_axis.w) * fx_eye.w);
    if (fx_noise.z > 0.5f) {
        v = 1.0f - v;
    }
    return lerp(v, noise, saturate(fx_noise.y));
}

// Glow of the band above the threshold: 1 at the cut, 0 at the end of the band.
float fx_edge_glow(float m) {
    float e = saturate(1.0f - (m - fx_mask.x) / max(fx_mask.y, 1e-4f));
    return m >= fx_mask.x ? e * e : 0.0f;
}

float3 fx_fluid_color(float2 fluid) {
    return lerp(fx_color_b.rgb, fx_color_a.rgb, saturate(fluid.x));
}
