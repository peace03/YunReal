// Phase J-3 separable subsurface scattering (method of Jimenez et al. 2015, own code): fs_blur across, then
// fs_resolve down, which also multiplies the other half of the albedo, adds the specular and writes hdr_lit.
static const uint kTaps = 21;

[[vk::binding(0, 0)]]
cbuffer BlurConstants {
    float4 params;        // xy uv per millimetre at 1 m, z frame & 63, w 1 = orthographic
    float4 screen;
    float4 kernel[kTaps]; // rgb weight, w offset (mm)
};
[[vk::binding(2, 0)]] Texture2D<float4> g_light;
[[vk::binding(3, 0)]] Texture2D<float4> g_specular;
[[vk::binding(4, 0)]] Texture2D<float4> g_albedo;
[[vk::binding(5, 0)]] Texture2D<float4> g_emissive;
[[vk::binding(10, 0)]] SamplerState g_clamp;

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
FullscreenOutput vs_fullscreen(uint id : SV_VulkanVertexID) {
    FullscreenOutput o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.position = float4(o.uv.x * 2.0f - 1.0f, 1.0f - o.uv.y * 2.0f, 0.0f, 1.0f);
    return o;
}

float4 scatter(FullscreenOutput i) {
    float4 centre = g_light.Load(int3(int2(i.position.xy), 0));
    if (centre.a <= 0.0f) return centre; // nothing, or an eye: not blurred
    float2 step_uv = params.xy / (params.w > 0.5f ? 1.0f : centre.a);
    if (max(step_uv.x * screen.x, step_uv.y * screen.y) * 6.0f < 0.5f) return centre; // narrower than a pixel
    float noise = frac(52.9829189f * frac(dot(i.position.xy + 5.588238f * params.z, float2(0.06711056f, 0.00583715f))));
    float jitter = lerp(0.85f, 1.15f, noise); // TAA averages the gaps between the taps
    float3 sum = kernel[kTaps / 2].rgb * centre.rgb;
    [unroll] for (uint k = 0; k < kTaps; ++k) {
        if (k == kTaps / 2) continue;
        float mm = kernel[k].w * jitter;
        float4 s = g_light.SampleLevel(g_clamp, i.uv + step_uv * mm, 0.0f);
        // Another surface, an eye or the background: keep the centre's light instead.
        float gap = s.a <= 0.0f ? 1.0f : saturate((abs(s.a - centre.a) * 1000.0f - 0.5f * abs(mm)) / 4.0f);
        sum += kernel[k].rgb * lerp(s.rgb, centre.rgb, gap);
    }
    return float4(sum, centre.a);
}

// Phase J-3b, half size: pixel h holds the full-size texel 2h. The across pass blurs into it, the down pass leaves out
// the light that stays at its own texel; fs_resolve_half adds that part from the full-size light, so fine detail
// survives, and picks the half-size neighbours that lie on the same surface.
static const int kC = int(kTaps / 2);

float4 scatter_half(Texture2D<float4> source, float4 centre, float2 uv, float2 pixel) {
    if (centre.a <= 0.0f) return centre;
    float2 step_uv = params.xy / (params.w > 0.5f ? 1.0f : centre.a);
    if (max(step_uv.x * screen.x, step_uv.y * screen.y) * 6.0f < 0.5f) return centre;
    float noise = frac(52.9829189f * frac(dot(pixel + 5.588238f * params.z, float2(0.06711056f, 0.00583715f))));
    float jitter = lerp(0.85f, 1.15f, noise);
    float3 sum = kernel[kC].rgb * centre.rgb;
    [unroll] for (int k = 0; k < int(kTaps); ++k) {
        if (k == kC) continue;
        float mm = kernel[k].w * jitter;
        float4 s = source.SampleLevel(g_clamp, uv + step_uv * mm, 0.0f);
        float gap = s.a <= 0.0f ? 1.0f : saturate((abs(s.a - centre.a) * 1000.0f - 0.5f * abs(mm)) / 4.0f);
        sum += kernel[k].rgb * lerp(s.rgb, centre.rgb, gap);
    }
    return float4(sum, centre.a);
}

[shader("fragment")]
float4 fs_half_across(FullscreenOutput i) : SV_Target0 {
    int2 at = int2(i.position.xy) * 2;
    return scatter_half(g_light, g_light.Load(int3(at, 0)), (float2(at) + 0.5f) / screen.xy, i.position.xy);
}

[shader("fragment")]
float4 fs_half_down(FullscreenOutput i) : SV_Target0 { // g_light half size, g_specular the full-size light
    int2 at = int2(i.position.xy);
    float4 o = scatter_half(g_light, g_light.Load(int3(at, 0)), i.uv, i.position.xy);
    o.rgb -= kernel[kC].rgb * kernel[kC].rgb * g_specular.Load(int3(at * 2, 0)).rgb;
    return o;
}

[[vk::binding(6, 0)]] Texture2D<float4> g_half;

[shader("fragment")]
float4 fs_resolve_half(FullscreenOutput i) : SV_Target0 {
    int2 p = int2(i.position.xy);
    float4 albedo = g_albedo.Load(int3(p, 0));
    if (albedo.a < 0.5f) discard;
    float4 centre = g_light.Load(int3(p, 0));
    float3 light = centre.rgb;
    if (centre.a > 0.0f) {
        int2 h = p / 2;
        int2 odd = p & 1, last = int2(screen.zw) - 1;
        float4 sum = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 o = int2(k & 1, k >> 1);
            if (any(o > odd)) continue; // even pixels lie on a half-size one
            float4 s = g_half.Load(int3(min(h + o, last), 0));
            if (s.a > 0.0f) sum += float4(s.rgb, 1.0f) * exp(-abs(s.a - centre.a) * 400.0f);
        }
        float3 own = kernel[kC].rgb * kernel[kC].rgb;
        light = own * centre.rgb + (sum.a > 1e-3f ? sum.rgb / sum.a : (1.0f - own) * centre.rgb);
    }
    return float4(max(light * albedo.rgb + g_specular.Load(int3(p, 0)).rgb + g_emissive.Load(int3(p, 0)).rgb, 0.0f), 1.0f);
}

[shader("fragment")]
float4 fs_blur(FullscreenOutput i) : SV_Target0 { return scatter(i); }

[shader("fragment")]
float4 fs_resolve(FullscreenOutput i) : SV_Target0 {
    int3 at = int3(int2(i.position.xy), 0);
    float4 albedo = g_albedo.Load(at);
    if (albedo.a < 0.5f) discard;
    float3 lit = scatter(i).rgb * albedo.rgb + g_specular.Load(at).rgb + g_emissive.Load(at).rgb;
    return float4(max(lit, 0.0f), 1.0f);
}
