// Phase H-b lens droplets: water drops, trickling runners, splashes and dust on the camera lens,
// generated at half resolution. The tone mapping variant YR_LENS_DROPLETS reads the result once per
// pixel (tonemap_agx.slang) and refracts the HDR image, so there is no full-resolution copy pass.
//   out.xy: UV offset of the refracted sample, out.z: water mask 0-1,
//   out.w: > 0 specular glint, < 0 dust opacity.
// Everything is procedural (no texture). Units: p = lens plane, 1 = image height, y down; q = p turned
// so that +y is gravity (runners only: resting drops stay where they are when the camera rolls).

[[vk::binding(0, 0)]]
cbuffer LensConstants {
    uint width;
    uint height;
    float aspect;
    float size;         // drop size multiplier
    float wet;          // 0-1 rain film coverage
    float splash;       // 0-1 water splash coverage
    float dust;         // 0-1 dust coverage
    float life;         // seconds of rain that hit the lens (drop life cycles)
    float flow;         // integrated trickle distance (image heights)
    float trickle;      // 0-1 share of the columns with a runner
    float refraction;
    float highlight;
    float2 gravity;     // unit screen direction (y down)
    float2 splash_uv;
    uint seed;          // splash count (new drop pattern per splash)
    uint dust_seed;
    float2 pad;
};

[[vk::binding(1, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_lens;

struct Lens {
    float2 offset;
    float mask;
    float light;
};

uint pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

// Four [0, 1) values of an integer cell.
float4 rand4(int2 c, uint salt) {
    uint h = pcg(uint(c.x) + pcg(uint(c.y) + pcg(salt)));
    uint h2 = pcg(h);
    return float4(float(h & 0xFFFFu), float(h >> 16u), float(h2 & 0xFFFFu), float(h2 >> 16u)) / 65536.0f;
}

// One convex drop of radius r at offset d from its centre: a small inverted wide-angle image
// (offset against d), stronger at the rim, plus a glint on the upper left.
void add_drop(inout Lens l, float2 d, float r, float strength) {
    if (r <= 1e-4f) return;
    float2 n = d / r;
    float l2 = dot(n, n);
    if (l2 >= 1.0f) return;
    float texel = 1.0f / float(height);
    float edge = clamp(2.0f * texel / r, 0.22f, 0.9f);
    float m = smoothstep(0.0f, edge, 1.0f - sqrt(l2)) * strength * saturate(r / (1.5f * texel));
    if (m <= l.mask) return;
    l.mask = m;
    l.offset = -d * (1.0f + 5.0f * refraction * (0.7f + 0.8f * l2 * l2));
    float2 g = n - float2(-0.34f, -0.42f);
    l.light = highlight * m * saturate(1.0f - dot(g, g) * 14.0f);
}

// Resting drops: one per cell of a grid with randomly shifted rows. `cycle` > 0: every drop lands,
// rests and dries on its own clock; the coverage threshold shrinks drops instead of popping them.
void rest_layer(inout Lens l, float2 q, float cell, float amount, uint salt, bool cycle, float2 stretch) {
    if (amount <= 0.0f) return;
    float2 g = q / cell;
    int row = int(floor(g.y));
    g.x += rand4(int2(row, 77), salt).x * 13.0f;
    int2 c = int2(floor(g));
    float grow = 1.0f;
    uint n = 0u;
    if (cycle) {
        float2 clock = rand4(c, salt + 1u).xy;
        float ct = life / lerp(5.0f, 13.0f, clock.x) + clock.y;
        n = uint(ct);
        float u = ct - float(n);
        grow = smoothstep(0.0f, 0.03f, u) * (1.0f - smoothstep(0.5f, 1.0f, u));
    }
    float4 h = rand4(c, salt + 2u + n * 31u);
    float a = saturate((amount - h.x) * 5.0f) * grow;
    if (a <= 0.0f) return;
    float r = 0.36f * (0.4f + 0.6f * h.y * h.y) * sqrt(a);
    float2 d = g - float2(c) - 0.5f - (h.zw - 0.5f) * (0.9f - 2.0f * r);
    // Not a perfect disc: a slight sag plus a skew.
    d = float2(d.x + 0.25f * (h.z - 0.5f) * d.y, d.y * (d.y > 0.0f ? 0.88f : 1.12f));
    float along = dot(d, stretch);
    d -= stretch * (along * 0.35f);
    add_drop(l, d * cell, r * cell, 1.0f);
}

float runner_x(float y, float2 ph) {
    return 0.6f * sin(y * 9.0f + ph.x * 6.283f) + 0.3f * sin(y * 23.0f + ph.y * 6.283f);
}

// Runners: one drop per column sliding down with stick-slip, a thin wet trail and beads behind it.
void trickle_layer(inout Lens l, float2 q, float col, float amount, uint salt) {
    if (amount <= 0.0f) return;
    int c = int(floor(q.x / col));
    float4 k = rand4(int2(c, 5), salt);
    float ct = flow * lerp(0.55f, 1.3f, k.x) + k.y * 7.0f;
    uint n = uint(ct);
    float u = ct - float(n);
    float4 h = rand4(int2(c, int(n & 0xFFFFu)), salt + 1u);
    float a = saturate((amount - h.x) * 5.0f);
    if (a <= 0.0f) return;
    float slip = u + 0.028f * sin(u * 31.4159f + h.w * 6.283f); // nearly stops five times per run
    float extent = 0.5f * (abs(gravity.y) + abs(gravity.x) * aspect) / size; // image half size along gravity
    float head = lerp(-extent - 0.12f, extent + 0.5f, slip);
    float r = col * 0.17f * (0.65f + 0.7f * h.y) * sqrt(a);
    float cx = (float(c) + 0.5f) * col;
    float x = q.x - cx - col * 0.24f * runner_x(q.y, h.zw);
    float behind = head - q.y;
    const float kTrail = 0.42f;
    if (behind > 0.0f && behind < kTrail) {
        float fade = 1.0f - behind / kTrail;
        // Wet streak: a shallow cylinder, refracts sideways only.
        float w = r * (0.45f + 0.35f * fade);
        float s = x / w;
        if (abs(s) < 1.0f) {
            float m = (1.0f - s * s) * sqrt(fade) * 0.9f;
            if (m > l.mask) {
                l.mask = m;
                l.offset = float2(-x * 6.0f * refraction, 0.0f);
                l.light = 0.0f;
            }
        }
        // Beads left behind, drying toward the end of the trail.
        float step = r * 2.6f;
        int b = int(floor(q.y / step));
        float4 bh = rand4(int2(c * 911 + int(n & 0xFFFFu), b), salt + 2u);
        float by = (float(b) + 0.3f + 0.4f * bh.x) * step;
        float bx = cx + col * 0.24f * runner_x(by, h.zw) + (bh.y - 0.5f) * r * 0.7f;
        if (by < head - r) {
            add_drop(l, float2(q.x - bx, q.y - by), r * 0.62f * bh.z * sqrt(fade), 1.0f);
        }
    }
    // Teardrop head, longer above its centre.
    float2 d = float2(q.x - cx - col * 0.24f * runner_x(head, h.zw), q.y - head);
    d.y *= d.y < 0.0f ? 0.55f : 0.9f;
    add_drop(l, d, r, 1.0f);
}

float value_noise(float2 x, uint salt) {
    int2 i = int2(floor(x));
    float2 f = x - float2(i);
    float2 u = f * f * (3.0f - 2.0f * f);
    float a = rand4(i, salt).x;
    float b = rand4(i + int2(1, 0), salt).x;
    float c = rand4(i + int2(0, 1), salt).x;
    float d = rand4(i + int2(1, 1), salt).x;
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Soft out-of-focus specks and a thin uneven film.
float dust_opacity(float2 q, float amount) {
    float2 t = float2(0.8f * q.x - 0.6f * q.y, 0.6f * q.x + 0.8f * q.y);
    float film = value_noise(q * 5.0f, dust_seed + 401u) *
                 (0.6f * value_noise(t * 17.0f, dust_seed + 402u) + 0.4f * value_noise(q * 41.0f, dust_seed + 404u));
    float o = 0.75f * amount * smoothstep(0.08f, 0.6f, film);
    for (uint k = 0u; k < 2u; ++k) {
        float cell = k == 0u ? 0.045f : 0.017f;
        float2 g = q / cell + float2(0.37f, 0.71f) * float(k);
        g = float2(0.8f * g.x - 0.6f * g.y, 0.6f * g.x + 0.8f * g.y); // turned and row-shifted: no visible grid
        g.x += rand4(int2(int(floor(g.y)), 78), dust_seed + k).x * 13.0f;
        int2 c = int2(floor(g));
        float4 h = rand4(c, dust_seed * 7u + 403u + k);
        float a = saturate((amount - h.x) * 4.0f);
        float r = 0.1f + 0.26f * h.y;
        float2 d = g - float2(c) - 0.5f - (h.zw - 0.5f) * (1.0f - 2.0f * r);
        d.x += 0.4f * (h.w - 0.5f) * d.y;
        float s = saturate(1.0f - dot(d, d) / (r * r));
        o = max(o, a * s * (k == 0u ? 0.6f : 0.85f) * (0.6f + 0.4f * h.z));
    }
    return saturate(o);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_lens_droplets(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) return;
    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    float2 p = (uv - 0.5f) * float2(aspect, 1.0f);
    float2 right = float2(gravity.y, -gravity.x);
    float2 q = float2(dot(p, right), dot(p, gravity));
    float2 ps = p / size;

    Lens l;
    l.offset = float2(0.0f, 0.0f);
    l.mask = 0.0f;
    l.light = 0.0f;
    float2 none = float2(0.0f, 0.0f);

    trickle_layer(l, q / size, 0.115f, trickle, 11u);
    l.offset = right * l.offset.x + gravity * l.offset.y;
    rest_layer(l, ps, 0.085f, wet * 0.75f, 21u, true, none);
    rest_layer(l, ps, 0.042f, wet * 1.1f, 31u, true, none);
    rest_layer(l, ps, 0.019f, wet * 1.3f, 41u, true, none);

    float2 from = p - (splash_uv - 0.5f) * float2(aspect, 1.0f);
    float fall = 0.3f + 0.7f * exp(-dot(from, from) * 3.0f);
    if (splash > 0.0f) {
        // Drops are pulled out along the direction they arrived from.
        float2 dir = from / max(length(from), 1e-3f);
        uint s = seed * 97u + 51u;
        rest_layer(l, ps, 0.13f, splash * fall, s, false, dir);
        rest_layer(l, ps, 0.06f, splash * fall, s + 7u, false, dir);
        rest_layer(l, ps, 0.026f, splash * fall, s + 13u, false, dir);
    }

    float2 off_uv = l.offset * size / float2(aspect, 1.0f);
    float w = l.light;
    if (dust > 0.0f) {
        w -= dust_opacity(ps, dust * fall) * (1.0f - l.mask);
    }
    out_lens[gid.xy] = float4(off_uv, l.mask, w);
}
