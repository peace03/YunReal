// Phase J-3b: folds of an expression, painted as height over the skin (no geometry, no UVs). The vertex mask says
// where a region folds, the ARKit weights how much; compression of the surface deepens the folds, stretch smooths
// the skin's own relief.
[[vk::binding(13, 0)]] StructuredBuffer<uint> g_tension; // per vertex: unorm16 compression, stretch (1 = 50 %)

struct Fold {
    float height; // m
    float open;   // cavity: 1 = flat
    float rough;  // added
    float relief; // scale of the skin's own bump
};

float groove(float d, float w) { return exp(-d * d / (w * w)); }

// How deep each region is cut at p, 0 .. 1.
float4 fold_pattern(float3 p) {
    float s = head.w / 0.25f;
    float mm = 1000.0f / s;
    float side = p.x > 0.0f ? 1.0f : -1.0f;
    uint k = p.x > 0.0f ? 0u : 1u;
    float eye_y = eye[k].w > 0.0f ? eye[k].y : nose.y + 0.035f * s;
    float x = p.x * mm, ax = abs(x), y = (p.y - eye_y) * mm;
    float4 g = 0.0f;
    // Forehead: long broken lines that sag over the brows.
    float fy = y - 27.0f + 2.6f * cos(ax * 0.085f) + 2.2f * (noise3(float3(x * 0.07f, y * 0.04f, 1.0f)) - 0.5f);
    float row = floor(fy / 8.0f + 0.5f);
    float cut = 0.45f + 0.75f * noise3(float3(x * 0.055f, row * 7.3f, 4.0f));
    g.x = groove(fy - row * 8.0f, 1.15f) * saturate(cut);
    // Glabella: two upright lines, a little closer at the top, and one across the root of the nose.
    float gx = ax - (6.5f - 0.10f * (y - 16.0f)) + 1.2f * (noise3(float3(side * 5.0f, y * 0.12f, 2.0f)) - 0.5f);
    g.y = max(groove(gx, 1.2f) * smoothstep(2.0f, 9.0f, y) * smoothstep(31.0f, 22.0f, y), 0.6f * groove(y - 3.0f + 0.02f * x * x, 1.0f) * smoothstep(9.0f, 4.0f, ax));
    // Eye corner: a fan of lines.
    float2 q = float2(ax - (abs(eye[k].x) + eye[k].w) * mm + 4.0f, y + 0.5f);
    float r = length(q), a = atan2(q.y, max(q.x, 1e-3f)) + 0.10f * (noise3(float3(q * 0.16f, 6.0f + side)) - 0.5f);
    float ray = floor(a / 0.30f + 0.5f);
    float reach = 17.0f + 9.0f * hash21(float2(ray + 9.0f, side + 3.0f));
    g.z = groove((a - ray * 0.30f) * r, 0.7f + 0.02f * r) * smoothstep(5.5f, 9.0f, r) * smoothstep(reach, reach - 9.0f, r);
    // Nasolabial: one fold from the nose wing past the mouth corner.
    float top = (nose.y - eye_y) * mm + 2.0f, end = (mouth.y - eye_y) * mm - 6.0f;
    float t = saturate((top - y) / max(top - end, 1.0f));
    float nx = lerp(17.5f, mouth.w * mm + 7.5f, pow(t, 0.75f)) + 1.4f * (noise3(float3(side * 3.0f, y * 0.1f, 8.0f)) - 0.5f);
    g.w = groove(ax - nx, 2.3f + 0.9f * t) * smoothstep(0.0f, 0.12f, t) * smoothstep(1.0f, 0.72f, t);
    return g;
}

Fold fold_at(float3 p, float4 weight, float2 tension) {
    Fold o;
    // Skin that is pushed together folds, skin that is pulled flat does not.
    float steer = lerp(1.0f, saturate(0.45f + 7.0f * tension.x) * saturate(1.0f - 2.0f * tension.y), fold.y);
    float4 w = saturate(weight) * fold.x * steer;
    o.relief = 1.0f + fold.y * (2.5f * tension.x - 1.5f * min(tension.y, 0.4f));
    o.height = 0.0f;
    o.open = 1.0f;
    o.rough = 0.0f;
    if (max(max(w.x, w.y), max(w.z, w.w)) < 1e-3f || head.w <= 0.0f) return o;
    float4 g = fold_pattern(p) * w;
    // Lines narrower than two pixels fade out before they alias.
    float px = max(length(ddx(p)), length(ddy(p))) * 1000.0f;
    g *= smoothstep(1.6f, 0.5f, px);
    const float4 kDepth = float4(0.00030f, 0.00042f, 0.00022f, 0.00065f);
    o.height = -dot(g, kDepth);
    float cavity = saturate(dot(g, float4(0.42f, 0.50f, 0.36f, 0.45f)));
    o.open = 1.0f - cavity;
    o.rough = 0.12f * cavity - 0.03f * saturate(tension.y * 4.0f) * fold.y;
    return o;
}
