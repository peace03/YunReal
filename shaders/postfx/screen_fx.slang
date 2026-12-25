// Phase I-4 screen effects on a tone-mapped image (render/screen_fx.hpp): refraction (shockwave rings,
// heat, underwater, glass, hold charge, transition lens), fluid backdrop, layer reveal. One fullscreen
// triangle; a pixel nothing touches is copied texel for texel. Colours are display (sRGB) values.
#include "../common/proc_noise.slang"
#include "../common/fluid_sample.slang"

static const uint kReveal = 1u;
static const uint kDistort = 2u;
static const uint kBackdrop = 4u;
static const uint kUiLayer = 8u;   // reveal between two images: under it (g_under) and with it (g_src)
static const uint kPlume = 16u;    // the fluid is a plume: its density cuts it out
static const uint kReversedZ = 32u;
static const uint kMaxRings = 8u;

struct Ring {
    float4 a; // xy centre (uv), z radius, w width (both in screen heights)
    float4 b; // x strength (screen heights), y dispersion, z brightness
};

[[vk::binding(0, 0)]]
cbuffer ScreenFxConstants {
    float4 resolution;   // xy size, zw 1 / size
    uint4 flags;         // x kReveal.., y ring count, z cover (0 colour 1 snapshot 2 fluid 3 scan), w seed
    float4 reveal0;      // x threshold t, y band, z mask kind (0 noise 1 fluid 2 sweep 3 radial), w invert
    float4 reveal1;      // x 1 / noise size, y noise share, z edge intensity, w time
    float4 reveal2;      // xy sweep direction, zw radial centre
    float4 cover_color;  // rgb
    float4 edge_color;   // rgb
    float4 distort0;     // x kind (0 heat 1 underwater 2 glass), y strength, z scale, w dispersion
    float4 distort_rect; // x0 y0 x1 y1
    float4 distort1;     // x softness, y time, z tint amount
    float4 tint;         // rgb
    float4 lens;         // xy centre, z charge amount, w transition lens amount
    float4 backdrop0;    // x opacity, y tiling, z softness, w fluid frame
    float4 backdrop_rect;
    float4 color_a;
    float4 color_b;
    float4 camera;       // x near, y far
    Ring rings[kMaxRings];
};

[[vk::binding(1, 0)]] Texture2D<float4> g_src;
[[vk::binding(2, 0)]] Texture2D<float4> g_under;    // UI layer: the image without the UI
[[vk::binding(3, 0)]] Texture2D<float4> g_snapshot;
[[vk::binding(4, 0)]] Texture2D<float> g_depth;
[[vk::binding(5, 0)]] Texture2D<float4> g_normal;
[[vk::binding(6, 0)]] Texture2DArray<float4> g_fluid;
[[vk::binding(7, 0)]] SamplerState g_clamp;
[[vk::binding(8, 0)]] SamplerState g_repeat;

struct VsOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VsOut vs_main(uint id : SV_VertexID) {
    VsOut o;
    float2 p = float2(float((id << 1u) & 2u), float(id & 2u));
    o.position = float4(p * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.uv = p;
    return o;
}

float aspect() { return resolution.x * resolution.w; }

// 1 inside the rect, fading over `soft` at the borders that are not screen borders.
float rect_mask(float2 uv, float4 r, float soft) {
    if (any(uv < r.xy) || any(uv > r.zw)) {
        return 0.0f;
    }
    if (soft <= 0.0f) {
        return 1.0f;
    }
    float4 d = float4(r.x <= 0.0f ? 1.0f : uv.x - r.x, r.y <= 0.0f ? 1.0f : uv.y - r.y,
                      r.z >= 1.0f ? 1.0f : r.z - uv.x, r.w >= 1.0f ? 1.0f : r.w - uv.y) / soft;
    float m = saturate(min(min(d.x, d.y), min(d.z, d.w)));
    return m * m * (3.0f - 2.0f * m);
}

struct Bend {
    float2 offset; // in screen heights
    float dispersion;
    float glow;
    float tint;
};

Bend distortion_at(float2 uv) {
    Bend r;
    r.offset = float2(0.0f, 0.0f);
    r.dispersion = 0.0f;
    r.glow = 0.0f;
    r.tint = 0.0f;
    float2 p = float2(uv.x * aspect(), uv.y);
    uint count = min(flags.y, kMaxRings);
    for (uint i = 0u; i < count; ++i) {
        float2 d = p - float2(rings[i].a.x * aspect(), rings[i].a.y);
        float len = length(d);
        float x = (len - rings[i].a.z) / max(rings[i].a.w, 1e-4f);
        if (abs(x) < 1.0f && len > 1e-5f) {
            float bump = (1.0f - x * x) * (1.0f - x * x);
            r.offset -= (d / len) * (bump * rings[i].b.x);
            r.dispersion += bump * rings[i].b.y;
            r.glow += bump * saturate(x + 0.25f) * rings[i].b.z;
        }
    }
    if ((flags.x & kDistort) != 0u) {
        float m = rect_mask(uv, distort_rect, distort1.x) * distort0.y;
        float t = distort1.y;
        float2 q = p / max(distort0.z, 1e-3f);
        if (m > 0.0f) {
            float2 o;
            if (distort0.x < 0.5f) {
                // Heat haze: small cells rising quickly, mostly sideways shimmer.
                float3 a = float3(q.x * 22.0f, q.y * 13.0f + t * 3.1f, t * 0.9f);
                o = float2(pn_value3(a, flags.w) - 0.5f, (pn_value3(a + 31.7f, flags.w) - 0.5f) * 0.5f) * 0.012f;
                float3 b = float3(q.x * 47.0f, q.y * 29.0f + t * 5.3f, t * 1.7f);
                o += float2(pn_value3(b, flags.w + 1u) - 0.5f, (pn_value3(b + 11.3f, flags.w + 1u) - 0.5f) * 0.5f) * 0.006f;
            } else if (distort0.x < 1.5f) {
                // Underwater: slow swell plus a finer cross wave.
                o = float2(sin(q.y * 9.0f + t * 1.3f) + 0.5f * sin(q.y * 21.0f - t * 2.1f + q.x * 5.0f),
                           cos(q.x * 8.0f + t * 1.1f) + 0.5f * cos(q.x * 17.0f + t * 1.7f - q.y * 6.0f)) * 0.007f;
            } else {
                // Ribbed glass: static cells, sharp facets.
                float2 g = q * 14.0f;
                o = (float2(pn_value2(g, flags.w), pn_value2(g + 57.1f, flags.w)) - 0.5f) * 0.05f;
            }
            r.offset += o * m;
            r.dispersion += distort0.w * m;
            r.tint = distort1.z * m / max(distort0.y, 1e-4f);
        }
    }
    float2 c = p - float2(lens.x * aspect(), lens.y);
    if (lens.z > 0.0f) {
        // Hold charge: the image is drawn in towards the centre and trembles.
        float fall = exp(-dot(c, c) * 5.0f);
        float n = pn_value3(float3(p * 34.0f, distort1.y * 9.0f), 5u) - 0.5f;
        r.offset += c * (fall * lens.z * 0.35f) + float2(n, -n) * (0.006f * lens.z * fall);
        r.dispersion += lens.z * fall * 0.5f;
    }
    if (lens.w > 0.0f) {
        // Transition lens: swirl and barrel, strongest half way through.
        float fall = exp(-dot(c, c) * 1.6f);
        float2 side = float2(-c.y, c.x);
        r.offset += (c * -0.22f + side * 0.3f) * (fall * lens.w);
        r.dispersion += lens.w * 0.4f;
    }
    return r;
}

// `texels`: tex has the size of the target (a snapshot may be older than a resize).
float4 fetch_image(Texture2D<float4> tex, float2 uv, int2 texel, Bend b, bool texels = true) {
    if (texels && b.offset.x == 0.0f && b.offset.y == 0.0f) {
        return tex.Load(int3(texel, 0));
    }
    float2 o = float2(b.offset.x / aspect(), b.offset.y);
    float2 lo = 0.5f * resolution.zw;
    float2 hi = 1.0f - lo;
    float4 c = tex.SampleLevel(g_clamp, clamp(uv + o, lo, hi), 0.0f);
    if (b.dispersion > 0.0f) {
        float k = 0.35f * saturate(b.dispersion);
        c.r = tex.SampleLevel(g_clamp, clamp(uv + o * (1.0f + k), lo, hi), 0.0f).r;
        c.b = tex.SampleLevel(g_clamp, clamp(uv + o * (1.0f - k), lo, hi), 0.0f).b;
    }
    return c;
}

float3 fluid_color(float2 f) { return lerp(color_b.rgb, color_a.rgb, saturate(f.x)); }

// Hologram of the hidden scene from its depth and normals: outlines, rim and scan lines.
float3 scan_color(float2 uv, int2 texel) {
    uint2 size;
    g_depth.GetDimensions(size.x, size.y);
    int2 t = clamp(int2(uv * float2(size)), int2(1, 1), int2(size) - 2);
    float n = camera.x, f = camera.y;
    float z[5];
    int2 o[5] = { int2(0, 0), int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
    for (int i = 0; i < 5; ++i) {
        float d = g_depth.Load(int3(t + o[i], 0));
#ifdef YR_ORTHOGRAPHIC // n is -near (common/depth.slang)
        z[i] = (flags.x & kReversedZ) != 0u ? f - d * (f + n) : d * (f + n) - n;
#else
        z[i] = (flags.x & kReversedZ) != 0u ? n * f / max(n + d * (f - n), 1e-6f) : n * f / max(f - d * (f - n), 1e-6f);
#endif
    }
    float edge = saturate((abs(z[1] + z[2] - 2.0f * z[0]) + abs(z[3] + z[4] - 2.0f * z[0])) / (0.02f * z[0] + 0.02f));
    float3 N = g_normal.Load(int3(t, 0)).xyz;
    float3 Nx = g_normal.Load(int3(t + int2(1, 0), 0)).xyz;
    float3 Ny = g_normal.Load(int3(t + int2(0, 1), 0)).xyz;
    edge = max(edge, saturate((length(N - Nx) + length(N - Ny)) * 1.2f - 0.1f));
    bool sky = z[0] > 0.98f * f;
    float lines = 0.75f + 0.25f * sin(float(texel.y) * 2.1f);
    float fill = sky ? 0.02f : 0.08f + 0.12f * exp(-z[0] * 0.05f);
    // Depth contour every metre, thinner than a pixel far away.
    float contour = sky ? 0.0f : saturate(1.0f - abs(frac(z[0]) - 0.5f) * 60.0f / max(z[0], 1.0f)) * 0.35f;
    return cover_color.rgb + edge_color.rgb * (saturate(edge + contour) * 0.9f + fill) * lines;
}

[shader("fragment")]
float4 fs_main(VsOut input) : SV_Target0 {
    int2 texel = int2(input.position.xy);
    float2 uv = input.position.xy * resolution.zw;
    float2 p = float2(uv.x * aspect(), uv.y);
    Bend bend = distortion_at(uv);
    float4 image = fetch_image(g_src, uv, texel, bend);

    // Fluid lookup shared by the backdrop, the fluid cover and the fluid mask (gradients: uv is affine).
    float2 fuv = p * backdrop0.y;
    if ((flags.x & kPlume) != 0u) {
        float2 size = max(backdrop_rect.zw - backdrop_rect.xy, float2(1e-3f, 1e-3f));
        fuv = (uv - backdrop_rect.xy) / size * max(backdrop0.y, 1e-3f);
    }
    float2 fdx = ddx(fuv), fdy = ddy(fuv);
    bool uses_mask = (flags.x & kReveal) != 0u && ((reveal0.z > 0.5f && reveal0.z < 1.5f) || flags.z == 2u);
    float2 fluid = float2(0.0f, 0.0f);
    if ((flags.x & kBackdrop) != 0u || uses_mask) {
        fluid = fluid_sample(g_fluid, g_repeat, fuv, backdrop0.w, fdx, fdy);
    }

    if ((flags.x & kBackdrop) != 0u) {
        float a = backdrop0.x * rect_mask(uv, backdrop_rect, backdrop0.z);
        if ((flags.x & kPlume) != 0u) {
            a *= saturate(fluid.y);
        }
        image.rgb = lerp(image.rgb, fluid_color(fluid), a);
    }
    if (bend.tint > 0.0f) {
        image.rgb = lerp(image.rgb, image.rgb * tint.rgb, saturate(bend.tint));
    }
    image.rgb += bend.glow;

    if ((flags.x & kReveal) != 0u) {
        float noise = saturate((pn_fbm2(float3(p * reveal1.x, 0.0f), flags.w) - 0.2f) / 0.6f);
        float m = noise;
        if (reveal0.z > 1.5f) {
            float v;
            if (reveal0.z < 2.5f) {
                // Sweep: 0 at the first corner reached, 1 at the last one.
                float reach = abs(reveal2.x) * aspect() + abs(reveal2.y);
                v = dot(p - 0.5f * float2(aspect(), 1.0f), reveal2.xy) / max(reach, 1e-4f) + 0.5f;
            } else {
                float2 c = float2(reveal2.z * aspect(), reveal2.w);
                float2 far = max(abs(c), abs(float2(aspect(), 1.0f) - c));
                v = length(p - c) / max(length(far), 1e-4f);
            }
            v = saturate(v);
            m = lerp(reveal0.w > 0.5f ? 1.0f - v : v, noise, saturate(reveal1.y));
        } else if (reveal0.z > 0.5f) {
            m = saturate(fluid.y * 0.75f + fluid.x * 0.25f);
        }
        if (m >= reveal0.x) {
            float3 cover = cover_color.rgb;
            float glow = 1.0f;
            if ((flags.x & kUiLayer) != 0u) {
                float4 below = fetch_image(g_under, uv, texel, bend);
                cover = below.rgb;
                // The band glows on the UI only, not on the image where nothing is drawn.
                float3 ui = abs(image.rgb - below.rgb);
                glow = saturate(max(ui.r, max(ui.g, ui.b)) * 8.0f);
                image.a = below.a;
            } else if (flags.z == 1u) {
                cover = fetch_image(g_snapshot, uv, texel, bend, false).rgb;
            } else if (flags.z == 2u) {
                cover = lerp(cover_color.rgb, fluid_color(fluid), (flags.x & kPlume) != 0u ? saturate(fluid.y) : 1.0f);
            } else if (flags.z == 3u) {
                cover = scan_color(uv, texel);
            }
            float e = saturate(1.0f - (m - reveal0.x) / max(reveal0.y, 1e-4f));
            // The band also fades in and out with the reveal, so its ends do not flash.
            float run = saturate((reveal0.x + reveal0.y) * 8.0f) * saturate((1.0f - reveal0.x) * 8.0f);
            image.rgb = cover + edge_color.rgb * (e * e * reveal1.z * run * glow);
        }
    }
    return float4(saturate(image.rgb), image.a);
}
