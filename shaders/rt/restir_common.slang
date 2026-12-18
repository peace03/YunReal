// ReSTIR DI (Bitterli et al. 2020, "Spatiotemporal reservoir resampling for real-time ray tracing
// with dynamic direct lighting"): reservoirs over the PointLights, one per pixel.
// Packed reservoir: x = light index (low 20 bits) | M (high 12 bits), y = asuint(W).
static const uint kNoLight = 0xFFFFFu;
static const uint kTileSize = 16u;

struct Reservoir {
    uint light;
    float w_sum;
    float M;
    float W;
    float p_hat; // target of the selected sample at the owner pixel
};

Reservoir empty_reservoir() {
    Reservoir r;
    r.light = kNoLight;
    r.w_sum = 0.0f;
    r.M = 0.0f;
    r.W = 0.0f;
    r.p_hat = 0.0f;
    return r;
}

uint2 pack_reservoir(Reservoir r) {
    uint m = min(uint(r.M + 0.5f), 4095u);
    return uint2((r.light & 0xFFFFFu) | (m << 20u), asuint(r.W));
}

Reservoir unpack_reservoir(uint2 v) {
    Reservoir r = empty_reservoir();
    r.light = v.x & 0xFFFFFu;
    r.M = float(v.x >> 20u);
    r.W = asfloat(v.y);
    if (!(r.W >= 0.0f) || isinf(r.W)) r.W = 0.0f; // NaN / inf guard
    return r;
}

// Streaming RIS update with candidate weight w.
bool reservoir_update(inout Reservoir r, uint light, float w, float p_hat, float M, inout uint seed) {
    r.w_sum += w;
    r.M += M;
    if (w > 0.0f && rand01(seed) * r.w_sum <= w) {
        r.light = light;
        r.p_hat = p_hat;
        return true;
    }
    return false;
}

void reservoir_finalize(inout Reservoir r) {
    r.W = (r.light != kNoLight && r.p_hat > 0.0f && r.M > 0.0f) ? r.w_sum / (r.M * r.p_hat) : 0.0f;
}

struct Surface {
    float3 P;
    float3 N;
    float3 V;
    float3 albedo;
    float roughness;
    float metallic;
    float translucency;
    float dist; // from the camera
    bool valid;
};

Surface load_surface(int2 px) {
    Surface s;
    s.valid = false;
    float depth = g_depth.Load(int3(px, 0));
    float4 nrm = g_normal.Load(int3(px, 0));
    s.N = safe_normalize(nrm.xyz);
    s.P = world_from_depth(pixel_uv(px), depth);
    s.V = safe_normalize(camera_pos.xyz - s.P);
    s.dist = length(camera_pos.xyz - s.P);
    float4 rm = g_rm.Load(int3(px, 0));
    s.albedo = g_albedo.Load(int3(px, 0)).rgb;
    s.roughness = clamp(rm.g, 0.04f, 1.0f);
    s.metallic = saturate(rm.b);
    s.translucency = saturate(1.0f - rm.a);
    s.valid = !is_far_depth(depth) && nrm.w >= 0.1f;
    return s;
}

// Low-res pixel helpers (ReSTIR runs on the lowres grid, lo_to_full picks the shaded pixel).
uint lo_index(int2 lp) { return uint(lp.x) + uint(lp.y) * lowres.x; }

// Demodulation reflectance: the denoiser filters radiance / reflectance and multiplies it back.
float3 surface_reflectance(Surface s) {
    float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), s.albedo, s.metallic);
    return max(s.albedo * (1.0f - s.metallic) + f0, float3(0.02f, 0.02f, 0.02f));
}

// Unshadowed radiance from light `l` (sampled at `lpos`) toward the eye; same falloff and BRDF as
// the deferred point-light loop.
float3 light_contribution(Surface s, LightGpu l, float3 lpos, out float3 L, out float dist) {
    float3 to_l = lpos - s.P;
    float d2 = dot(to_l, to_l);
    dist = sqrt(max(d2, 1e-6f));
    L = to_l / dist;
    float range = max(l.position_range.w, 0.01f);
    float dc = length(l.position_range.xyz - s.P);
    if (dc >= range) return float3(0.0f, 0.0f, 0.0f);
    float ratio = dc / range;
    float r2 = ratio * ratio;
    float window = saturate(1.0f - r2 * r2);
    float atten = window * window / (dc * dc + 1.0f);
    float3 radiance = l.radiance.rgb * atten;
    float3 c = evaluate_pbr_direct_ms(s.N, s.V, L, radiance, s.albedo, s.metallic, s.roughness, float3(1.0f, 1.0f, 1.0f));
    if (s.translucency > 0.0f) {
        c += evaluate_thin_translucency(s.N, s.V, L, radiance, s.albedo, s.metallic, s.translucency);
    }
    return c;
}

// RIS target: luminance of the unshadowed diffuse (and back-lit translucency) term. Cheaper than
// the full BRDF; the shading pass evaluates the full BRDF of the selected light.
float target_pdf(Surface s, uint light) {
    if (light >= light_params.x) return 0.0f;
    LightGpu l = g_lights[light];
    float3 to_l = l.position_range.xyz - s.P;
    float d2 = dot(to_l, to_l);
    float range = max(l.position_range.w, 0.01f);
    if (d2 >= range * range) return 0.0f;
    float r2 = d2 / (range * range);
    float window = saturate(1.0f - r2 * r2);
    float atten = window * window / (d2 + 1.0f);
    float ndl = dot(s.N, to_l) * rsqrt(max(d2, 1e-8f));
    float g = max(ndl, 0.5f * s.translucency * -ndl) + 0.05f * (1.0f - s.roughness);
    return dot(l.radiance.rgb, kLum) * atten * max(g, 0.0f);
}

bool light_visible(Surface s, float3 lpos) {
    if ((light_params.w & 2u) == 0u) return true;
    float3 to_l = lpos - s.P;
    float d = length(to_l);
    float3 L = to_l / max(d, 1e-4f);
    float bias = 0.03f + 0.002f * s.dist;
    float3 o = s.P + s.N * (dot(s.N, L) >= 0.0f ? bias : -bias);
    return !occluded(o, L, max(d - 0.05f - bias, 0.0f), 12u);
}

// Point on the light's emitting sphere for soft shadows (the light center when radius 0).
float3 light_sample_pos(LightGpu l, float3 P, inout uint seed) {
    float r = l.radiance.w;
    if (r <= 0.0f) return l.position_range.xyz;
    float u1 = rand01(seed);
    float u2 = rand01(seed);
    float z = 1.0f - 2.0f * u1;
    float s = sqrt(max(0.0f, 1.0f - z * z));
    float3 d = float3(s * cos(2.0f * PI * u2), s * sin(2.0f * PI * u2), z);
    float3 to_p = safe_normalize(P - l.position_range.xyz);
    if (dot(d, to_p) < 0.0f) d = -d; // visible hemisphere of the sphere
    return l.position_range.xyz + d * r;
}
