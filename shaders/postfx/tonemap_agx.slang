#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer TonemapConstants {
    uint width;
    uint height;
    float exposure_scale;
    float bloom_intensity;
    float sharpness;
    float vignette_intensity;
    float chromatic_aberration;
    float contrast;
    float saturation;
    uint auto_exposure_enabled;
    uint tonemap_look; // 0 = Default, 1 = Punchy
    float lut_intensity;
    float3 white_balance;
    uint lut_enabled;
    float2 sun_uv;
    float flare_intensity;
    uint flare_enabled;
    float film_grain;  // item 176: 0 = off
    uint grain_frame;
    uint debug_view;   // item 195: 0 off, 1 value check (L*), 2 saturation heat map, 3 value zones
    float lens_blur_px; // Phase H-b, YR_LENS_DROPLETS only
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_hdr;

[[vk::binding(2, 0)]]
Texture2D<float4> bloom_tex;

[[vk::binding(3, 0)]]
SamplerState linear_clamp;

[[vk::binding(4, 0)]]
[[vk::image_format("rgba8")]]
RWTexture2D<float4> out_ldr;

[[vk::binding(5, 0)]]
Texture2D<float> exposure_tex;

[[vk::binding(6, 0)]]
Texture2D<float> depth_tex;

// 1024x32 colour grading strip: 32 slices of 32x32 (x = blue slice * 32 + red, y = green).
[[vk::binding(7, 0)]]
Texture2D<float4> lut_tex;

#ifdef YR_LENS_DROPLETS
// Phase H-b lens map (lens_droplets.slang): xy UV offset, z water mask, w glint (> 0) / dust (< 0).
[[vk::binding(8, 0)]]
Texture2D<float4> lens_tex;
#endif

#ifdef YR_LENS_DROPLETS
// UVs past the border mirror back in (a drop at the edge shows the scene, not a smeared edge texel).
float2 mirror_uv(float2 uv) {
    return 1.0f - abs(1.0f - abs(uv));
}

float3 apply_lens(float3 hdr, float2 uv, float exposure) {
    float4 l = lens_tex.SampleLevel(linear_clamp, uv, 0.0f);
    float mask = saturate(l.z);
    float dust = saturate(-l.w);
    if (mask <= 0.002f && dust <= 0.002f) {
        return hdr;
    }
    float2 texel = 1.0f / float2(float(width), float(height));
    float2 at = uv + l.xy;
    float2 r = texel * lens_blur_px;
    static const float2 kTap[5] = { float2(0.0f, 0.0f), float2(0.9f, 0.4f), float2(-0.4f, 0.9f),
                                    float2(-0.9f, -0.4f), float2(0.4f, -0.9f) };
    float3 seen = 0.0f;
    for (uint i = 0u; i < 5u; ++i) {
        seen += min(sanitize_hdr(src_hdr.SampleLevel(linear_clamp, mirror_uv(at + kTap[i] * r), 0.0f).rgb), 1000.0f);
    }
    seen *= 0.2f;
    float lum = luminance_rec709(seen);
    hdr = lerp(hdr, seen + max(l.w, 0.0f) * (0.6f * seen + 0.8f * lum), mask);
    // Dust sits on the glass far out of focus: it veils the image with its own colour, lit partly by the
    // scene behind it and partly by a fixed ambient (visible against dark ground and bright sky alike).
    float3 veil = float3(0.62f, 0.5f, 0.36f) * (0.4f * lum + 0.2f / max(exposure, 1e-4f));
    return lerp(hdr, veil + 0.1f * seen, dust);
}
#endif

// Troy Sobotka AgX tonemapping (Rec.709 inset, log2 encoding, 6th-order contrast curve, outset).
float3 agx_default_contrast_approx(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return + 15.5f    * x4 * x2
           - 40.14f   * x4 * x
           + 31.96f   * x4
           - 6.868f   * x2 * x
           + 0.4298f  * x2
           + 0.1191f  * x
           - 0.00232f;
}

// Punchy highlight lift (ECR-10): relaxes AgX's shoulder on display-referred values. A C1 bump over
// [kPivot, 1] leaves shadows, mid grey and white untouched; kLift < (1 - kPivot) / 3.08 keeps the
// curve monotonic. Scaling by the luma ratio preserves the look's chroma.
float3 punchy_highlight_lift(float3 val) {
    const float kPivot = 0.5f;
    const float kLift = 0.13f;
    float luma = luminance_rec709(val);
    if (!(luma > kPivot)) {
        return val; // also covers NaN
    }
    float t = saturate((luma - kPivot) / (1.0f - kPivot));
    float lifted = luma + kLift * 16.0f * t * t * (1.0f - t) * (1.0f - t);
    return saturate(val * (lifted / luma));
}

float3 tonemap_agx_linear(float3 color) {
    static const float3x3 kAgxInset = float3x3(
        0.842479062253094f,  0.0784335999999992f, 0.0792237451477643f,
        0.0423282422610123f, 0.878468636469772f,  0.0791661274605434f,
        0.0423756549057051f, 0.0784336f,          0.879142973793104f
    );
    static const float3x3 kAgxOutset = float3x3(
         1.19687900512017f,   -0.0980208811401368f, -0.0990297440797205f,
        -0.0528968517574562f,  1.15190312990417f,   -0.0989611768448433f,
        -0.0529716355144438f, -0.0980434501171241f,  1.15107367264116f
    );

    const float kMinEv = -12.47393f;
    const float kMaxEv = 4.026069f;

    float3 val = mul(kAgxInset, max(color, 0.0f));
    val = clamp(log2(max(val, 1e-10f)), kMinEv, kMaxEv);
    val = (val - kMinEv) / (kMaxEv - kMinEv);
    // Punchy look: steeper log slope about mid grey lifts the upper range before the shoulder
    // compresses it, then a mild power and a saturation boost follow the curve.
    const bool punchy = tonemap_look == 1u;
    float eff_contrast = punchy ? contrast * 1.3f : contrast;
    float eff_saturation = punchy ? saturation * 1.4f : saturation;
    if (eff_contrast != 1.0f) {
        // Contrast pivots around 18% grey in the AgX log encoding.
        const float kMidGrey = (log2(0.18f) - kMinEv) / (kMaxEv - kMinEv);
        val = saturate((val - kMidGrey) * max(eff_contrast, 0.0f) + kMidGrey);
    }
    val = agx_default_contrast_approx(val);
    if (punchy) {
        val = pow(max(val, 1e-7f), float3(1.1f, 1.1f, 1.1f));
    }
    if (eff_saturation != 1.0f) {
        float luma = luminance_rec709(val);
        val = luma + max(eff_saturation, 0.0f) * (val - luma);
    }
    val = mul(kAgxOutset, val);
    val = saturate(val);
    if (punchy) {
        val = punchy_highlight_lift(val);
    }
    // AgX contrast curve output is display-referred (~2.2); guard against pow(0, y) UB in SPIR-V.
    float3 safe_val = max(val, float3(1e-7f, 1e-7f, 1e-7f));
    float3 linear_rgb = pow(safe_val, float3(2.2f, 2.2f, 2.2f));
    return float3(
        val.r <= 0.0f ? 0.0f : linear_rgb.r,
        val.g <= 0.0f ? 0.0f : linear_rgb.g,
        val.b <= 0.0f ? 0.0f : linear_rgb.b
    );
}

float linear_channel_to_srgb(float c) {
    float x = saturate(c);
    if (x <= 0.0031308f) {
        return x * 12.92f;
    }
    return 1.055f * pow(x, 1.0f / 2.4f) - 0.055f;
}

float3 linear_to_srgb(float3 rgb) {
    return float3(
        linear_channel_to_srgb(rgb.r),
        linear_channel_to_srgb(rgb.g),
        linear_channel_to_srgb(rgb.b)
    );
}

float3 load_hdr(int2 p) {
    int2 max_coord = int2(int(width) - 1, int(height) - 1);
    return sanitize_hdr(src_hdr.Load(int3(clamp(p, int2(0, 0), max_coord), 0)).rgb);
}

// Reversible max-channel tonemap keeps RCAS bounded on HDR input (sharpen in [0,1) space).
float3 rcas_compress(float3 c) {
    return c / (1.0f + max(c.r, max(c.g, c.b)));
}

float3 rcas_expand(float3 c) {
    return c / max(1.0f - max(c.r, max(c.g, c.b)), 1e-4f);
}

// AMD FidelityFX RCAS (Robust Contrast-Adaptive Sharpening), 5-tap cross, no denoise.
float3 rcas_sharpen(int2 p, float3 center) {
    float3 b = rcas_compress(load_hdr(p + int2(0, -1)));
    float3 d = rcas_compress(load_hdr(p + int2(-1, 0)));
    float3 e = rcas_compress(center);
    float3 f = rcas_compress(load_hdr(p + int2(1, 0)));
    float3 h = rcas_compress(load_hdr(p + int2(0, 1)));

    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));
    float3 hit_min = mn4 / max(4.0f * mx4, 1e-5f);
    float3 hit_max = (1.0f - mx4) / min(4.0f * mn4 - 4.0f, -1e-5f);
    float3 lobe_rgb = max(-hit_min, hit_max);
    const float kRcasLimit = 0.25f - (1.0f / 16.0f);
    float lobe = max(-kRcasLimit, min(max(lobe_rgb.r, max(lobe_rgb.g, lobe_rgb.b)), 0.0f)) * saturate(sharpness);
    float3 sharpened = (lobe * (b + d + f + h) + e) / (4.0f * lobe + 1.0f);
    return sanitize_hdr(rcas_expand(saturate(sharpened)));
}

// Trilinear 32^3 lookup: bilinear inside a slice (red/green) + manual lerp between blue slices.
float3 apply_lut(float3 c) {
    c = saturate(c);
    float b = c.b * 31.0f;
    float b0 = floor(b);
    float b1 = min(b0 + 1.0f, 31.0f);
    float u = c.r * 31.0f + 0.5f;
    float v = (c.g * 31.0f + 0.5f) / 32.0f;
    float3 s0 = lut_tex.SampleLevel(linear_clamp, float2((b0 * 32.0f + u) / 1024.0f, v), 0.0f).rgb;
    float3 s1 = lut_tex.SampleLevel(linear_clamp, float2((b1 * 32.0f + u) / 1024.0f, v), 0.0f).rgb;
    return lerp(s0, s1, b - b0);
}

// Fraction of a small disc around the sun that sees sky (depth at the far plane).
// ponytail: every pixel re-reads the same 16 depth taps; move to a 1x1 pre-pass if tonemap cost matters.
float sun_visibility() {
    float2 size = float2(float(width), float(height));
    float visible = 0.0f;
    const uint kTaps = 16u;
    for (uint i = 0u; i < kTaps; ++i) {
        float r = sqrt((float(i) + 0.5f) / float(kTaps)) * 0.015f;
        float theta = float(i) * 2.39996323f;
        float2 uv = sun_uv + float2(cos(theta) * r * size.y / size.x, sin(theta) * r);
        if (all(uv >= 0.0f) && all(uv <= 1.0f)) {
            int2 p = min(int2(uv * size), int2(int(width) - 1, int(height) - 1));
            visible += is_far_depth(depth_tex.Load(int3(p, 0))) ? 1.0f : 0.0f;
        }
    }
    return visible / float(kTaps);
}

// Sun lens flare: ghosts mirrored through the image centre plus a glow and halo ring.
float3 lens_flare(float2 uv, float visibility) {
    float aspect = float(width) / float(height);
    float2 axis = float2(0.5f, 0.5f) - sun_uv;
    const float kGhostT[4] = { 0.6f, 1.15f, 1.5f, 1.9f };
    const float kGhostR[4] = { 0.04f, 0.025f, 0.07f, 0.035f };
    const float3 kGhostTint[4] = { float3(0.6f, 0.8f, 1.0f), float3(1.0f, 0.7f, 0.4f),
                                   float3(0.5f, 1.0f, 0.6f), float3(0.9f, 0.5f, 1.0f) };
    float3 acc = 0.0f;
    for (uint k = 0u; k < 4u; ++k) {
        float d = length((uv - (sun_uv + axis * kGhostT[k])) * float2(aspect, 1.0f));
        acc += kGhostTint[k] * (1.0f - smoothstep(kGhostR[k] * 0.6f, kGhostR[k], d)) * 0.15f;
    }
    float ds = length((uv - sun_uv) * float2(aspect, 1.0f));
    acc += float3(1.0f, 0.85f, 0.6f) * (exp(-ds * 10.0f) * 0.6f + exp(-pow((ds - 0.3f) / 0.015f, 2.0f)) * 0.08f);
    return acc * visibility * max(flare_intensity, 0.0f);
}

// Item 176 film grain: per-frame white noise, slightly blurred by a 2-tap mix (silver grains are
// larger than a pixel), strongest in the mid-tones like film (none in clipped black / white), in
// display space so it stays subtle at every exposure. Luma grain plus a little chroma.
float grain_noise(uint2 p, uint frame, uint salt) {
    uint h = p.x * 1973u + p.y * 9277u + frame * 26699u + salt * 0x9e3779b9u;
    h = (h ^ 61u) ^ (h >> 16u);
    h *= 9u;
    h ^= h >> 4u;
    h *= 0x27d4eb2du;
    h ^= h >> 15u;
    return float(h) * (1.0f / 4294967296.0f) - 0.5f;
}

// Item 195 gaze-design debug views of the final (display-referred) image.
// Perceptual lightness L* (CIE 1976) of an sRGB colour, 0..1.
float srgb_channel_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}

float lightness_lstar(float3 srgb) {
    float3 lin = float3(srgb_channel_to_linear(srgb.r), srgb_channel_to_linear(srgb.g), srgb_channel_to_linear(srgb.b));
    float y = dot(lin, float3(0.2126f, 0.7152f, 0.0722f));
    float f = y > 0.008856f ? pow(y, 1.0f / 3.0f) : (7.787f * y + 16.0f / 116.0f);
    return saturate((116.0f * f - 16.0f) / 100.0f);
}

float3 heat_ramp(float t) {
    // black -> blue -> green -> yellow -> red
    t = saturate(t);
    float3 c0 = float3(0.0f, 0.0f, 0.0f);
    float3 c1 = float3(0.05f, 0.15f, 0.9f);
    float3 c2 = float3(0.1f, 0.85f, 0.2f);
    float3 c3 = float3(1.0f, 0.9f, 0.1f);
    float3 c4 = float3(1.0f, 0.1f, 0.05f);
    float s = t * 4.0f;
    if (s < 1.0f) return lerp(c0, c1, s);
    if (s < 2.0f) return lerp(c1, c2, s - 1.0f);
    if (s < 3.0f) return lerp(c2, c3, s - 2.0f);
    return lerp(c3, c4, s - 3.0f);
}

float3 gaze_debug_view(float3 srgb, uint mode) {
    float l = lightness_lstar(srgb);
    if (mode == 1u) {
        return float3(l, l, l);
    }
    if (mode == 2u) {
        float mx = max(srgb.r, max(srgb.g, srgb.b));
        float mn = min(srgb.r, min(srgb.g, srgb.b));
        float sat = mx > 1e-4f ? (mx - mn) / mx : 0.0f;
        // Unlit (near-black) pixels carry no visible colour: weight by brightness so noise in the
        // shadows does not read as saturated.
        return heat_ramp(sat * smoothstep(0.02f, 0.12f, mx));
    }
    // 5 value zones (notan-like grouping): 0-20-40-60-80-100 L*.
    float zone = floor(min(l, 0.9999f) * 5.0f) / 4.0f;
    return float3(zone, zone, zone);
}

float3 apply_film_grain(float3 srgb, uint2 p) {
    float g = grain_noise(p, grain_frame, 0u) * 0.7f + grain_noise(p >> 1u, grain_frame, 1u) * 0.3f;
    float3 chroma = float3(grain_noise(p, grain_frame, 2u), grain_noise(p, grain_frame, 3u),
                           grain_noise(p, grain_frame, 4u));
    float luma = dot(srgb, float3(0.2126f, 0.7152f, 0.0722f));
    float response = 4.0f * luma * (1.0f - luma) * 0.85f + 0.15f;
    float amp = 0.09f * film_grain * response;
    return srgb + amp * (g + 0.25f * chroma);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_tonemap_agx(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    int2 coord = int2(gid.xy);
    float3 hdr = load_hdr(coord);
    if (chromatic_aberration > 0.0f) {
        // Lateral CA: red magnified, blue minified radially from the optical centre.
        float2 radial = (uv - 0.5f) * chromatic_aberration;
        hdr.r = sanitize_hdr(src_hdr.SampleLevel(linear_clamp, uv + radial, 0.0f).rgb).r;
        hdr.b = sanitize_hdr(src_hdr.SampleLevel(linear_clamp, uv - radial, 0.0f).rgb).b;
    }
    if (sharpness > 0.0f) {
        hdr = rcas_sharpen(coord, hdr);
    }
    float3 bloom = sanitize_hdr(bloom_tex.SampleLevel(linear_clamp, uv, 0.0f).rgb);

    float exposure = max(exposure_scale, 0.0f);
    if (auto_exposure_enabled != 0u) {
        float adapted = exposure_tex.Load(int3(0, 0, 0));
        exposure *= (isnan(adapted) || isinf(adapted)) ? 1.0f : clamp(adapted, 0.0f, 65000.0f);
    }
#ifdef YR_LENS_DROPLETS
    hdr = apply_lens(hdr, uv, exposure);
#endif
    float2 centered = uv - 0.5f;
    float vignette = saturate(1.0f - max(vignette_intensity, 0.0f) * dot(centered, centered) * 2.0f);

    float3 exposed = max(hdr + bloom * max(bloom_intensity, 0.0f), 0.0f) * exposure * white_balance;
    if (flare_enabled != 0u) {
        float visibility = sun_visibility();
        if (visibility > 0.0f) {
            exposed += lens_flare(uv, visibility);
        }
    }
    exposed *= vignette;
    float3 mapped_linear = tonemap_agx_linear(exposed);
    float3 srgb = linear_to_srgb(mapped_linear);
    if (lut_enabled != 0u) {
        srgb = lerp(srgb, apply_lut(srgb), saturate(lut_intensity));
    }

    if (film_grain > 0.0f) {
        srgb = apply_film_grain(srgb, gid.xy);
    }

    if (debug_view != 0u) {
        srgb = gaze_debug_view(saturate(srgb), debug_view);
    }

    out_ldr[gid.xy] = float4(saturate(srgb), 1.0f);
}
