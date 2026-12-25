// Style presets, first pass into a small target: fs_cells = one texel per big pixel (retro_3d,
// pixel_art, 1bit), fs_paint = half-size edge-preserving smoothing (cel_shading, watercolor).
#include "style_common.slang"

float3 linear_to_oklab(float3 c) {
    float3 lms = float3(dot(c, float3(0.4122214708f, 0.5363325363f, 0.0514459929f)),
                        dot(c, float3(0.2119034982f, 0.6806995451f, 0.1073969566f)),
                        dot(c, float3(0.0883024619f, 0.2817188376f, 0.6299787005f)));
    lms = pow(max(lms, 0.0f), 1.0f / 3.0f);
    return float3(dot(lms, float3(0.2104542553f, 0.7936177850f, -0.0040720468f)),
                  dot(lms, float3(1.9779984951f, -2.4285922050f, 0.4505937099f)),
                  dot(lms, float3(0.0259040371f, 0.7827717662f, -0.8086757660f)));
}
float3 oklab_to_linear(float3 c) {
    float3 lms = float3(c.x + 0.3963377774f * c.y + 0.2158037573f * c.z,
                        c.x - 0.1055613458f * c.y - 0.0638541728f * c.z,
                        c.x - 0.0894841775f * c.y - 1.2914855480f * c.z);
    lms = lms * lms * lms;
    return float3(dot(lms, float3(4.0767416621f, -3.3077115913f, 0.2309699292f)),
                  dot(lms, float3(-1.2684380046f, 2.6097574011f, -0.3413193965f)),
                  dot(lms, float3(-0.0041960863f, -0.7034186147f, 1.7076147010f)));
}

/// Pixel-art palette: `levels` lightness steps of 12 hues in a muted and a vivid row, plus greys.
/// As painted palettes do, shadows lean to blue and lights to yellow.
float3 palette_entry(int hue, int step_i, int vivid, int levels) {
    float t = float(step_i) / float(max(levels - 1, 1));
    float L = lerp(0.2f, 0.95f, t);
    if (hue < 0) return float3(L, 0.0f, lerp(-0.012f, 0.012f, t));
    float h = float(hue) * (6.2831853f / 12.0f);
    float C = (vivid != 0 ? 0.13f : 0.06f) * (1.0f - 1.3f * (t - 0.5f) * (t - 0.5f));
    float2 ab = float2(cos(h), sin(h)) * C + float2(-0.004f, 0.02f) * (t - 0.4f);
    return float3(L, ab);
}

float3 to_palette(float3 lin, int2 cell, float dither) {
    float3 c = linear_to_oklab(lin);
    c.yz *= 1.3f;
    int levels = clamp(int(params.w), 3, 12);
    float best = 1e9f, second = 1e9f;
    float3 a = c, b = c;
    for (int hue = -1; hue < 12; ++hue) {
        for (int vivid = 0; vivid < (hue < 0 ? 1 : 2); ++vivid) {
            for (int s = 0; s < levels; ++s) {
                float3 e = palette_entry(hue, s, vivid, levels);
                float3 d = (e - c) * float3(1.0f, 2.2f, 2.2f);
                float dist = dot(d, d);
                if (dist < best) {
                    second = best;
                    b = a;
                    best = dist;
                    a = e;
                } else if (dist < second) {
                    second = dist;
                    b = e;
                }
            }
        }
    }
    // Checker dither only close to the middle between two entries: flat areas stay flat.
    float3 ab = b - a;
    float t = dot(c - a, ab) / max(dot(ab, ab), 1e-6f);
    bool odd = ((cell.x + cell.y) & 1) != 0;
    return oklab_to_linear(t > 0.5f - 0.08f * dither && odd ? b : a);
}

[shader("fragment")]
float4 fs_cells(StyleVertex input) : SV_Target0 {
    int2 cell = int2(input.position.xy);
    int size = int(grid.z);
    int2 centre = clamp_px(cell * size + size / 2);
#if defined(STYLE_RETRO)
    // One unfiltered sample per pixel, as the hardware did: edges stay jagged and textures shimmer.
    float3 c = g_source.Load(int3(centre, 0)).rgb;
    static const int kDither[16] = {-4, 0, -3, 1, 2, -2, 3, -1, -3, 1, -4, 0, 3, -1, 2, -2};
    float steps = clamp(params.w, 2.0f, 64.0f);
    float3 v = saturate(lerp(0.5f, c, 1.08f)) * 255.0f + float(kDither[(cell.y & 3) * 4 + (cell.x & 3)]);
    c = floor(saturate(v / 255.0f) * steps - 1e-3f);
    return float4(saturate(max(c, 0.0f) / (steps - 1.0f)), 1.0f);
#else
    // Average of 4x4 bilinear samples over the big pixel, in linear light.
    float3 sum = 0.0f;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            float2 px = (float2(cell) + (float2(x, y) + 0.5f) / 4.0f) * grid.z;
            sum += to_linear(g_source.SampleLevel(g_linear, min(px * resolution.zw, 1.0f), 0.0f).rgb);
        }
    }
    float3 c = sum / 16.0f;
    StyleEdge e = find_edge(centre, size);
    float open = 1.0f - clutter(centre, 4.0f * grid.z);
#if defined(STYLE_PIXEL_ART)
    // One dark pixel on the near side of a silhouette, a light one on creases that catch light.
    float outline = e.front ? smoothstep(0.035f, 0.07f, e.depth) * open : 0.0f;
    float ridge = (1.0f - outline) * smoothstep(0.3f, 0.6f, e.crease) * (e.depth < 0.03f ? open : 0.0f);
    float amount = saturate(params.y);
    c *= lerp(1.0f, 1.45f, ridge * amount);
    c = lerp(c, c * 0.22f + ink.rgb * 0.5f, outline * amount);
    return float4(to_srgb(to_palette(c, cell, open)), 1.0f);
#else
    // 1bit: ordered dither of the tone, then lines in whichever colour the surroundings are not.
    float tone = to_srgb(luma(c).xxx).x;
    tone = saturate((tone - 0.08f) / 0.74f);
    tone = tone * tone * (3.0f - 2.0f * tone); // fewer checkered mid tones
    tone = saturate((tone - 0.5f) * 1.25f + 0.5f);
    float on = tone > bayer8(cell) ? 1.0f : 0.0f;
    float edge_v = max(e.front ? smoothstep(0.03f, 0.06f, e.depth) : 0.0f, smoothstep(0.35f, 0.6f, e.crease)) * open;
    if (!e.sky && edge_v * params.y > 0.5f) on = tone > 0.5f ? 0.0f : 1.0f;
    return float4(on.xxx, 1.0f);
#endif
#endif
}

/// Generalised Kuwahara over four overlapping quadrants: smooths inside shapes, keeps their borders.
[shader("fragment")]
float4 fs_paint(StyleVertex input) : SV_Target0 {
    int radius = clamp(int(grid.w), 1, 6);
    float2 texel = resolution.zw * 2.0f;
    float3 total = 0.0f;
    float weights = 0.0f;
    for (int q = 0; q < 4; ++q) {
        float2 dir = float2((q & 1) != 0 ? 1.0f : -1.0f, (q & 2) != 0 ? 1.0f : -1.0f);
        float3 m = 0.0f, s = 0.0f;
        for (int y = 0; y <= radius; ++y) {
            for (int x = 0; x <= radius; ++x) {
                float3 c = g_source.SampleLevel(g_linear, input.uv + float2(x, y) * dir * texel, 0.0f).rgb;
                m += c;
                s += c * c;
            }
        }
        float n = float((radius + 1) * (radius + 1));
        m /= n;
        float3 var3 = max(s / n - m * m, 0.0f);
        float v = 1e-4f + var3.r + var3.g + var3.b;
        float w = 1.0f / (v * v * v * v);
        total += m * w;
        weights += w;
    }
    return float4(total / weights, 1.0f);
}
