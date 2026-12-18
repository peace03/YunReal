// Direct lighting at secondary ray hits, shared by the probe GI and hash cache traces.
static const uint kLightCandidates = 8u;

// Irradiance / pi at a ray hit: sun with a shadow ray + one RIS-picked point light with a shadow ray.
float3 hit_direct_irradiance(float3 pos, float3 n, inout uint seed) {
    float3 irr = float3(0.0f, 0.0f, 0.0f); // E / pi
    float3 L = sun_dir.xyz;
    float ndl = dot(n, L);
    float bias = sun_dir.w + 0.02f * length(pos - camera_pos.xyz) * 0.01f;
    if (ndl > 0.0f) {
        bool shadowed = sun_radiance.w > 0.5f && occluded(pos + n * bias, L, 1000.0f, 16u);
        if (!shadowed) irr += sun_radiance.rgb * (ndl / PI);
    }
    uint lights = light_params.x;
    if (lights > 0u) {
        // One point light per hit, picked by RIS over kLightCandidates uniform candidates
        // (target: unshadowed irradiance luminance), then one shadow ray.
        float w_sum = 0.0f;
        float p_pick = 0.0f;
        float3 e_pick = float3(0.0f, 0.0f, 0.0f);
        float3 l_pick = float3(0.0f, 1.0f, 0.0f);
        float d_pick = 0.0f;
        for (uint k = 0u; k < kLightCandidates; ++k) {
            uint li = min(uint(rand01(seed) * float(lights)), lights - 1u);
            LightGpu l = g_lights[li];
            float3 to_l = l.position_range.xyz - pos;
            float dist2 = dot(to_l, to_l);
            float range = max(l.position_range.w, 0.01f);
            if (dist2 >= range * range) continue;
            float dist = sqrt(max(dist2, 1e-6f));
            float nl = dot(n, to_l / dist);
            if (nl <= 0.0f) continue;
            float r2 = dist2 / (range * range);
            float window = saturate(1.0f - r2 * r2);
            float3 e = l.radiance.rgb * (window * window / (dist2 + 1.0f)) * (nl / PI);
            float p = dot(e, kLum);
            w_sum += p;
            if (p > 0.0f && rand01(seed) * w_sum <= p) {
                p_pick = p;
                e_pick = e;
                l_pick = to_l / dist;
                d_pick = dist;
            }
        }
        if (p_pick > 0.0f && !occluded(pos + n * bias, l_pick, max(d_pick - 0.05f, 0.0f), 8u)) {
            irr += e_pick * (w_sum / (p_pick * float(kLightCandidates))) * float(lights);
        }
    }
    return irr;
}
