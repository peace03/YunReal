#pragma once

// Item 176 interior mapping: a window surface shows a furnished room behind the glass without any
// room geometry. The view ray is traced in the room's box (tangent frame of the glass, rooms laid
// out on the UV grid), hitting back wall, side walls, floor, ceiling, a furniture block and curtain
// panels just behind the glass. The room goes out as albedo (so the scene's sun / sky light it like
// a real interior seen through a window, and the glass keeps its specular reflection), plus a lamp
// as emissive.
//   interior0: x room depth (uv units, 0 = off), y window cell width (uv), z cell height (uv), w seed
//   interior1: xy UV of a window cell corner (grid origin), z lamp radiance (0 = unlit), w curtains 0-1
//   interior2: rgb lamp color, w interior albedo scale (darkness of the room)
#include "../common/proc_noise.slang"

struct InteriorSample {
    float3 albedo;
    float3 emissive;
    float roughness;
};

// Ray / axis-aligned box exit distance from inside the box.
float interior_exit(float3 o, float3 d, float3 bmin, float3 bmax) {
    float3 inv = 1.0f / d;
    float3 t0 = (bmin - o) * inv;
    float3 t1 = (bmax - o) * inv;
    float3 tfar = max(t0, t1);
    return min(min(tfar.x, tfar.y), tfar.z);
}

// Ray / box entry distance (-1 = miss).
float interior_enter(float3 o, float3 d, float3 bmin, float3 bmax) {
    float3 inv = 1.0f / d;
    float3 t0 = (bmin - o) * inv;
    float3 t1 = (bmax - o) * inv;
    float3 tn = min(t0, t1);
    float3 tf = max(t0, t1);
    float a = max(max(tn.x, tn.y), tn.z);
    float b = min(min(tf.x, tf.y), tf.z);
    return (a <= b && a > 0.0f) ? a : -1.0f;
}

float3 interior_palette(uint h, float3 a, float3 b) {
    return lerp(a, b, float(h & 255u) / 255.0f);
}

InteriorSample sample_interior(float2 uv0, float3 world_pos, float3 V, float3 N, float4 T4, float4 p0, float4 p1,
                               float4 p2) {
    float3 T = T4.xyz;
    InteriorSample r;
    // One UV cell = one window opening; the room behind it is wider and taller than the opening
    // (kRoomScale) with the window centred on its front wall, so the walls are only glimpsed at an angle.
    float2 cell_size = max(p0.yz, float2(1e-3f, 1e-3f));
    float2 rp = (uv0 - p1.xy) / cell_size;
    float2 cell = floor(rp);
    float2 f = rp - cell;
    uint seed = uint(max(p0.w, 0.0f)) * 7919u;
    uint h = pn_hash(uint3(int3(int2(cell), 3)), seed);

    // Frame of the glass: the interpolated mesh tangent (smooth) gives the axes; the screen derivatives
    // (cotangent frame) only pick their signs, so the room follows +u / +v whatever the mesh's tangent
    // and bitangent-sign convention. Derivative vectors used directly jitter per 2x2 quad (wavy seams).
    float3 dp1 = ddx(world_pos);
    float3 dp2 = ddy(world_pos);
    float2 duv1 = ddx(uv0);
    float2 duv2 = ddy(uv0);
    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 Tu = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 Bv = dp2perp * duv1.y + dp1perp * duv2.y;
    // The cross products carry the screen's handedness (Vulkan y runs down): fix the overall sign so
    // the frame rebuilds the actual pixel steps dp1 / dp2.
    if (dot(Tu * duv1.x + Bv * duv1.y, dp1) + dot(Tu * duv2.x + Bv * duv2.y, dp2) < 0.0f) {
        Tu = -Tu;
        Bv = -Bv;
    }
    T = T - N * dot(N, T);
    T = dot(T, T) > 1e-8f ? normalize(T) : normalize(Tu - N * dot(N, Tu) + float3(1e-6f, 0.0f, 0.0f));
    float3 B = cross(N, T);
    T *= dot(T, Tu) < 0.0f ? -1.0f : 1.0f;
    B *= dot(B, Bv) < 0.0f ? -1.0f : 1.0f;
    // UV v may run down the wall: make +y point up so floors stay down.
    float flip_y = dot(B, float3(0.0f, 1.0f, 0.0f)) < 0.0f ? -1.0f : 1.0f;
    float3 rd = -V;
    float3 d = float3(dot(rd, T), dot(rd, B) * flip_y, -dot(rd, N)); // room y = world-up side of B
    d.z = max(d.z, 1e-3f);
    float2 wf = float2(f.x, flip_y > 0.0f ? f.y : 1.0f - f.y); // 0..1 across the opening, y up

    const float kRoomScale = 2.6f;
    float3 bmax = float3(cell_size * kRoomScale, max(p0.x, 0.05f));
    float2 win_min = float2(0.5f * (bmax.x - cell_size.x), 0.42f * (bmax.y - cell_size.y));
    float3 o = float3(win_min + wf * cell_size, 0.0f);
    float t = interior_exit(o, d, float3(0.0f, 0.0f, 0.0f), bmax);
    float3 hit = o + d * t;
    float3 hn = hit / bmax; // 0..1 in the room

    // Room colours per cell: wall, floor (wood), ceiling, furniture.
    float3 wall = interior_palette(h, float3(0.36f, 0.23f, 0.14f), float3(0.5f, 0.4f, 0.3f));
    float3 floor_c = interior_palette(h >> 8u, float3(0.2f, 0.12f, 0.06f), float3(0.32f, 0.2f, 0.11f));
    float3 ceil_c = wall * 1.1f;
    float3 furn = interior_palette(h >> 16u, float3(0.1f, 0.07f, 0.05f), float3(0.28f, 0.2f, 0.14f));

    float3 col;
    float e = 1e-3f;
    if (hn.y <= e) {
        // Floor planks along the depth axis, a rug in the middle of the room.
        float plank = pn_hash01(int3(int(hit.x * 7.0f), 0, int(h & 15u)), seed + 1u);
        col = floor_c * lerp(0.78f, 1.15f, plank) * (0.85f + 0.15f * frac(hit.z * 1.3f + plank));
        float2 rug = abs(hn.xz - float2(0.5f, 0.45f));
        if (rug.x < 0.22f && rug.y < 0.2f) {
            col = interior_palette(h >> 20u, float3(0.35f, 0.12f, 0.08f), float3(0.25f, 0.28f, 0.32f)) *
                  (0.85f + 0.15f * step(0.5f, frac((rug.x + rug.y) * 18.0f)));
        }
    } else if (hn.y >= 1.0f - e) {
        col = ceil_c * (0.8f + 0.2f * step(0.5f, frac(hit.x * 2.5f))); // ceiling boards
    } else if (hn.z >= 1.0f - e) {
        // Back wall: a picture frame and a shelf on some rooms.
        col = wall;
        float px = 0.3f + 0.4f * pn_hash01(int3(int(h), 1, 0), seed);
        float2 pic = abs(hn.xy - float2(px, 0.62f));
        if (pic.x < 0.09f && pic.y < 0.08f) {
            col = (pic.x > 0.075f || pic.y > 0.065f) ? float3(0.12f, 0.08f, 0.05f)
                                                    : interior_palette(h >> 4u, float3(0.2f, 0.28f, 0.22f),
                                                                       float3(0.5f, 0.38f, 0.25f));
        }
        if (abs(hn.y - 0.5f) < 0.012f && abs(hn.x - (1.0f - px)) < 0.16f) {
            col = furn * 1.4f; // shelf
        }
    } else {
        col = wall * 0.85f; // side walls a touch darker
    }
    if (hn.y > e && hn.y < 1.0f - e) {
        col *= lerp(0.62f, 1.0f, smoothstep(0.0f, 0.12f, abs(frac(hit.y * 4.2f) - 0.5f))); // log / board seams
    }

    // Furniture: a block standing against the back wall (cabinet / bed) and a low table.
    float fx = 0.1f + 0.45f * pn_hash01(int3(int(h), 2, 0), seed);
    float3 fmin = float3(fx * bmax.x, 0.0f, bmax.z * 0.62f);
    float3 fmax = float3((fx + 0.35f) * bmax.x, bmax.y * (0.22f + 0.2f * pn_hash01(int3(int(h), 3, 0), seed)),
                         bmax.z * 0.995f);
    float tf = interior_enter(o, d, fmin, fmax);
    if (tf > 0.0f && tf < t) {
        t = tf;
        hit = o + d * tf;
        hn = hit / bmax;
        col = furn * (abs(hit.y - fmax.y) < 1e-3f ? 1.3f : 1.0f);
    }
    float3 tmin = float3(bmax.x * 0.38f, 0.0f, bmax.z * 0.3f);
    float3 tmax = float3(bmax.x * 0.62f, bmax.y * 0.18f, bmax.z * 0.48f);
    float tt = interior_enter(o, d, tmin, tmax);
    if (tt > 0.0f && tt < t) {
        hit = o + d * tt;
        hn = hit / bmax;
        col = furn * (abs(hit.y - tmax.y) < 1e-3f ? 1.5f : 0.8f);
    }

    // Light falls off into the room and toward the corners (window light, soft occlusion).
    float2 corner = min(hn.xy, 1.0f - hn.xy);
    float ao = saturate(min(corner.x, corner.y) * 5.0f + 0.4f);
    float fall = lerp(1.0f, 0.6f, saturate(hn.z));
    float3 albedo = col * ao * fall;

    // Lamp: a warm pool from the ceiling centre, per-room brightness (0 = unlit, the daytime look).
    float3 lamp_pos = float3(bmax.x * 0.5f, bmax.y * 0.95f, bmax.z * 0.5f);
    float lamp_d = length((hit - lamp_pos) / bmax);
    float lamp = p1.z * lerp(0.6f, 1.0f, pn_hash01(int3(int(h), 4, 0), seed)) / (1.0f + 4.0f * lamp_d * lamp_d);
    float3 emissive = col * p2.rgb * lamp;

    // Curtains: two cloth panels just behind the glass, gathered toward the sides of the opening.
    float curtain = saturate(p1.w);
    if (curtain > 0.0f) {
        float zc = min(0.08f * bmax.z, 0.1f);
        float3 pc = o + d * (zc / d.z);
        float u = (pc.x - win_min.x) / cell_size.x;
        float side = min(u, 1.0f - u);
        float cover = curtain * lerp(0.22f, 0.34f, pn_hash01(int3(int(h), 5, 0), seed));
        float v = (pc.y - win_min.y) / cell_size.y;
        if (side < cover && v > -0.2f && v < 1.3f) {
            float fold = 0.65f + 0.35f * sin(u * 60.0f + float(h & 7u)) * sin(u * 23.0f + 1.0f);
            float3 cloth = interior_palette(h >> 12u, float3(0.72f, 0.66f, 0.55f), float3(0.62f, 0.4f, 0.3f));
            // Right behind the glass the cloth takes the full window light: not scaled by p2.w below.
            albedo = cloth * fold * lerp(1.0f, 0.75f, saturate(side / max(cover, 1e-3f))) / max(p2.w, 0.05f);
            emissive = cloth * p2.rgb * p1.z * 0.15f * fold; // lamp light through the cloth
        }
    }

    r.albedo = saturate(albedo * max(p2.w, 0.0f));
    r.emissive = emissive;
    r.roughness = 0.04f;
    return r;
}
