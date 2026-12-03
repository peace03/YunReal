#pragma once

// ECR-G07 volumetric cloud layer shared by the raymarch (PostFX), the cloud shadow map (PBR) and
// the shadow consumers. World units are metres; the ground is y = 0 on a planet of radius wind.z.

// Mirror of pbr_detail::CloudGpu (64 bytes).
struct CloudGpu {
    float4 layer; // x: base (m), y: thickness (m), z: coverage, w: type
    float4 shape; // x: extinction (1/m) at density 1, y: 1/shape tile, z: 1/detail tile, w: 1/weather tile (m)
    float4 wind;  // xy: wind drift (m, XZ), z: planet radius (m), w: camera altitude (m)
    float4 sun;   // xyz: toward the sun, w: shadow strength
};

float cloud_remap(float v, float lo, float hi, float new_lo, float new_hi) {
    return new_lo + (v - lo) / max(hi - lo, 1e-5f) * (new_hi - new_lo);
}

// Height of world position `p` above the curved ground, seen from a camera at XZ `cam_xz`.
float cloud_altitude(CloudGpu c, float3 p, float2 cam_xz) {
    float2 dxz = p.xz - cam_xz;
    return p.y + dot(dxz, dxz) / (2.0f * c.wind.z);
}

// Extinction (1/m) at world position `p` (altitude `alt`). `detail` erodes edges with the 32^3 noise.
float cloud_density(CloudGpu c, Texture3D<float4> shape_tex, Texture3D<float4> detail_tex, Texture2D<float4> weather_tex,
                    SamplerState rep, float3 p, float alt, bool detail) {
    float h = (alt - c.layer.x) / max(c.layer.y, 1.0f);
    if (h <= 0.0f || h >= 1.0f) {
        return 0.0f;
    }
    float3 wp = p + float3(c.wind.x, 0.0f, c.wind.y);
    float4 weather = weather_tex.SampleLevel(rep, wp.xz * c.shape.w, 0.0f);
    float cov = weather.r;
    if (cov <= 0.0f) {
        return 0.0f;
    }
    // Stratus stays in the lower 30% of the layer, cumulus towers up to 95%.
    float top = lerp(0.3f, 0.95f, weather.g);
    float grad = saturate(h / 0.08f) * saturate((top - h) / max(0.4f * top, 1e-3f));
    float4 n = shape_tex.SampleLevel(rep, wp * c.shape.y, 0.0f);
    float fbm = n.g * 0.625f + n.b * 0.25f + n.a * 0.125f;
    float base = saturate(cloud_remap(n.r, fbm - 1.0f, 1.0f, 0.0f, 1.0f)) * grad;
    float d = saturate(cloud_remap(base, 1.0f - cov, 1.0f, 0.0f, 1.0f)) * cov;
    if (detail && d > 0.0f) {
        float3 dn = detail_tex.SampleLevel(rep, wp * c.shape.z, 0.0f).rgb;
        float dfbm = dn.r * 0.625f + dn.g * 0.25f + dn.b * 0.125f;
        float erode = lerp(dfbm, 1.0f - dfbm, saturate(h * 5.0f)) * 0.35f;
        d = saturate(cloud_remap(d, erode, 1.0f, 0.0f, 1.0f));
    }
    return d * c.shape.x;
}

// Cloud shadow (1 = lit) from the 2D map, for a receiver at `p` lit along `L` (toward the light).
// params: xy map centre XZ, z 1 / extent, w strength (0 = off). Fades out at the map border.
float sample_cloud_shadow(Texture2D<float> shadow_tex, SamplerState s, float4 params, float base_m, float3 p, float3 L) {
    if (params.w <= 0.0f || L.y <= 0.0f) {
        return 1.0f;
    }
    float2 xz = p.xz - L.xz / max(L.y, 0.1f) * (p.y - base_m);
    float2 uv = (xz - params.xy) * params.z + 0.5f;
    float edge = saturate(min(min(uv.x, uv.y), min(1.0f - uv.x, 1.0f - uv.y)) * 10.0f);
    float t = shadow_tex.SampleLevel(s, saturate(uv), 0.0f);
    return lerp(1.0f, saturate(t), edge);
}
