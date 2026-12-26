#include "postfx_common.slang"

// Bokeh depth of field: half-res prefilter (colour + signed CoC) -> near-field CoC tile max ->
// half-res near/far scatter-as-gather over a 48-tap Vogel disc -> full-res composite.
// CoC radii are full-res pixels derived from the physical camera (thin lens) and scale with the
// image height, so 1080p and 4K blur the same fraction of the frame.

[[vk::binding(0, 0)]]
cbuffer DofConstants {
    uint width;
    uint height;
    uint half_width;
    uint half_height;
    uint tile_width;
    uint tile_height;
    float near_plane;
    float far_plane;
    float focus_mm;
    float focal_mm;
    float aperture_mm;
    float px_per_mm;   // image height / sensor height
    float max_radius_px;
    float _pad0;
    float _pad1;
    float _pad2;
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_color;

[[vk::binding(2, 0)]]
Texture2D<float> depth_tex;

[[vk::binding(3, 0)]]
SamplerState linear_clamp;

[[vk::binding(4, 0)]]
Texture2D<float4> half_tex;

[[vk::binding(5, 0)]]
Texture2D<float> tile_tex;

[[vk::binding(6, 0)]]
Texture2D<float4> far_tex;

[[vk::binding(7, 0)]]
Texture2D<float4> near_tex;

[[vk::binding(8, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_rgba;

[[vk::binding(9, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_near;

[[vk::binding(10, 0)]]
[[vk::image_format("r32f")]]
RWTexture2D<float> out_tile;

static const uint kTaps = 48u;
static const uint kTileSize = 8u; // half-res pixels per near-CoC tile

// Signed CoC radius in full-res pixels: + behind the focus plane (far field), - in front (near).
float coc_radius_px(float d_raw) {
    float d_mm = is_far_depth(d_raw)
        ? 1e9f
        : linearize_scene_depth(d_raw, near_plane, far_plane, 1e-6f) * 1000.0f;
    float coc_mm = aperture_mm * focal_mm * (d_mm - focus_mm) / (max(d_mm, 1e-3f) * max(focus_mm - focal_mm, 1e-3f));
    return clamp(0.5f * coc_mm * px_per_mm, -max_radius_px, max_radius_px);
}

int2 clamp_full(int2 p) {
    return clamp(p, int2(0, 0), int2(int(width) - 1, int(height) - 1));
}

int2 clamp_half(int2 p) {
    return clamp(p, int2(0, 0), int2(int(half_width) - 1, int(half_height) - 1));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_dof_prefilter(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= half_width || gid.y >= half_height) {
        return;
    }
    float3 color = 0.0f;
    float coc = 0.0f;
    for (uint i = 0u; i < 4u; ++i) {
        int2 p = clamp_full(int2(gid.xy) * 2 + int2(int(i & 1u), int(i >> 1u)));
        color += sanitize_hdr(src_color.Load(int3(p, 0)).rgb);
        coc += coc_radius_px(depth_tex.Load(int3(p, 0)));
    }
    out_rgba[gid.xy] = float4(color * 0.25f, coc * 0.25f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_dof_near_tile(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= tile_width || gid.y >= tile_height) {
        return;
    }
    float near_max = 0.0f;
    for (uint y = 0u; y < kTileSize; ++y) {
        for (uint x = 0u; x < kTileSize; ++x) {
            int2 p = clamp_half(int2(gid.xy * kTileSize + uint2(x, y)));
            near_max = max(near_max, -half_tex.Load(int3(p, 0)).a);
        }
    }
    out_tile[gid.xy] = near_max;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_dof_gather(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= half_width || gid.y >= half_height) {
        return;
    }
    int2 p = int2(gid.xy);
    float4 center = half_tex.Load(int3(p, 0));

    // Near-field objects bleed over their neighbourhood: search as far as the nearest 3x3 tiles
    // reach. Far-field blur only gathers within the pixel's own CoC.
    float near_reach = 0.0f;
    int2 tile = p / int(kTileSize);
    for (int ty = -1; ty <= 1; ++ty) {
        for (int tx = -1; tx <= 1; ++tx) {
            int2 t = clamp(tile + int2(tx, ty), int2(0, 0), int2(int(tile_width) - 1, int(tile_height) - 1));
            near_reach = max(near_reach, tile_tex.Load(int3(t, 0)));
        }
    }
    float radius_full = max(max(center.a, 0.0f), near_reach);
    if (radius_full < 1.0f) {
        out_rgba[gid.xy] = float4(center.rgb, 1.0f);
        out_near[gid.xy] = 0.0f;
        return;
    }

    float3 far_sum = center.a >= 0.0f ? center.rgb : 0.0f;
    float far_w = center.a >= 0.0f ? 1.0f : 0.0f;
    float3 near_sum = 0.0f;
    float near_w = 0.0f;
    for (uint i = 0u; i < kTaps; ++i) {
        float r = sqrt((float(i) + 0.5f) / float(kTaps)) * radius_full; // full-res px
        float theta = float(i) * 2.39996323f;                             // golden angle
        float2 offset_half = float2(cos(theta), sin(theta)) * (r * 0.5f);
        float4 s = half_tex.Load(int3(clamp_half(int2(floor(float2(p) + 0.5f + offset_half))), 0));
        if (s.a >= 0.0f) {
            // A background sample counts when its own CoC reaches this pixel; sharp (small CoC)
            // neighbours therefore never smear into the blurred background.
            float w = saturate(s.a - r + 1.0f);
            far_sum += s.rgb * w;
            far_w += w;
        } else {
            float w = saturate(-s.a - r + 1.0f);
            near_sum += s.rgb * w;
            near_w += w;
        }
    }
    float3 far_color = far_w > 0.0f ? far_sum / far_w : center.rgb;
    float near_alpha = saturate(near_w * 2.0f / float(kTaps));
    float3 near_color = near_w > 0.0f ? near_sum / near_w : 0.0f;
    out_rgba[gid.xy] = float4(far_color, 1.0f);
    // Premultiplied: the composite filters this layer, and straight alpha next to an empty tile
    // would pull the colour towards black (a dark line along the 8x8 tile edges).
    out_near[gid.xy] = float4(near_color * near_alpha, near_alpha);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_dof_composite(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }
    int2 p = int2(gid.xy);
    float3 color = sanitize_hdr(src_color.Load(int3(p, 0)).rgb);
    float coc = coc_radius_px(depth_tex.Load(int3(p, 0)));
    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    // In-focus pixels (CoC radius <= 0.5 px) keep the full-res input untouched.
    float far_blend = saturate(coc - 0.5f);
    if (far_blend > 0.0f) {
        color = lerp(color, far_tex.SampleLevel(linear_clamp, uv, 0.0f).rgb, far_blend);
    }
    float4 near_layer = near_tex.SampleLevel(linear_clamp, uv, 0.0f);
    if (near_layer.a > 0.0f) {
        color = color * (1.0f - saturate(near_layer.a)) + near_layer.rgb;
    }
    out_rgba[gid.xy] = float4(sanitize_hdr(color), 1.0f);
}
