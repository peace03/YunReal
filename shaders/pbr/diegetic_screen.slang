// Item 195 (Phase C2): diegetic RTT screen. One thread per screen texel: the texel's cell of the
// monospace grid picks a glyph of the MSDF atlas; median(r, g, b) gives the sharp glyph edge at any
// scale, the atlas alpha (true distance) a soft phosphor glow. Scanlines, vignette and a block
// cursor make it read as a CRT-style terminal. Output is linear emissive colour.

[[vk::binding(0, 0)]]
cbuffer ScreenConstants {
    uint width;
    uint height;
    uint columns;
    uint rows;
    uint atlas_columns;
    uint cell_w;   // atlas cell incl. padding (px)
    uint cell_h;
    uint pad_px;
    float px_range;
    float brightness;
    float scanlines;
    float vignette;
    int cursor_cell;
    float time_seconds;
    uint atlas_width;
    uint atlas_height;
    float4 text_color;
    float4 accent_color;
    float4 alert_color;
    float4 background;
};

[[vk::binding(1, 0)]]
Texture2D<float4> atlas;

[[vk::binding(2, 0)]]
StructuredBuffer<uint> cells;

[[vk::binding(3, 0)]]
SamplerState linear_clamp;

[[vk::binding(4, 0)]]
[[vk::image_format("rgba8")]]
RWTexture2D<float4> out_screen;

float median3(float3 v) {
    return max(min(v.r, v.g), min(max(v.r, v.g), v.b));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }
    float2 p = (float2(gid.xy) + 0.5f) / float2(float(width), float(height)); // 0..1
    float2 grid = p * float2(float(columns), float(rows));
    uint2 cell = min(uint2(grid), uint2(columns - 1u, rows - 1u));
    float2 local = grid - float2(cell);
    uint index = cell.y * columns + cell.x;
    uint code = cells[index];
    uint glyph = code & 0xFFFFu;
    uint style = code >> 16u;

    float3 ink = style == 1u ? accent_color.rgb : (style == 2u ? alert_color.rgb : text_color.rgb);
    float3 color = background.rgb;
    float coverage = 0.0f;
    float glow = 0.0f;
    if (glyph != 0u) {
        uint g = glyph - 1u;
        float2 origin = float2(float(g % atlas_columns) * float(cell_w), float(g / atlas_columns) * float(cell_h));
        float2 inner = float2(float(cell_w - 2u * pad_px), float(cell_h - 2u * pad_px));
        float2 texel = origin + float(pad_px) + local * inner;
        float4 s = atlas.SampleLevel(linear_clamp, texel / float2(float(atlas_width), float(atlas_height)), 0.0f);
        // Screen pixels per atlas pixel: the distance range scales to the drawn size.
        float screen_scale = (float(width) / float(columns)) / inner.x;
        float sd = (median3(s.rgb) - 0.5f) * px_range * screen_scale;
        coverage = saturate(sd + 0.5f);
        float true_sd = (s.a - 0.5f) * px_range; // atlas px, + inside
        glow = exp(min(true_sd, 0.0f) * 0.9f) * 0.35f;
    }
    bool cursor = int(index) == cursor_cell;
    if (style == 3u || cursor) {
        // Inverse bar / cursor block: lit cell, dark glyph.
        color = lerp(ink * 0.85f, background.rgb, coverage);
    } else {
        color = background.rgb + ink * glow * 0.4f;
        color = lerp(color, ink, coverage);
    }
    // CRT finish: every other line darker, slow roll band, vignette.
    float line = (gid.y & 1u) == 0u ? 1.0f : 1.0f - scanlines;
    float roll = 1.0f + 0.04f * sin(p.y * 6.2831f * 1.5f - time_seconds * 1.7f);
    float2 c = p - 0.5f;
    float vig = saturate(1.0f - vignette * dot(c, c) * 2.4f);
    color *= line * roll * vig * brightness;
    out_screen[gid.xy] = float4(max(color, 0.0f), 1.0f);
}
