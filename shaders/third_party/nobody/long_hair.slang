// Written for YunReal (TRELLIS.2 person, option 1): hair longer than one arc. The strands of Nobody are single circular arcs of about a
// centimetre; these follow guide curves through the head's space. They are rows of the same strand table with radius 0, so
// transform_strands (hair.slang) skips them; this pass then writes their points and slices, and the rest of hair.slang draws them.
// Shading: the lobes of hair.slang. Light lost on its way through the hair comes from depths baked per guide point in six directions,
// with the scattering split of "Dual Scattering Approximation" (Zinke et al. 2008) that shade_strand uses for short hair. Short hair has
// the scalp behind it; here the light that the hairs behind a strand send back is added (the idea of the paper's local backscattering, with a plain share instead of its series).
#include "hair.slang"

static const uint GUIDE_WORDS = 6u;
static const float SPREAD_MM = 8.0; // range of the offsets in the strand row
static const float BACK_WIDTH = 0.50; // variance along the strand of light after a turn back and some passes (design value)
// Design values: light sent back by the hairs behind, as a share of the albedo of a hair, and the room's light. The right amount for dark
// brown hair (about a twentieth of the skin) ends under the toe of the tone curve in this dark studio, and the hair would be a black shape.
static const float BACK_SHARE = 0.8;
static const float ROOM = 2.5;

struct LongHair {
    uint first;        // first long strand in `strands`
    uint count;
    uint guide_points; // points per guide, evenly spaced along it
    uint points;       // most points per strand
};
[[vk::binding(32, 0)]] ConstantBuffer<LongHair> long_hair;
// Per guide point: x,y half | z half | outward normal, octahedral | hairs crossed towards +x -x +y -y | +z -z, head open +z -z | head open +x -x +y -y
[[vk::binding(33, 0)]] StructuredBuffer<uint> hair_guides;

float3 guide_place(uint k) {
    return float3(unpack2x16float(hair_guides[GUIDE_WORDS * k]), unpack2x16float(hair_guides[GUIDE_WORDS * k + 1]).x);
}
float3 guide_normal(uint k) {
    const float2 p = unpack2x16snorm(hair_guides[GUIDE_WORDS * k + 2]);
    const float z = 1.0 - abs(p.x) - abs(p.y);
    const float2 q = z >= 0.0 ? p : (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0), float2(-1.0));
    return normalize(float3(q, z));
}
struct Around {
    float3 depth_positive, depth_negative; // hairs crossed
    float3 open_positive, open_negative;   // 0 where the head is in the way
};
Around guide_around(uint k) {
    const float4 a = unpack4x8unorm(hair_guides[GUIDE_WORDS * k + 3]), b = unpack4x8unorm(hair_guides[GUIDE_WORDS * k + 4]);
    const float4 c = unpack4x8unorm(hair_guides[GUIDE_WORDS * k + 5]);
    Around r;
    r.depth_positive = 64.0 * float3(a.x, a.z, b.x) * float3(a.x, a.z, b.x);
    r.depth_negative = 64.0 * float3(a.y, a.w, b.y) * float3(a.y, a.w, b.y);
    r.open_positive = float3(c.x, c.z, b.z);
    r.open_negative = float3(c.y, c.w, b.w);
    return r;
}
Around blend(Around a, Around b, float t) {
    Around r;
    r.depth_positive = lerp(a.depth_positive, b.depth_positive, t);
    r.depth_negative = lerp(a.depth_negative, b.depth_negative, t);
    r.open_positive = lerp(a.open_positive, b.open_positive, t);
    r.open_negative = lerp(a.open_negative, b.open_negative, t);
    return r;
}
/// Hairs on the way towards `w` (unit, head space) and how open the head leaves it. Hair is a layer: thin outwards, endless along it. The
/// harmonic mean keeps the thin way thin at a slant, as a slab does; the plain mean would bury the surface under the way along it.
float2 towards(Around a, float3 w) {
    const float3 s = w * w;
    return float2(1.0 / dot(s, 1.0 / max(select(w > 0.0, a.depth_positive, a.depth_negative), 0.02)), dot(s, select(w > 0.0, a.open_positive, a.open_negative)));
}
/// What n hairs let through: straight, and scattered onwards (`onward`: share of the light a hair passes forward).
float3 through(float n, float3 onward) {
    const float e = exp(-n);
    return e + (1.0 - e) * pow(onward, float3(n));
}

/// Light a strand sends to the eye. T and V in world space, `around` and R (columns: axes of the head) for the way of the light.
float3 shade_long(float3 P, float3 T, float3 V, float3 N, float3 absorb, Around around, float3x3 axes) {
    const float so = clamp(dot(T, V), -0.999, 0.999);
    const float co = sqrt(1.0 - so * so), to = asin(so);
    const float3 Vd = (V - so * T) / co, Y = cross(T, Vd);
    const Array<float3, 2> albedo = albumOku(to, absorb, 0.0);
    const float3 onward = min(albedo[1], float3(0.98));
    const float3 returned = BACK_SHARE * albedo[0] / PI;
    float3 light = float3(0.0);
    for (uint i = 0; i < hair_frame.lights; i++) {
        const StrandLight q = hair_frame.isiklar[i];
        const float3 d = q.m - P;
        const float r2 = dot(d, d);
        const float3 w = d / sqrt(r2);
        const float2 way = towards(around, mul(axes, w));
        const float3 E = q.E * (q.d2 / r2) * way.y;
        if (way.y < 0.01) {
            continue;
        }
        const float si = clamp(dot(T, w), -0.999, 0.999), ci = sqrt(1.0 - si * si);
        const float3 wd = (w - si * T) / ci;
        const float fi = atan2(dot(wd, Y), dot(wd, Vd));
        const float e = exp(-way.x);
        const float4 m1 = M3(si, ci, so, co, q.yay, 0.0), m2 = M3(si, ci, so, co, q.yay + (0.1 + way.x) * v0(), 0.0);
        const float3 f1 = float3(dot(m1, tabloOku(fi, to, absorb.x, 0.0)), dot(m1, tabloOku(fi, to, absorb.y, 0.0)), dot(m1, tabloOku(fi, to, absorb.z, 0.0)));
        const float3 f2 = float3(dot(m2, tabloOku(fi, to, absorb.x, 0.0)), dot(m2, tabloOku(fi, to, absorb.y, 0.0)), dot(m2, tabloOku(fi, to, absorb.z, 0.0)));
        const float3 deep = (1.0 - e) * pow(onward, float3(way.x));
        light += E * (e * f1 + deep * f2 + exp(-0.45 * way.x) * returned * Mp(si, ci, so, co, BACK_WIDTH));
    }
    // The room: one sixth of the sphere per direction.
    float3 room = float3(0.0);
    for (uint a = 0; a < 3; a++) {
        const float3 axis = axes[a];
        room += shE(axis) * around.open_positive[a] * through(around.depth_positive[a], onward);
        room += shE(-axis) * around.open_negative[a] * through(around.depth_negative[a], onward);
    }
    return light + ROOM * albedo[0] * room / (6.0 * PI);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void transform_long_strands(uint3 g : SV_DispatchThreadID) {
    if (g.x >= long_hair.count) {
        return;
    }
    const uint i = long_hair.first + g.x;
    const Strand q = strands[i];
    const uint m = (q.kind >> 8) & 255u, seed = (q.kind >> 16) ^ (q.rank >> 16);
    const float2 aside = 1e-3 * SPREAD_MM * unpack2x16snorm(q.barycentric); // across the lock, out of the head; metres at the root
    const float2 reach = unpack2x16float(q.angle);                          // share of the guide where the strand starts and ends
    const float2 wave = unpack2x16float(q.curve);                           // amplitude of its own waves in mm, radius in um
    const float2 look = unpack2x16float(q.area);                            // what is left of `aside` at the tip, brightness
    const float3 absorb = sigma(unpack2x16float(q.pigment));
    const Mat4x4 D = head_matrix();
    const float3x3 axes = float3x3(D[0].xyz, D[1].xyz, D[2].xyz);
    strand_state_rw[i] = uint4(asuint(-hair_frame.forward), 0u);

    const float3 centre = D[3].xyz;
    const float z0 = dot(centre - hair_frame.eye, hair_frame.forward);
    const float wide = 2e-6 * wave.y * hair_frame.focus_distance / max(z0, 0.05); // pixels
    // Far away fewer, wider strands: a hair of a third of a pixel looks the same as three hairs of a ninth.
    const float share = clamp(wide / 0.34, 0.2, 1.0);
    const float keep = thin_out(float(q.rank & 65535u) / 65535.0, share);
    if (keep <= 0.0) {
        return;
    }
    const float turns = 1.0 + 1.5 * rast(seed), phase = 6.2832 * rast(seed + 1u), lean = 6.2832 * rast(seed + 2u);
    const uint base = q.direction * long_hair.guide_points;
    const float last = float(long_hair.guide_points - 1u);
    float4 before = float4(0.0);
    for (uint j = 0; j < m; j++) {
        const float t = float(j) / float(m - 1u);
        const float f = lerp(reach.x, reach.y, t) * last;
        const uint k = min(uint(f), long_hair.guide_points - 2u);
        const float u = f - float(k);
        const float3 b = guide_place(base + k), c = guide_place(base + k + 1u);
        const float3 a = k > 0u ? guide_place(base + k - 1u) : 2.0 * b - c;
        const float3 d = k + 2u < long_hair.guide_points ? guide_place(base + k + 2u) : 2.0 * c - b;
        // Catmull-Rom through the guide's points
        const float3 p = 0.5 * (2.0 * b + u * (c - a + u * (2.0 * a - 5.0 * b + 4.0 * c - d + u * (3.0 * (b - c) + d - a))));
        float3 along = 0.5 * (c - a + u * (2.0 * (2.0 * a - 5.0 * b + 4.0 * c - d) + 3.0 * u * (3.0 * (b - c) + d - a)));
        const float step_mm = 1e3 * length(c - b);
        along = normalize(along);
        float3 out_ = lerp(guide_normal(base + k), guide_normal(base + k + 1u), u);
        out_ = normalize(out_ - dot(out_, along) * along + float3(1e-6, 0.0, 0.0));
        const float3 across = cross(out_, along);
        const float open = lerp(1.0, look.x, smoothstep(0.0, 0.85, t));
        const float lift = smoothstep(0.0, 14.0, t * last * step_mm * (reach.y - reach.x)); // the roots stay on the scalp
        const float w = 6.2832 * turns * t + phase;
        const float amplitude = 1e-3 * wave.x * t * (0.4 + 0.6 * t);
        const float2 off = aside * float2(1.0, lift) * open + amplitude * float2(cos(w) + cos(lean), sin(w) + sin(lean));
        const float bend = amplitude * 6.2832 * turns / max(1e-3 * step_mm * last * (reach.y - reach.x), 1e-3);
        const float3 here = p + off.x * across + off.y * out_;
        along = normalize(along + bend * (cos(w) * out_ - sin(w) * across));
        Around around = blend(guide_around(base + k), guide_around(base + k + 1u), u);
        // The depths belong to the guide; a strand nearer to the outside of the lock has less hair over it, one farther in more.
        const float3 more = exp(-clamp(off.y / 3.0e-3, -1.0, 1.5) * out_);
        around.depth_positive *= more;
        around.depth_negative /= more;

        const float3 P = centre + here.x * D[0].xyz + here.y * D[1].xyz + here.z * D[2].xyz;
        const float3 T = along.x * D[0].xyz + along.y * D[1].xyz + along.z * D[2].xyz;
        const float3 N = out_.x * D[0].xyz + out_.y * D[1].xyz + out_.z * D[2].xyz;
        const float3 V = normalize(hair_frame.eye - P);
        const float2 seen = towards(around, mul(axes, V));
        const float shown = smoothstep(10.0, 7.0, seen.x) * smoothstep(0.01, 0.06, seen.y); // nobody sees what ten hairs cover
        const float3 e = to_screen(P);
        const float tip = 1.0 - 0.75 * smoothstep(0.8, 1.0, t);
        const float4 now = float4(e, e.z > 0.02 ? min(1e-6 * wave.y * tip * keep * shown * hair_frame.focus_distance / e.z, 0.99 * KALIN) : 0.0);
        points_rw[q.first + j] = pack_point(now);
        if (shown > 0.0) {
            const float3 colour = look.y * shade_long(P, T, V, N, absorb, around, axes);
            point_colours_rw[q.first + j] = uint2(pack2x16float(colour.rg), pack2x16float(float2(colour.b, t)));
        } else {
            point_colours_rw[q.first + j] = uint2(0u);
        }
        if (j > 0u) {
            dilimYay(q.first - i + j - 1u, before, now, false, j == m - 1u, true);
        }
        before = now;
    }
}
