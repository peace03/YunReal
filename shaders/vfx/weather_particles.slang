// Item 181 weather particles (render::WeatherParticles): rain streaks, fog motes and wind-blown
// leaves in camera-centred boxes. cs_simulate moves every particle of the fixed budget and wraps it
// back into its box around the camera; vs_main/fs_main draw the requested share as premultiplied
// quads (blend One / InvSrcAlpha) onto hdr_lit, depth-tested against the scene (Reversed-Z).
// Particle = 32 bytes: [0] position.xyz, seed bits; [16] velocity.xyz, spare.

[[vk::binding(0, 0)]]
cbuffer WeatherConstants {
    float4x4 view_proj;
    float4 cam_pos;      // xyz camera, w: time (s)
    float4 cam_right;    // xyz, w: dt (s)
    float4 cam_up;       // xyz, w: fog extinction (1/m)
    float4 wind;         // xyz wind velocity (m/s), w: 1 = re-scatter every particle
    float4 to_sun;       // xyz unit toward the sun, w: pixel size per metre of distance
    float4 sun_radiance; // rgb
    uint4 caps;          // rain, mote, leaf capacity, seed
    uint4 draws;         // rain, mote, leaf drawn
    float4 weights;      // rain, fog, wind, unused
};

[[vk::binding(1, 0)]] RWByteAddressBuffer g_particles_rw;
[[vk::binding(2, 0)]] ByteAddressBuffer g_particles;
[[vk::binding(3, 0)]] TextureCube<float4> g_irradiance;
[[vk::binding(4, 0)]] SamplerState g_linear_clamp;

static const uint kStride = 32;
static const float kPi = 3.14159265f;

uint pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float u01(uint h) { return float(h >> 8u) * (1.0f / 16777216.0f); }
float3 rand3(uint h) { return float3(u01(pcg(h)), u01(pcg(h ^ 0x68bc21ebu)), u01(pcg(h ^ 0x02e5be93u))); }

// Kind of particle slot: 0 rain, 1 mote, 2 leaf.
uint kind_of(uint id) { return id < caps.x ? 0u : (id < caps.x + caps.y ? 1u : 2u); }

void box_of(uint kind, out float3 center, out float3 half_extent) {
    if (kind == 0u) { center = cam_pos.xyz + float3(0.0f, 4.0f, 0.0f); half_extent = float3(18.0f, 12.0f, 18.0f); }
    else if (kind == 1u) { center = cam_pos.xyz; half_extent = float3(12.0f, 6.0f, 12.0f); }
    else { center = cam_pos.xyz + float3(0.0f, 2.0f, 0.0f); half_extent = float3(16.0f, 8.0f, 16.0f); }
}

float3 target_velocity(uint kind, uint seed, float3 velocity, float t) {
    float3 r = rand3(seed);
    float ph = r.x * 6.2831853f;
    if (kind == 0u) {
        // Raindrops near terminal speed (7.5-10 m/s), carried by the wind.
        return float3(0.0f, -(7.5f + 2.5f * r.y), 0.0f) + wind.xyz * 0.75f;
    }
    if (kind == 1u) {
        float3 drift = float3(sin(t * 0.7f + ph), 0.5f * sin(t * 0.53f + 1.7f * ph), cos(t * 0.61f + ph));
        return wind.xyz * 0.35f + 0.15f * drift;
    }
    float3 flutter = float3(sin(t * 1.9f + ph), 0.6f * sin(t * 2.7f + 2.3f * ph), cos(t * 1.6f + ph));
    return wind.xyz * 0.9f + float3(0.0f, -1.1f, 0.0f) + 0.8f * flutter;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_simulate(uint3 tid : SV_DispatchThreadID) {
    uint id = tid.x;
    if (id >= caps.x + caps.y + caps.z) return;
    uint base = id * kStride;
    float4 a = asfloat(g_particles_rw.Load4(base));
    float4 b = asfloat(g_particles_rw.Load4(base + 16));
    uint kind = kind_of(id);
    float3 center, half_extent;
    box_of(kind, center, half_extent);
    uint seed = pcg(id * 9781u + caps.w);
    float3 pos = a.xyz;
    float3 vel = b.xyz;
    float t = cam_pos.w;
    float dt = cam_right.w;
    if (wind.w > 0.5f || asuint(a.w) != seed) {
        pos = center + (rand3(seed ^ 0x9e3779b9u) * 2.0f - 1.0f) * half_extent;
        vel = target_velocity(kind, seed, float3(0.0f, 0.0f, 0.0f), t);
    }
    float3 target = target_velocity(kind, seed, vel, t);
    // Rain and motes follow the air at once; leaves have inertia.
    vel = kind == 2u ? lerp(vel, target, saturate(dt * 2.0f)) : target;
    pos += vel * dt;
    // Wrap into the box around the camera: particles leaving one side enter on the other.
    float3 size = half_extent * 2.0f;
    float3 rel = pos - center;
    rel -= size * floor(rel / size + 0.5f);
    pos = center + rel;
    g_particles_rw.Store4(base, asuint(float4(pos, asfloat(seed))));
    g_particles_rw.Store4(base + 16, asuint(float4(vel, 0.0f)));
}

struct VsOut {
    float4 position : SV_Position;
    float4 color : TEXCOORD0; // premultiplied rgb, alpha
    float3 uvk : TEXCOORD1;   // quad uv (-1..1), kind
};

float hg_phase(float cos_theta, float g) {
    float d = 1.0f + g * g - 2.0f * g * cos_theta;
    return (1.0f - g * g) / (4.0f * kPi * d * sqrt(d));
}

[shader("vertex")]
VsOut vs_main(uint vertex_id : SV_VulkanVertexID) {
    uint q = vertex_id / 6u;
    uint c = vertex_id % 6u;
    // Two triangles: corners (0,1,2) (2,1,3) of a quad, corner bits x = c & 1, y = c >> 1.
    uint corner = c < 3u ? c : (c == 3u ? 2u : (c == 4u ? 1u : 3u));
    float2 uv = float2(float(corner & 1u) * 2.0f - 1.0f, float(corner >> 1u) * 2.0f - 1.0f);
    uint id;
    uint kind;
    if (q < draws.x) { id = q; kind = 0u; }
    else if (q < draws.x + draws.y) { id = caps.x + (q - draws.x); kind = 1u; }
    else { id = caps.x + caps.y + (q - draws.x - draws.y); kind = 2u; }

    float4 a = asfloat(g_particles.Load4(id * kStride));
    float4 b = asfloat(g_particles.Load4(id * kStride + 16));
    float3 pos = a.xyz;
    float3 vel = b.xyz;
    float3 r = rand3(asuint(a.w));
    float3 center, half_extent;
    box_of(kind, center, half_extent);
    float3 to_p = pos - cam_pos.xyz;
    float dist = max(length(to_p), 1e-3f);
    float3 view_dir = to_p / dist;
    float px = to_sun.w * dist; // one pixel at this distance (m)
    // Fade in front of the camera, at the box edge and through the froxel fog.
    float2 edge = abs(pos.xz - center.xz) / half_extent.xz;
    float fade = (1.0f - smoothstep(0.75f, 1.0f, max(edge.x, edge.y))) * exp(-cam_up.w * dist);
    float3 sky = g_irradiance.SampleLevel(g_linear_clamp, float3(0.0f, 1.0f, 0.0f), 0.0f).rgb;
    float cos_sun = dot(view_dir, to_sun.xyz);

    float3 world;
    float3 radiance;
    float alpha;
    if (kind == 0u) {
        // Streak along the velocity over a short exposure; at least ~1 px wide. Sub-pixel drops fade with
        // the square root of their coverage (readable far rain rather than strict energy).
        float speed = max(length(vel), 1e-3f);
        float3 axis = vel / speed;
        float len = speed * 0.045f;
        float width = max(0.0012f + 0.0008f * r.y, px * 0.8f);
        float3 side = normalize(cross(axis, view_dir) + float3(1e-5f, 0.0f, 0.0f));
        world = pos + side * (uv.x * width) - axis * ((uv.y * 0.5f + 0.5f) * len);
        radiance = sky * 1.1f + sun_radiance.rgb * hg_phase(cos_sun, 0.6f) * 0.6f;
        alpha = 0.35f * sqrt(saturate((0.0012f + 0.0008f * r.y) / width)) * smoothstep(0.6f, 2.0f, dist);
    } else if (kind == 1u) {
        float size = 0.010f + 0.018f * r.y;
        float width = max(size, px * 0.7f);
        world = pos + (cam_right.xyz * uv.x + cam_up.xyz * uv.y) * width;
        radiance = sky * 0.7f + sun_radiance.rgb * hg_phase(cos_sun, 0.75f) * 0.8f;
        alpha = 0.45f * saturate(size * size / (width * width)) * smoothstep(0.3f, 1.2f, dist);
    } else {
        // Tumbling leaf: spins in the view plane while one axis foreshortens.
        float ph = r.x * 6.2831853f;
        float t = cam_pos.w;
        float spin = t * (2.0f + 2.0f * r.z) + ph;
        float flip = cos(t * (2.3f + r.y) + 2.0f * ph);
        float size = 0.035f + 0.03f * r.y;
        float3 ax = cam_right.xyz * cos(spin) + cam_up.xyz * sin(spin);
        float3 ay = (cam_up.xyz * cos(spin) - cam_right.xyz * sin(spin)) * max(abs(flip), 0.15f);
        world = pos + (ax * uv.x + ay * uv.y * 0.6f) * size;
        float3 albedo = r.z < 0.35f ? float3(0.24f, 0.13f, 0.05f)
                      : (r.z < 0.6f ? float3(0.42f, 0.30f, 0.07f)
                      : (r.z < 0.85f ? float3(0.15f, 0.20f, 0.06f) : float3(0.10f, 0.07f, 0.04f)));
        radiance = albedo * (sky + sun_radiance.rgb * (0.35f + 0.25f * abs(flip)) / kPi);
        alpha = 0.95f * smoothstep(0.4f, 1.0f, dist) * saturate(size / max(px, 1e-5f));
    }
    alpha *= fade;
    VsOut o;
    o.position = mul(view_proj, float4(world, 1.0f));
    o.color = float4(radiance * alpha, alpha);
    o.uvk = float3(uv, float(kind));
    return o;
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    float2 uv = i.uvk.xy;
    float mask;
    if (i.uvk.z < 0.5f) {
        // Rain: soft across, thinning toward the tail (uv.y = 1).
        mask = (1.0f - uv.x * uv.x) * (1.0f - 0.6f * saturate(uv.y * 0.5f + 0.5f));
    } else if (i.uvk.z < 1.5f) {
        mask = saturate(1.0f - dot(uv, uv));
        mask *= mask;
    } else {
        mask = dot(uv, uv) < 1.0f ? 1.0f : 0.0f;
    }
    return i.color * mask;
}
