// Phase G4-c spatial upscaler: Slang port of AMD FidelityFX Super Resolution 1.0
// (ffx_fsr1.h: FsrEasuF, FsrRcasF; 32-bit paths, texel loads instead of gathers, exact reciprocals).
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
// associated documentation files (the "Software"), to deal in the Software without restriction,
// including without limitation the rights to use, copy, modify, merge, publish, distribute,
// sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or
// substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
// NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT
// OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//
// Input and output are display-encoded LDR (after tone mapping), as FSR 1 expects.

[[vk::binding(0, 0)]]
cbuffer Fsr1Constants {
    uint2 src_size;
    uint2 dst_size;
    float sharpness; // RCAS: exp2(-stops), 1 = strongest
    float3 pad;
};

[[vk::binding(1, 0)]] Texture2D<float4> src;
[[vk::image_format("rgba8")]]
[[vk::binding(2, 0)]] RWTexture2D<float4> dst;

float3 tap(int2 p) {
    return src.Load(int3(clamp(p, int2(0, 0), int2(src_size) - 1), 0)).rgb;
}

float luma2(float3 c) { return c.b * 0.5f + (c.r * 0.5f + c.g); }

float rcp_safe(float v) { return 1.0f / max(v, 1.0f / 32768.0f); }

void easu_set(inout float2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {
    float dir_x = lD - lB;
    dir.x += dir_x * w;
    float len_x = saturate(abs(dir_x) * rcp_safe(max(abs(lD - lC), abs(lC - lB))));
    len += len_x * len_x * w;
    float dir_y = lE - lA;
    dir.y += dir_y * w;
    float len_y = saturate(abs(dir_y) * rcp_safe(max(abs(lE - lC), abs(lC - lA))));
    len += len_y * len_y * w;
}

void easu_tap(inout float3 acc, inout float wsum, float2 off, float2 dir, float2 len2, float lob, float clp, float3 c) {
    float2 v = float2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len2;
    float d2 = min(dot(v, v), clp);
    float wb = 0.4f * d2 - 1.0f;
    float wa = lob * d2 - 1.0f;
    wb *= wb;
    wa *= wa;
    wb = (25.0f / 16.0f) * wb - (25.0f / 16.0f - 1.0f);
    float w = wb * wa;
    acc += c * w;
    wsum += w;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_easu(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dst_size)) return;
    float2 ratio = float2(src_size) / float2(dst_size);
    float2 pp = float2(id.xy) * ratio + 0.5f * ratio - 0.5f;
    float2 fp = floor(pp);
    pp -= fp;
    int2 f0 = int2(fp);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    float3 b = tap(f0 + int2(0, -1));
    float3 c = tap(f0 + int2(1, -1));
    float3 e = tap(f0 + int2(-1, 0));
    float3 f = tap(f0);
    float3 g = tap(f0 + int2(1, 0));
    float3 h = tap(f0 + int2(2, 0));
    float3 i = tap(f0 + int2(-1, 1));
    float3 j = tap(f0 + int2(0, 1));
    float3 k = tap(f0 + int2(1, 1));
    float3 l = tap(f0 + int2(2, 1));
    float3 n = tap(f0 + int2(0, 2));
    float3 o = tap(f0 + int2(1, 2));
    float bL = luma2(b), cL = luma2(c), eL = luma2(e), fL = luma2(f), gL = luma2(g), hL = luma2(h);
    float iL = luma2(i), jL = luma2(j), kL = luma2(k), lL = luma2(l), nL = luma2(n), oL = luma2(o);

    float2 dir = float2(0.0f, 0.0f);
    float len = 0.0f;
    easu_set(dir, len, (1.0f - pp.x) * (1.0f - pp.y), bL, eL, fL, gL, jL);
    easu_set(dir, len, pp.x * (1.0f - pp.y), cL, fL, gL, hL, kL);
    easu_set(dir, len, (1.0f - pp.x) * pp.y, fL, iL, jL, kL, nL);
    easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);

    float dir_r = dot(dir, dir);
    bool zero = dir_r < 1.0f / 32768.0f;
    dir = zero ? float2(1.0f, 0.0f) : dir * rsqrt(max(dir_r, 1.0f / 32768.0f));
    len = len * 0.5f;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    float2 len2 = float2(1.0f + (stretch - 1.0f) * len, 1.0f - 0.5f * len);
    float lob = 0.5f + ((1.0f / 4.0f - 0.04f) - 0.5f) * len;
    float clp = 1.0f / lob;

    float3 min4 = min(min(f, g), min(j, k));
    float3 max4 = max(max(f, g), max(j, k));
    float3 acc = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    easu_tap(acc, wsum, float2(0.0f, -1.0f) - pp, dir, len2, lob, clp, b);
    easu_tap(acc, wsum, float2(1.0f, -1.0f) - pp, dir, len2, lob, clp, c);
    easu_tap(acc, wsum, float2(-1.0f, 1.0f) - pp, dir, len2, lob, clp, i);
    easu_tap(acc, wsum, float2(0.0f, 1.0f) - pp, dir, len2, lob, clp, j);
    easu_tap(acc, wsum, float2(0.0f, 0.0f) - pp, dir, len2, lob, clp, f);
    easu_tap(acc, wsum, float2(-1.0f, 0.0f) - pp, dir, len2, lob, clp, e);
    easu_tap(acc, wsum, float2(1.0f, 1.0f) - pp, dir, len2, lob, clp, k);
    easu_tap(acc, wsum, float2(2.0f, 1.0f) - pp, dir, len2, lob, clp, l);
    easu_tap(acc, wsum, float2(2.0f, 0.0f) - pp, dir, len2, lob, clp, h);
    easu_tap(acc, wsum, float2(1.0f, 0.0f) - pp, dir, len2, lob, clp, g);
    easu_tap(acc, wsum, float2(1.0f, 2.0f) - pp, dir, len2, lob, clp, o);
    easu_tap(acc, wsum, float2(0.0f, 2.0f) - pp, dir, len2, lob, clp, n);
    dst[id.xy] = float4(clamp(acc / wsum, min4, max4), 1.0f);
}

// src = the EASU result (src_size == dst_size here).
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_rcas(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dst_size)) return;
    int2 p = int2(id.xy);
    //    b
    //  d e f
    //    h
    float3 b = tap(p + int2(0, -1));
    float3 d = tap(p + int2(-1, 0));
    float3 e = tap(p);
    float3 f = tap(p + int2(1, 0));
    float3 h = tap(p + int2(0, 1));
    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));
    const float kEps = 1.0f / 32768.0f;
    float3 hit_min = min(mn4, e) / max(4.0f * mx4, kEps);
    float3 hit_max = (1.0f - max(mx4, e)) / min(4.0f * mn4 - 4.0f, -kEps);
    float3 lobe3 = max(-hit_min, hit_max);
    const float kLimit = 0.25f - 1.0f / 16.0f;
    float lobe = max(-kLimit, min(max(lobe3.r, max(lobe3.g, lobe3.b)), 0.0f)) * sharpness;
    float3 out_rgb = (lobe * (b + d + h + f) + e) / (4.0f * lobe + 1.0f);
    dst[id.xy] = float4(saturate(out_rgb), 1.0f);
}
