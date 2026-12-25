// Phase I-4 transparent-pass entry of draws with a PbrSurfaceFx (pbr_surface_fx.cpp):
//   mode 0  a blended / glass material (shield, portal) with the fluid layer and the dissolve
//   mode 1  stealth cloak: the dissolved part of an opaque object bends the scene behind it
//   mode 2  see-through: a silhouette drawn only where something hides the object
#define YR_TRANSPARENT_AS_FUNCTION
#include "transparent_forward.slang"
#include "surface_fx.slang"

[shader("fragment")]
float4 fs_fx(VertexOutput input) : SV_Target0 {
    float3 Ng = normalize(input.world_normal);
    float2 fluid = float2(0.0f, 0.0f);
    if (fx_fluid_mode.x > 0.5f) {
        fluid = fx_fluid_at(g_material_sampler, input.uv0, input.world_pos, Ng);
    }
    float m = fx_edge.w > 0.5f ? fx_mask_value(input.uv0, input.world_pos, fluid) : 1e3f;
    float2 screen_uv = input.position.xy * inv_resolution;
    float3 V = normalize(camera_pos_near.xyz - input.world_pos);
    float facing = dot(Ng, V);
    float rim = pow(1.0f - saturate(abs(facing)), 3.0f);

    if (fx_mode.x == 2u) {
        // Hidden part only, front faces only; the bias keeps the visible surface itself out.
        float opaque_m = linear_view_depth(g_depth_tex.SampleLevel(g_point_clamp_sampler, screen_uv, 0.0f));
        float self_m = linear_view_depth(input.position.z);
        float bias = 0.02f + 0.01f * self_m;
        if (facing < 0.0f || opaque_m > self_m - bias || m < fx_mask.x) {
            discard;
        }
        float window = 1.0f;
        if (fx_see_window.z > 0.0f) {
            float2 d = (screen_uv - fx_see_window.xy) * float2(fx_see_window.w, 1.0f);
            window = 1.0f - smoothstep(fx_see_window.z * 0.9f, fx_see_window.z, length(d));
        }
        float a = saturate(fx_see.w * window * (0.35f + 0.65f * rim));
        return float4(fx_see.rgb, a);
    }

    if (fx_mode.x == 1u) {
        float opaque_depth = g_depth_tex.SampleLevel(g_point_clamp_sampler, screen_uv, 0.0f);
        // The kept part is in the G-Buffer: only the cut part is a cloak.
        if (m >= fx_mask.x || facing < 0.0f || depth_closer(opaque_depth, input.position.z)) {
            discard;
        }
        float3 nv = mul((float3x3)view, Ng);
        // Constant size on screen at any distance: about 6 % of the height at full refraction.
        float2 shift = float2(nv.x, -nv.y) * fx_color_b.w * 0.06f;
        shift.x *= inv_resolution.x / inv_resolution.y;
        float2 uv = clamp(screen_uv + shift * (0.35f + rim), inv_resolution, 1.0f - inv_resolution);
        if (depth_closer(g_depth_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f), input.position.z)) {
            uv = screen_uv; // never pull something in front of the cloak into it
        }
        float3 c = g_scene_color.SampleLevel(g_linear_clamp_sampler, uv, 0.0f).rgb;
        c = c * (1.0f - 0.12f * rim) + fx_edge.rgb * (0.02f * rim);
        return float4(c, saturate(fx_color_a.w));
    }

    float4 base = shade_transparent(input); // depth test and back faces included
    if (m < fx_mask.x) {
        discard; // after the texture fetches: their implicit derivatives need the whole quad
    }
    float3 color = base.rgb;
    float alpha = base.a;
    if (fx_fluid_mode.x > 0.5f) {
        float cover = saturate(fx_fluid.z * saturate(fluid.y) * lerp(1.0f, rim, fx_fluid.w));
        color = lerp(color, fx_fluid_color(fluid) * fx_fluid.y, cover);
        alpha = saturate(alpha + cover * (1.0f - alpha));
    }
    if (fx_edge.w > 0.5f) {
        float g = fx_edge_glow(m);
        color += fx_edge.rgb * g;
        alpha = max(alpha, g);
    }
    return float4(min(color, float3(60000.0f, 60000.0f, 60000.0f)), alpha);
}
