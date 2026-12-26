#pragma once
// Phase J-1 strand hair (render::HairStrands): constants, packing and the fibre scattering model.
// Everything works in the groom's bind space; `head` maps it to the world.
//
// Scattering: one longitudinal Gaussian per lobe (R, TT, TRT; Marschner et al. 2003, "Light Scattering
// from Human Hair Fibers") times an azimuthal term: the exact smooth-cylinder R, and Gaussian detectors
// for TT and TRT (d'Eon et al. 2011). Absorption from the thick-layer reflectance: Chiang et al. 2016.
// Light that went through other fibres comes from the voxel transmittance (cs_light) as a diffuse term
// with the thick-layer colour, a cheap stand-in for dual scattering (Zinke et al. 2008).

static const float kPi = 3.14159265f;
static const uint kMaxHairLights = 4;

[[vk::binding(0, 0)]]
cbuffer HairConstants {
    float4x4 view_proj;
    float4x4 prev_view_proj;
    float4x4 head;                 // bind -> world
    float4x4 world_to_prev;        // prev head * inverse(head): where a world point on the hair was a frame ago
    float4x4 inv_view_proj;
    float4x4 world_to_bind;
    float4x4 light_view_proj[4];
    float4 light_pos[4];           // bind space; w: 0 = direction to the light, 1 = position
    float4 light_color[4];         // rgb irradiance, w: window radius (m, 0 = none)
    float4 csm_splits;
    float4 csm_params;             // x cascades (0 = none), y texel uv, z IBL intensity, w prefilter max mip
    float4 sun_world;              // xyz to the sun, w sun is light 0
    float4 cam_local;              // xyz bind space camera, w metres of bind space per pixel at 1 m (orthographic: anywhere)
    float4 cam_world;              // xyz, w fragment weight scale (1/m)
    float4 cam_forward;            // xyz world, w view depth of the groom centre
    float4 bounds_min;             // xyz, w fibre diameter (m)
    float4 bounds_step;            // xyz metres per quantum, w tip taper
    float4 vol_origin;             // xyz, w cell (m)
    uint4 vol_size;                // xyz, w light count
    uint4 draw;                    // x points per strand, y strands drawn, z point stride, w points drawn per strand
    float4 look;                   // x roughness, y specular, z tip lighten, w width scale (LOD)
    float4 screen;                 // xy resolution, zw jitter (px)
    float4 planes;                 // x near (negative: orthographic camera), y far, z view depth the hair depths are stored against, w grooms
    // Phase J-3b opacity maps, bind space: per light the axes across the light, w = map units per metre at the centre.
    float4 opacity_x[4];
    float4 opacity_y[4];
    float4 fast;                   // x opacity map, y scatter table, z groom radius (m)
};

bool is_orthographic() { return planes.x < 0.0f; }
// Bind space, not normalized: from `p` to the camera (orthographic: against its view direction).
float3 to_camera(float3 p) {
    return is_orthographic() ? -mul(world_to_bind, float4(cam_forward.xyz, 0.0f)).xyz : cam_local.xyz - p;
}

// Lit points per strand: every second drawn point, the ones between take the mean.
uint lit_points() { return draw.w / 2u + 1u; }

struct HairPoint {
    float3 p;
    bool solid;
};

HairPoint unpack_point(uint2 q) {
    HairPoint o;
    uint3 u = uint3(q.x & 0x1FFFFFu, (q.x >> 21u) | ((q.y & 0x3FFu) << 11u), (q.y >> 10u) & 0x1FFFFFu);
    o.p = bounds_min.xyz + float3(u) * bounds_step.xyz;
    o.solid = (q.y >> 31u) != 0u;
    return o;
}

// Shared-exponent RGB (9 bits each, 5 bit exponent, bias 15): rgb >= 0.
uint pack_rgb9e5(float3 c) {
    c = clamp(c, 0.0f, 65408.0f);
    float m = max(max(c.x, c.y), max(c.z, 1.5e-5f));
    float e = max(-16.0f, floor(log2(m))) + 1.0f;
    float scale = exp2(9.0f - e);
    if (floor(m * scale + 0.5f) >= 512.0f) {
        e += 1.0f;
        scale *= 0.5f;
    }
    uint3 q = uint3(floor(c * scale + 0.5f));
    return q.x | (q.y << 9u) | (q.z << 18u) | (uint(e + 15.0f) << 27u);
}
float3 unpack_rgb9e5(uint v) {
    float scale = exp2(float(v >> 27u) - 24.0f);
    return float3(float(v & 511u), float((v >> 9u) & 511u), float((v >> 18u) & 511u)) * scale;
}

float gaussian(float x, float s) { return exp(-0.5f * x * x / (s * s)) / (s * 2.5066283f); }

// Radiance towards V per unit irradiance from L on a fibre along T. `sigma`: absorption per crossing.
float3 fibre_scatter(float3 T, float3 V, float3 L, float3 sigma, float roughness, float specular) {
    float sin_l = clamp(dot(T, L), -1.0f, 1.0f);
    float sin_v = clamp(dot(T, V), -1.0f, 1.0f);
    float cos_l = sqrt(max(1.0f - sin_l * sin_l, 1e-4f));
    float cos_v = sqrt(max(1.0f - sin_v * sin_v, 1e-4f));
    float cos_phi = clamp(dot(L - T * sin_l, V - T * sin_v) / (cos_l * cos_v), -1.0f, 1.0f);
    float phi = acos(cos_phi);
    float cos_d = sqrt(saturate(0.5f + 0.5f * (cos_l * cos_v + sin_l * sin_v))); // cos of the half difference angle
    float h = sin_l + sin_v;
    float b = roughness * roughness;
    const float tilt = 0.052f; // cuticle scales: 3 degrees
    float cos_half = cos(0.5f * phi);
    float f = 0.0465f + 0.9535f * pow(1.0f - saturate(cos_d * cos_half), 5.0f);
    float3 r = specular * f * 0.25f * cos_half * gaussian(h + 2.0f * tilt, b + 0.03f);
    float f_in = 0.08f; // mean Fresnel loss over the fibre's width
    float3 through = exp(-sigma * 1.6f / max(cos_d, 0.3f));
    // Half of it: the medulla and the neighbouring fibres spread the rest, which the diffuse term has.
    float3 tt = 0.5f * (1.0f - f_in) * (1.0f - f_in) * through * gaussian(phi - kPi, 0.55f) * gaussian(h - tilt, 0.5f * b + 0.12f);
    float3 trt = specular * (1.0f - f_in) * (1.0f - f_in) * f_in * through * through * 2.0f * gaussian(phi, 0.6f) *
                 gaussian(h - 4.0f * tilt, 2.0f * b + 0.05f);
    return r + tt + trt;
}
