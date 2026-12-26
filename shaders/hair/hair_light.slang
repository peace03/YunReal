// Phase J-1 strand hair, compute part. cs_light: fibres between every hair voxel and each light, marched
// through the density volume. cs_opacity (Phase J-3b): the same as four opacity layers in a map per light (deep
// opacity maps, Yuksel and Keyser 2008), one march per texel. HAIR_FAST: cs_shade reads those layers and the dual
// scattering table, and leaves out points no pixel can show. cs_shade: radiance of every control point; the draw interpolates it.
#include "hair_common.slang"

[[vk::binding(1, 0)]] ByteAddressBuffer g_points;
[[vk::binding(2, 0)]] ByteAddressBuffer g_strands;      // rgba8: sqrt(colour), width / 2
[[vk::binding(3, 0)]] StructuredBuffer<float> g_density;
[[vk::binding(4, 0)]] StructuredBuffer<uint> g_visibility; // rgba8: bent direction, ambient visibility
[[vk::binding(5, 0)]] RWStructuredBuffer<uint> g_light_rw; // rgba8: exp(-kTauScale * fibres) per light
[[vk::binding(6, 0)]] StructuredBuffer<uint> g_light;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> g_shade_rw;
[[vk::binding(9, 0)]] TextureCube<float4> g_irradiance;
[[vk::binding(10, 0)]] TextureCube<float4> g_prefilter;
[[vk::binding(11, 0)]] Texture2DArray<float> g_csm;
[[vk::binding(12, 0)]] SamplerState g_linear_clamp;
[[vk::binding(13, 0)]] SamplerComparisonState g_shadow_cmp;

#ifdef HAIR_FAST
[[vk::binding(8, 0)]] StructuredBuffer<uint2> g_opacity;    // first hair on the ray (m), exp(-kTauScale * fibres) at the layers
[[vk::binding(14, 0)]] Texture2D<float4> g_scatter;         // hair_scatter_lut
#endif
[[vk::binding(15, 0)]] RWStructuredBuffer<uint2> g_opacity_rw;

static const float kTauScale = 0.2f;
static const uint kOpacitySize = 128u;
static const float kLayer[4] = {0.008f, 0.025f, 0.07f, 0.18f}; // metres behind the first hair

uint voxel(int3 c) { return uint(c.x) + vol_size.x * (uint(c.y) + vol_size.y * uint(c.z)); }
bool inside(int3 c) { return all(c >= 0) && all(c < int3(vol_size.xyz)); }

float4 unpack4(uint v) { return float4(v & 255u, (v >> 8u) & 255u, (v >> 16u) & 255u, v >> 24u) / 255.0f; }
uint pack4(float4 v) {
    uint4 q = uint4(saturate(v) * 255.0f + 0.5f);
    return q.x | (q.y << 8u) | (q.z << 16u) | (q.w << 24u);
}

// Ray of light `l` through map position q (-1 .. 1): p(s) = from + s * dir, s = 0 where the groom's sphere begins.
void opacity_ray(uint l, float2 q, out float3 from, out float3 dir) {
    float3 centre = vol_origin.xyz + 0.5f * float3(vol_size.xyz) * vol_origin.w;
    float3 at = centre + (q.x * opacity_x[l].xyz + q.y * opacity_y[l].xyz) / opacity_x[l].w;
    if (light_pos[l].w > 0.5f) {
        dir = normalize(at - light_pos[l].xyz);
        from = light_pos[l].xyz + dir * max(distance(centre, light_pos[l].xyz) - fast.z, 0.0f);
    } else {
        dir = -light_pos[l].xyz;
        from = at - dir * fast.z;
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_opacity(uint3 id : SV_DispatchThreadID) {
    if (id.z >= min(vol_size.w, kMaxHairLights)) return;
    float3 from, dir;
    opacity_ray(id.z, (float2(id.xy) + 0.5f) / float(kOpacitySize) * 2.0f - 1.0f, from, dir);
    // The part of the ray inside the volume.
    float3 inv = 1.0f / (abs(dir) < 1e-6f ? float3(1e-6f, 1e-6f, 1e-6f) : dir);
    float3 a = (vol_origin.xyz - from) * inv, b = (vol_origin.xyz + float3(vol_size.xyz) * vol_origin.w - from) * inv;
    float s = max(0.0f, max(min(a.x, b.x), max(min(a.y, b.y), min(a.z, b.z))));
    float end = min(max(a.x, b.x), min(max(a.y, b.y), max(a.z, b.z)));
    float cell = vol_origin.w, start = 1e6f, tau = 0.0f, body = 0.0f;
    float4 seen = 1.0f;
    s += 0.5f * cell;
    [loop] for (int k = 0; k < 256 && s < end; ++k, s += cell) {
        int3 c = int3(floor((from + s * dir - vol_origin.xyz) / cell));
        float d = inside(c) ? g_density[voxel(c)] : 0.0f;
        if (d > 5.0e4f) { // the body, once well inside: roots lie in its outer cells
            body += cell;
            d = body > 0.015f ? 4.0e3f : 0.0f;
        }
        if (d <= 0.0f) continue;
        if (start > 1e5f) start = s - 0.5f * cell;
        tau += min(d, 4.0e3f) * cell;
        float v = exp(-kTauScale * tau);
        seen = float4(s < start + kLayer[0] ? v : seen.x, s < start + kLayer[1] ? v : seen.y, s < start + kLayer[2] ? v : seen.z,
                      s < start + kLayer[3] ? v : seen.w);
        if (tau > 30.0f || s > start + kLayer[3]) break;
    }
    g_opacity_rw[(id.z * kOpacitySize + id.y) * kOpacitySize + id.x] = uint2(asuint(start), pack4(seen));
}

#ifdef HAIR_FAST
float opacity_seen(uint l, float3 p) {
    float3 centre = vol_origin.xyz + 0.5f * float3(vol_size.xyz) * vol_origin.w;
    float3 r = p - centre;
    float s;
    if (light_pos[l].w > 0.5f) {
        float3 to = p - light_pos[l].xyz;
        float3 axis = centre - light_pos[l].xyz;
        float dist = length(axis);
        s = length(to) - max(dist - fast.z, 0.0f);
        r = light_pos[l].xyz + to * (dist * dist / max(dot(to, axis), 0.05f * dist * dist)) - centre;
    } else {
        s = dot(r, -light_pos[l].xyz) + fast.z;
    }
    float2 q = (float2(dot(r, opacity_x[l].xyz), dot(r, opacity_y[l].xyz)) * opacity_x[l].w * 0.5f + 0.5f) * float(kOpacitySize) - 0.5f;
    q = clamp(q, 0.0f, float(kOpacitySize) - 1.001f);
    uint2 c = uint2(q);
    float2 f = q - float2(c);
    float sum = 0.0f;
    [unroll] for (uint k = 0; k < 4u; ++k) {
        uint2 o = uint2(k & 1u, k >> 1u);
        uint2 t = g_opacity[(l * kOpacitySize + c.y + o.y) * kOpacitySize + c.x + o.x];
        float x = s - asfloat(t.x);
        float4 v = unpack4(t.y);
        float seen = x < kLayer[0] ? lerp(1.0f, v.x, saturate(x / kLayer[0]))
                   : x < kLayer[1] ? lerp(v.x, v.y, (x - kLayer[0]) / (kLayer[1] - kLayer[0]))
                   : x < kLayer[2] ? lerp(v.y, v.z, (x - kLayer[1]) / (kLayer[2] - kLayer[1]))
                                   : lerp(v.z, v.w, saturate((x - kLayer[2]) / (kLayer[3] - kLayer[2])));
        sum += seen * (o.x != 0u ? f.x : 1.0f - f.x) * (o.y != 0u ? f.y : 1.0f - f.y);
    }
    return sum;
}
#endif

[shader("compute")]
[numthreads(4, 4, 4)]
void cs_light(uint3 id : SV_DispatchThreadID) {
    int3 c = int3(id);
    if (!inside(c)) return;
    // Voxels without hair and without a hair neighbour are never sampled.
    bool any_hair = false;
    [loop] for (int k = 0; k < 27 && !any_hair; ++k) {
        int3 q = c + int3(k % 3 - 1, (k / 3) % 3 - 1, k / 9 - 1);
        any_hair = inside(q) && g_density[voxel(q)] > 0.0f && g_density[voxel(q)] < 5.0e4f;
    }
    if (!any_hair) return;
    float3 p = float3(c) + 0.5f;
    float4 seen = float4(1.0f, 1.0f, 1.0f, 1.0f);
    for (uint l = 0; l < min(vol_size.w, kMaxHairLights); ++l) {
        float3 to = light_pos[l].w > 0.5f ? light_pos[l].xyz - (vol_origin.xyz + p * vol_origin.w) : light_pos[l].xyz;
        float3 d = normalize(to);
        float tau = 0.5f * min(g_density[voxel(c)], 1.0e3f) * vol_origin.w;
        float3 q = p;
        float step = 1.0f;
        [loop] for (int s = 0; s < 34; ++s) {
            q += d * step;
            int3 v = int3(floor(q));
            if (!inside(v) || tau > 30.0f) break;
            // Trilinear density: a nearest lookup shows the voxels as bands in the shadow.
            float3 g = q - 0.5f;
            int3 b = int3(floor(g));
            float3 f = g - float3(b);
            float sum = 0.0f;
            [unroll] for (int k = 0; k < 8; ++k) {
                int3 o = int3(k & 1, (k >> 1) & 1, k >> 2);
                float3 w = lerp(1.0f - f, f, float3(o));
                int3 at = b + o;
                if (inside(at)) sum += w.x * w.y * w.z * min(g_density[voxel(at)], 4.0e3f);
            }
            tau += sum * step * vol_origin.w;
            if (s > 10) step = 2.0f;
        }
        seen[l] = exp(-kTauScale * tau);
    }
    g_light_rw[voxel(c)] = pack4(seen);
}

// Sun visibility of the scene around the head. The hair's own shadow is in the volume, so the lookup starts
// `skip` metres towards the sun, outside the hair and its shadow caster.
float scene_shadow(float3 world, float skip) {
    uint count = uint(csm_params.x);
    if (count == 0u) return 1.0f;
    float depth = dot(world - cam_world.xyz, cam_forward.xyz);
    uint c = count - 1u;
    [unroll] for (uint i = 0; i < 3u; ++i) {
        if (i + 1u < count && depth <= csm_splits[i]) c = min(c, i);
    }
    float4 sc = mul(light_view_proj[c], float4(world + sun_world.xyz * skip, 1.0f));
    float3 ndc = sc.xyz / max(abs(sc.w), 1e-6f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    if (any(uv <= 0.001f) || any(uv >= 0.999f) || ndc.z <= 0.0f || ndc.z >= 1.0f) return 1.0f;
    float lit = 0.0f;
    [unroll] for (uint k = 0; k < 4u; ++k) {
        float2 o = csm_params.y * float2(k & 1u ? 0.75f : -0.75f, k & 2u ? 0.75f : -0.75f);
        lit += g_csm.SampleCmpLevelZero(g_shadow_cmp, float3(uv + o, float(c)), ndc.z);
    }
    return lit * 0.25f;
}

[shader("compute")]
[numthreads(256, 1, 1)]
void cs_shade(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    uint job = (group.y * 4096u + group.x) * 256u + index; // dispatch is folded: at most 65535 groups an axis
    uint lit_count = lit_points();
    uint strand = job / lit_count;
    if (strand >= draw.y) return;
    uint local = min((job % lit_count) * 2u * draw.z, draw.x - 1u);
    uint base = strand * draw.x;
    float3 p = unpack_point(g_points.Load2((base + local) * 8u)).p;
    float3 a = unpack_point(g_points.Load2((base + (local > 0u ? local - 1u : 0u)) * 8u)).p;
    float3 b = unpack_point(g_points.Load2((base + min(local + 1u, draw.x - 1u)) * 8u)).p;
    float3 T = normalize(b - a + float3(0.0f, -1e-7f, 0.0f));
    float3 V = normalize(to_camera(p));
    float t = float(local) / float(draw.x - 1u);
#ifdef HAIR_FAST
    // Outside the view by more than any drawn segment reaches back in.
    float4 clip = mul(view_proj, mul(head, float4(p, 1.0f)));
    if (clip.w < 0.02f || any(abs(clip.xy) > clip.w * 1.2f)) {
        g_shade_rw[job] = 0u;
        return;
    }
#endif

    float3 colour = unpack4(g_strands.Load(strand * 4u)).rgb;
    colour = pow(max(colour * colour, 1e-4f), 1.0f - look.z * t); // worn, lighter tips
    float rough = look.x;
    // Chiang et al. 2016, eq. 9 with beta_n = 0.3: thick-layer colour -> absorption.
    float3 root_sigma = log(colour) / 5.888f;
    float3 sigma = root_sigma * root_sigma; // per fibre radius

    // Trilinear light and ambient, ignoring voxels no hair reaches.
    float3 g = (p - vol_origin.xyz) / vol_origin.w - 0.5f;
    int3 v0 = int3(floor(g));
    float3 f = g - float3(v0);
    float4 seen = 0.0f;
    float4 amb = 0.0f;
    float total = 0.0f;
    [unroll] for (int k = 0; k < 8; ++k) {
        int3 o = int3(k & 1, (k >> 1) & 1, k >> 2);
        int3 at = v0 + o;
        if (!inside(at) || g_density[voxel(at)] > 5.0e4f) continue;
        float3 w3 = lerp(1.0f - f, f, float3(o));
        float w = w3.x * w3.y * w3.z + 1e-5f;
#ifdef HAIR_FAST
        if (fast.x < 0.5f)
#endif
        seen += w * unpack4(g_light[voxel(at)]);
        amb += w * unpack4(g_visibility[voxel(at)]);
        total += w;
    }
    seen = total > 0.0f ? seen / total : 0.0f;
    amb = total > 0.0f ? amb / total : float4(0.5f, 1.0f, 0.5f, 0.2f);

    float3 world = mul(head, float4(p, 1.0f)).xyz;
    float3 lit = 0.0f;
    float sin_v = dot(T, V);
    for (uint l = 0; l < min(vol_size.w, kMaxHairLights); ++l) {
        float3 L = light_pos[l].xyz;
        float3 e = light_color[l].rgb;
        if (light_pos[l].w > 0.5f) {
            float3 to = L - p;
            float d2 = dot(to, to);
            float ratio = sqrt(d2) / max(light_color[l].w, 0.05f);
            float window = saturate(1.0f - ratio * ratio * ratio * ratio);
            e *= window * window / (d2 + 1.0f); // as deferred_lighting
            L = to / sqrt(max(d2, 1e-8f));
        } else if (sun_world.w > 0.5f && l == 0u) {
            e *= scene_shadow(world, 0.22f);
        }
        if (max(e.x, max(e.y, e.z)) <= 0.0f) continue;
#ifdef HAIR_FAST
        float s = max(fast.x > 0.5f ? opacity_seen(l, p) : seen[l], 0.004f);
#else
        float s = max(seen[l], 0.004f);
#endif
        float sin_l = dot(T, L);
        float3 single = 0.0f;
#ifdef HAIR_FAST
        if (fast.y < 0.5f)
#endif
        single = fibre_scatter(T, V, L, sigma, rough, look.y) * pow(s, 3.5f);
        float3 many = colour * (sqrt(saturate(1.0f - sin_l * sin_l)) / kPi) * pow(s, 1.4f);
#ifdef HAIR_FAST
        if (fast.y > 0.5f) {
            // Each fibre on the way keeps a share per channel and turns the light a little: colour deepens and the
            // highlight widens with depth. Hair is clumped: a ray meets fewer fibres than the mean density says.
            float n = -log(s) / kTauScale * 0.4f;
            float3 row = sqrt(colour);
            float2 tr = g_scatter.SampleLevel(g_linear_clamp, float2(abs(sin_l), row.x), 0.0f).rg;
            float2 tg = g_scatter.SampleLevel(g_linear_clamp, float2(abs(sin_l), row.y), 0.0f).rg;
            float2 tb = g_scatter.SampleLevel(g_linear_clamp, float2(abs(sin_l), row.z), 0.0f).rg;
            many = colour * exp(-4.0f * n * float3(tr.x, tg.x, tb.x)) * (2.0f / kPi) * float3(tr.y, tg.y, tb.y);
            single = fibre_scatter(T, V, L, sigma, min(sqrt(rough * rough + 0.02f * n), 1.0f), look.y) * exp(-1.75f * n);
        }
#endif
        lit += e * (single + many);
    }
    // Environment: thick-layer reflection from the open side, plus the mirror direction of the R lobe.
    float open = amb.w;
    float3 bent = normalize(mul((float3x3)head, amb.xyz * 2.0f - 1.0f) + 1e-5f);
    float4 irr = g_irradiance.SampleLevel(g_linear_clamp, bent, 0.0f);
    float spec_scale = g_irradiance.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).a;
    float3 N = normalize(V - T * sin_v + 1e-5f);
    float3 R = normalize(mul((float3x3)head, 2.0f * dot(V, N) * N - V));
    float3 env = g_prefilter.SampleLevel(g_linear_clamp, R, 0.6f * csm_params.w).rgb * spec_scale;
    lit += csm_params.z * (irr.rgb * colour * open + env * (0.045f * look.y) * open * open);
    g_shade_rw[job] = pack_rgb9e5(lit);
}
