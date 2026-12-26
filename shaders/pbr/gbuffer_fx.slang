// Phase I-4 G-Buffer entries of draws with a PbrSurfaceFx: the ordinary shade_gbuffer (base, extended,
// pixel depth offset and animated face) with the fluid layer blended over it, the dissolve cut and its
// glowing edge. Compiled on the first such draw (pbr_surface_fx.cpp).
#include "gbuffer_face.slang"
#include "surface_fx.slang"

struct FxSample {
    float mask;
    float2 fluid;
};

FxSample fx_evaluate(GbufferVertexOutput input) {
    FxSample s;
    s.fluid = float2(0.0f, 0.0f);
    if (fx_fluid_mode.x > 0.5f) {
        s.fluid = fx_fluid_at(g_material_sampler, input.uv0, input.world_pos, normalize(input.world_normal));
    }
    if (fx_mask.z > 4.5f) { // Phase K near-camera fade: interleaved gradient noise over the pixels
        s.mask = frac(52.9829189f * frac(dot(floor(input.position.xy), float2(0.06711056f, 0.00583715f))));
        return s;
    }
    s.mask = fx_edge.w > 0.5f ? fx_mask_value(input.uv0, input.world_pos, s.fluid) : 1e3f;
    return s;
}

GbufferFragmentOutput fx_apply(GbufferVertexOutput input, GbufferFragmentOutput o, FxSample s) {
    if (s.mask < fx_mask.x) {
        discard;
    }
    float3 emissive = o.emissive.rgb;
    if (fx_fluid_mode.x > 0.5f && fx_fluid.z > 0.0f) {
        float cover = fx_fluid.z * lerp(1.0f, saturate(s.fluid.y), fx_fluid_mode.z);
        if (fx_fluid.w > 0.0f) {
            float3 V = normalize(camera_pos.xyz - input.world_pos);
            float rim = pow(1.0f - saturate(abs(dot(normalize(o.normal.xyz), V))), 3.0f);
            cover *= lerp(1.0f, rim, fx_fluid.w);
        }
        float3 c = fx_fluid_color(s.fluid);
        o.albedo.rgb = lerp(o.albedo.rgb, saturate(c), cover);
        o.roughness_metallic.b *= 1.0f - cover;
        emissive = emissive * (1.0f - cover) + c * (fx_fluid.y * cover);
    }
    if (fx_edge.w > 0.5f) {
        emissive += fx_edge.rgb * fx_edge_glow(s.mask);
    }
    o.emissive.rgb = min(emissive, float3(60000.0f, 60000.0f, 60000.0f));
    o.roughness_metallic.r = saturate(max(emissive.r, max(emissive.g, emissive.b)));
    return o;
}

[shader("fragment")]
GbufferFragmentOutput fs_fx(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    FxSample s = fx_evaluate(input);
    GbufferSurfaceExtra extra;
    return fx_apply(input, shade_gbuffer<0>(input, is_front, extra), s);
}

[shader("fragment")]
GbufferFragmentOutput fs_fx_ext(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    FxSample s = fx_evaluate(input);
    GbufferSurfaceExtra extra;
    return fx_apply(input, shade_gbuffer<1>(input, is_front, extra), s);
}

[shader("fragment")]
GbufferPdoFragmentOutput fs_fx_pdo(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    FxSample s = fx_evaluate(input);
    GbufferSurfaceExtra extra;
    GbufferFragmentOutput full = fx_apply(input, shade_gbuffer<1>(input, is_front, extra), s);
    GbufferPdoFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    output.emissive = full.emissive;
    output.depth = pdo_depth(input, is_front, extra.pixel_depth_m);
    return output;
}

[shader("fragment")]
GbufferFragmentOutput fs_fx_face(FaceVertexOutput input, bool is_front : SV_IsFrontFace) {
    FxSample s = fx_evaluate(input.base);
    return fx_apply(input.base, shade_face(input, is_front), s);
}
