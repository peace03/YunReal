// Style presets, final pass: one entry per preset (render/style_pass.cpp). Every entry reads the
// finished display image and writes it back; strength 0 returns the image unchanged.
#include "style_common.slang"

[shader("vertex")]
StyleVertex vs_main(uint id : SV_VertexID) {
    StyleVertex o;
    o.uv = float2(float((id << 1u) & 2u), float(id & 2u));
    o.position = float4(o.uv.x * 2.0f - 1.0f, 1.0f - o.uv.y * 2.0f, 0.0f, 1.0f);
    return o;
}

float4 blend_out(int2 p, float3 display) {
    float4 src = g_source.Load(int3(p, 0));
    return float4(lerp(src.rgb, saturate(display), params.x), src.a);
}

/// Big pixels of the prep pass at full size (retro_3d, pixel_art).
[shader("fragment")]
float4 fs_cells(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    return blend_out(p, g_prep.Load(int3(p / int(grid.z), 0)).rgb);
}

[shader("fragment")]
float4 fs_1bit(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float on = g_prep.Load(int3(p / int(grid.z), 0)).r;
    return blend_out(p, to_srgb(on > 0.5f ? paper.rgb : ink.rgb));
}

[shader("fragment")]
float4 fs_cel(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float3 flat_c = to_linear(g_prep.SampleLevel(g_linear, input.uv, 0.0f).rgb);
    float levels = clamp(params.w, 2.0f, 8.0f);
    float d = g_depth.Load(int3(p, 0));
    float3 c = flat_c;
    if (d > 0.0f) {
        // Light = smoothed image / albedo: the texture cancels out, so the bands follow the light alone.
        float surface = luma(g_albedo.Load(int3(p, 0)).rgb) + 0.04f;
        float light = max(luma(flat_c) / surface, 0.02f);
        float x = saturate(light / (light + 0.55f)) * levels;
        float band = floor(x);
        float soft = 0.018f;
        float q = (band + smoothstep(0.5f - soft, 0.5f + soft, x - band)) / levels;
        q = clamp(q, 0.5f / levels, 1.0f - 0.6f / levels); // the top band is a flat highlight
        float target = 0.55f * q / (1.0f - q);
        float over = saturate(light / 2.2f - 1.0f); // fog, smoke, glow: light the surface did not reflect
        c = flat_c * lerp(target / light, 1.0f, over);
        c = lerp(c * float3(0.82f, 0.88f, 1.12f), c, saturate(q * 2.0f)); // cool shadows
    }
    float l = luma(c);
    c = max(lerp(l.xxx, c, 1.35f), 0.0f);
    int width = max(int(resolution.y / 1080.0f + 0.5f), 1);
    float edge = ink_line(p, width, 0.012f, 0.3f) * params.y;
    edge *= 1.0f - 0.85f * clutter(p, 16.0f * resolution.y / 1080.0f);
    c = lerp(c, ink.rgb + c * 0.06f, saturate(edge));
    return blend_out(p, to_srgb(c));
}

/// One set of parallel pencil strokes; `y` runs across them in stroke units, `aa` is a pixel in them.
float strokes(float2 xy, float dark, float aa, float seed) {
    float row = floor(xy.y);
    float wobble = (value_noise(float2(xy.x * 0.35f, row * 7.3f + seed)) - 0.5f) * 0.28f;
    float across = abs(frac(xy.y + wobble) - 0.5f);
    float half_w = 0.10f + 0.26f * dark;
    float core = 1.0f - smoothstep(half_w - aa, half_w + aa, across);
    float pressure = 0.55f + 0.45f * value_noise(float2(xy.x * 0.22f + row * 13.7f, row + seed));
    return core * pressure;
}

float hatch(float2 xy, float tone, float aa) {
    // Three directions join in as the tone darkens.
    const float2 r0 = float2(0.7986f, 0.6018f), r1 = float2(-0.7193f, 0.6947f), r2 = float2(0.1736f, 0.9848f);
    float d0 = saturate((0.80f - tone) / 0.45f), d1 = saturate((0.50f - tone) / 0.35f), d2 = saturate((0.26f - tone) / 0.22f);
    float h = 0.0f;
    if (d0 > 0.0f) h = max(h, strokes(float2(dot(xy, r0), dot(xy, float2(-r0.y, r0.x))), d0, aa, 3.1f) * saturate(d0 * 4.0f));
    if (d1 > 0.0f) h = max(h, strokes(float2(dot(xy, r1), dot(xy, float2(-r1.y, r1.x))), d1, aa, 47.0f) * saturate(d1 * 4.0f));
    if (d2 > 0.0f) h = max(h, strokes(float2(dot(xy, r2), dot(xy, float2(-r2.y, r2.x))), d2, aa, 91.0f) * saturate(d2 * 4.0f));
    return h;
}

[shader("fragment")]
float4 fs_sketch(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float unit = resolution.y / 1080.0f;
    float2 paper_p = input.position.xy / unit;
    float grain = fbm(paper_p * 0.42f);
    float d = g_depth.Load(int3(p, 0));
    float tone = saturate(luma(g_prep.SampleLevel(g_linear, input.uv, 0.0f).rgb) * 1.18f + 0.04f);
    float period = max(7.0f * params.z * unit, 2.0f); // stroke spacing in pixels
    float mark;
    if (d > 0.0f) {
        // Strokes live on the surface (dominant-axis projection), so they do not slide under a moving
        // camera; their spacing snaps to powers of two in metres and cross-fades between two sizes.
        float3 w = world_position(input.uv, d);
        float3 n = g_normal.Load(int3(p, 0)).xyz;
        float3 a = abs(n);
        float2 s = a.y >= max(a.x, a.z) ? w.xz : (a.x > a.z ? w.zy : w.xy);
        float px_world = depth0.z > 0.5f ? depth0.w : depth0.w * view_depth(d);
        float facing = clamp(abs(dot(n, view_dir.xyz)), 0.3f, 1.0f);
        float lod = log2(max(px_world * period / facing, 1e-6f));
        float l0 = floor(lod);
        float t = smoothstep(0.35f, 0.65f, lod - l0);
        float s0 = exp2(l0), s1 = s0 * 2.0f;
        float aa = px_world / facing;
        mark = lerp(hatch(s / s0, tone, aa / s0), hatch(s / s1, tone, aa / s1), t);
    } else {
        mark = hatch(input.position.xy / period, saturate(tone * 0.6f + 0.42f), 1.0f / period) * 0.5f;
    }
    mark *= smoothstep(0.18f, 0.62f, grain + 0.25f * (1.0f - tone));
    // Two slightly displaced outlines, as if drawn twice.
    float2 j = (float2(value_noise(paper_p * 0.031f), value_noise(paper_p * 0.031f + 71.0f)) - 0.5f) * 5.0f * unit;
    float line_v = max(ink_line(p + int2(j), 1, 0.012f, 0.28f), 0.7f * ink_line(p + int2(j.yx * float2(-1.1f, 1.3f)), 1, 0.02f, 0.4f));
    line_v *= 0.65f + 0.35f * smoothstep(0.25f, 0.6f, grain);
    // Foliage is too fine for strokes: smudged graphite carries its tone instead.
    float busy = clutter(p, 16.0f * unit);
    line_v *= 1.0f - 0.8f * busy;
    float fine = lerp(tone, luma(g_source.Load(int3(p, 0)).rgb), 0.5f);
    float grey = lerp(0.16f, 1.0f, smoothstep(0.04f, 0.5f, fine)) + 0.12f * (grain - 0.5f); // display value
    float smudge = busy * (1.0f - pow(saturate(grey), 2.2f)); // the blend with the paper below is linear
    float graphite = saturate(max(max(mark * 0.72f, smudge), line_v * params.y));
    float3 sheet = paper.rgb * (0.93f + 0.10f * grain);
    return blend_out(p, to_srgb(lerp(sheet, ink.rgb, graphite)));
}

[shader("fragment")]
float4 fs_watercolor(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float unit = resolution.y / 1080.0f * params.z;
    float2 paper_p = input.position.xy / unit;
    // The paper's grain and slow flow push the paint around a little.
    float2 flow = float2(fbm(paper_p * 0.018f), fbm(paper_p * 0.018f + 53.0f)) - 0.5f;
    float2 rough = float2(value_noise(paper_p * 0.16f), value_noise(paper_p * 0.16f + 19.0f)) - 0.5f;
    float2 uv = input.uv + (flow * 14.0f + rough * 3.5f) * unit * resolution.zw;
    float3 c = to_linear(g_prep.SampleLevel(g_linear, uv, 0.0f).rgb);
    // Pigment gathers where the wash ends: darker rim along colour borders.
    float2 o = 3.0f * unit * resolution.zw;
    float3 dx = g_prep.SampleLevel(g_linear, uv + float2(o.x, 0), 0.0f).rgb - g_prep.SampleLevel(g_linear, uv - float2(o.x, 0), 0.0f).rgb;
    float3 dy = g_prep.SampleLevel(g_linear, uv + float2(0, o.y), 0.0f).rgb - g_prep.SampleLevel(g_linear, uv - float2(0, o.y), 0.0f).rgb;
    float rim = saturate(sqrt(dot(dx, dx) + dot(dy, dy)) * 1.6f - 0.08f);
    float l = luma(c);
    c = max(lerp(l.xxx, c, 1.75f), 0.0f);
    c = pow(c, 0.62f);                          // thin washes: light, transparent colour
    c = lerp(c, c * paper.rgb + 0.10f * paper.rgb, 0.85f);
    float height = fbm(paper_p * 0.33f);        // paper tooth
    float blot = fbm(paper_p * 0.0075f + 7.0f); // uneven wash
    float density = 1.0f + 0.8f * (height - 0.5f) + 0.75f * (blot - 0.5f) + 1.5f * rim * params.y;
    c = saturate(c);
    c = saturate(c - (c - c * c) * (density - 1.0f)); // pigment density (Bousseau et al. 2006)
    // The wash stops short of some silhouettes and leaves a sliver of bare paper.
    float gap = find_edge(int2(p + int2(flow * 10.0f * unit)), max(int(1.5f * unit), 1)).depth;
    gap *= 1.0f - clutter(p, 24.0f * unit);
    c = lerp(c, paper.rgb, 0.55f * smoothstep(0.05f, 0.15f, gap) * smoothstep(0.5f, 0.62f, value_noise(paper_p * 0.05f)));
    // Loose edge of the painted area.
    float2 b = min(input.position.xy, resolution.xy - input.position.xy) / unit;
    float border = min(b.x, b.y) - 16.0f - 26.0f * fbm(paper_p * 0.03f + 3.0f);
    c = lerp(paper.rgb * (0.95f + 0.07f * height), c, smoothstep(-2.0f, 5.0f, border));
    return blend_out(p, to_srgb(c));
}

/// Triangle edges (drawn by the wireframe pass into g_wire_depth) over plain clay.
[shader("fragment")]
float4 fs_wireframe(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float d = g_depth.Load(int3(p, 0));
    float3 c = paper.rgb * 0.35f;
    if (d > 0.0f) {
        float3 n = g_normal.Load(int3(p, 0)).xyz;
        float facing = saturate(dot(n, view_dir.xyz));
        c = paper.rgb * (0.45f + 0.75f * facing + 0.25f * saturate(n.y));
    }
    // A line shows when it is not behind the surface around the pixel; dense meshes thin out.
    float line_v = 0.0f, covered = 0.0f;
    int width = params.y > 1.5f ? 1 : 0;
    float behind = d;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) behind = min(behind, g_depth.Load(int3(clamp_px(p + int2(x, y)), 0)));
    }
    for (int j = -2; j <= 2; ++j) {
        for (int i = -2; i <= 2; ++i) {
            float w = g_wire_depth.Load(int3(clamp_px(p + int2(i, j)), 0));
            bool visible = w > 0.0f && w >= behind * 0.997f;
            if (!visible) continue;
            covered += 1.0f;
            if (max(abs(i), abs(j)) <= width) line_v = 1.0f;
        }
    }
    line_v *= lerp(1.0f, 0.3f, smoothstep(0.35f, 0.9f, covered / 25.0f)) * saturate(params.y);
    return float4(blend_out(p, to_srgb(lerp(c, ink.rgb, line_v))).rgb, 1.0f);
}

/// Untextured geometry: a neutral material under a key light over the viewer's left shoulder.
/// g_prep holds ambient occlusion when grid.w is set.
[shader("fragment")]
float4 fs_clay(StyleVertex input) : SV_Target0 {
    int2 p = int2(input.position.xy);
    float3 c = paper.rgb * 0.12f; // sky
    if (g_depth.Load(int3(p, 0)) > 0.0f) {
        float3 n = normalize(g_normal.Load(int3(p, 0)).xyz);
        float3 v = view_dir.xyz;
        float3 right = normalize(cross(float3(0, 1, 0), v) + float3(1e-4f, 0, 0));
        float3 key = normalize(v + float3(0, 0.9f, 0) - 0.7f * right);
        float half_key = 0.5f + 0.5f * dot(n, key);
        float light = 0.22f + 0.13f * n.y + 0.75f * half_key * half_key;
        if (grid.w > 0.0f) {
            float2 o = resolution.zw; // the AO is noisy and half size: average a small tent
            float ao = g_prep.SampleLevel(g_linear, input.uv + float2(o.x, o.y), 0.0f).r + g_prep.SampleLevel(g_linear, input.uv + float2(-o.x, o.y), 0.0f).r +
                       g_prep.SampleLevel(g_linear, input.uv + float2(o.x, -o.y), 0.0f).r + g_prep.SampleLevel(g_linear, input.uv - o, 0.0f).r;
            light *= 0.25f * ao;
        }
        c = paper.rgb * light;
    }
    return float4(blend_out(p, to_srgb(c)).rgb, 1.0f);
}
