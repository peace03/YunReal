// AI VFX P1 review renderer: recipe particles (sprite + ribbon) over a fixed background, bloom, tonemap.
// Standalone: none of these entry points are used by the main render graph or the legacy ParticleEmitter path.
//
// Determinism: the simulation is per-slot (no atomics) and particles are drawn in slot order with a
// single non-indexed draw, so blend order is fixed and identical seeds give identical images.
#include "particle_common.slang" // pcg_hash, rand01

// Layer = 17 x 16 bytes (see vfx_review_internal.hpp LayerGpu).
static const uint kLayerBytes = 272;
// Particle = 48 bytes: [0] pos.xyz, age | [16] vel.xyz, life | [32] generation, steps, flags, 0.
// flags bit0 (P4): died on the ground, hidden until its lifetime ends (the emission rate is kept).
static const uint kGroundedFlag = 1u;
static const uint kStateBytes = 48;
static const float kTwoPi = 6.28318530718f;
static const float kAdditiveAlpha = 1.0f / 256.0f;

[[vk::binding(0, 0)]]
cbuffer VfxConstants {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 cam_pos;
    float4 cam_right;
    float4 cam_up;
    float4 bg_top;
    float4 bg_bottom;
    float4 grid;      // ground grid line colour rgb, strength
    float4 post;      // bloom threshold, bloom intensity, exposure, 0
    uint4 info;       // layer count, total slots, seed lo, seed hi
    float4 sim;       // dt
    // AI VFX P2 (quality floor); zero while the flag is off.
    uint4 p2;         // flags (bit0 quality floor, bit1 occluder), 0, 0, 0
    float4 sun_dir;   // xyz toward the light
    float4 sun_color;
    float4 ambient;
    float4 occ_min;   // opaque occluder box (overlap test scene)
    float4 occ_max;
};

[[vk::binding(1, 0)]] ByteAddressBuffer g_layers;
[[vk::binding(2, 0)]] RWByteAddressBuffer g_state;
[[vk::binding(3, 0)]] ByteAddressBuffer g_state_ro;
[[vk::binding(4, 0)]] RWByteAddressBuffer g_history;
[[vk::binding(5, 0)]] ByteAddressBuffer g_history_ro;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_hdr_out;
[[vk::binding(7, 0)]] Texture2D<float4> g_src;
[[vk::binding(8, 0)]] Texture2D<float4> g_bloom;
[[vk::binding(9, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> g_ldr_out;
[[vk::binding(10, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> g_depth_out; // P2 scene view distance
[[vk::binding(11, 0)]] Texture2D<float> g_depth;
[[vk::binding(12, 0)]] ByteAddressBuffer g_order; // P2 draw order: global quad ids, back-to-front

struct Layer {
    uint first_slot, count, renderer, points;
    uint history_base, vertex_base, vertex_count, blend;
    float3 emit_pos; float radius;
    float3 emit_dir; float spread;
    float speed_min, speed_max, lifetime, lifetime_jitter;
    float3 gravity; float drag;
    float3 vortex_origin; float tangential;
    float3 vortex_axis; float radial;
    float lift, core_radius, noise_strength, noise_frequency;
    float size_start, size_end, intensity, fade_in;
    float4 color_start;
    float4 color_end;
    uint shape, index;
    float lit, soft, emissive; // P2
    uint emission; // P3: 0 continuous, 1 burst (every slot spawns together, once per lifetime)
    float bands;   // P3 toon: alpha / light steps (0 = smooth)
    float stretch, aspect, ground_height, bounce; // P4
    uint orient, mask, ground;                    // P4: orient 1 = velocity; ground 1 = die, 2 = bounce
    float friction;                               // P4
    uint flip_flags;                              // cheap-fake ①: bit0 on, bit1 motion vectors, bit2 random start, 8..15 source
    float flip_fps, flip_v0, flip_vscale;         // playback rate, atlas band of the source
};

Layer load_layer(uint i) {
    uint b = i * kLayerBytes;
    uint4 r0 = g_layers.Load4(b);
    uint4 r1 = g_layers.Load4(b + 16);
    float4 r2 = asfloat(g_layers.Load4(b + 32));
    float4 r3 = asfloat(g_layers.Load4(b + 48));
    float4 r4 = asfloat(g_layers.Load4(b + 64));
    float4 r5 = asfloat(g_layers.Load4(b + 80));
    float4 r6 = asfloat(g_layers.Load4(b + 96));
    float4 r7 = asfloat(g_layers.Load4(b + 112));
    float4 r8 = asfloat(g_layers.Load4(b + 128));
    float4 r9 = asfloat(g_layers.Load4(b + 144));
    uint4 r12 = g_layers.Load4(b + 192);
    Layer l;
    l.first_slot = r0.x; l.count = r0.y; l.renderer = r0.z; l.points = r0.w;
    l.history_base = r1.x; l.vertex_base = r1.y; l.vertex_count = r1.z; l.blend = r1.w;
    l.emit_pos = r2.xyz; l.radius = r2.w;
    l.emit_dir = r3.xyz; l.spread = r3.w;
    l.speed_min = r4.x; l.speed_max = r4.y; l.lifetime = r4.z; l.lifetime_jitter = r4.w;
    l.gravity = r5.xyz; l.drag = r5.w;
    l.vortex_origin = r6.xyz; l.tangential = r6.w;
    l.vortex_axis = r7.xyz; l.radial = r7.w;
    l.lift = r8.x; l.core_radius = r8.y; l.noise_strength = r8.z; l.noise_frequency = r8.w;
    l.size_start = r9.x; l.size_end = r9.y; l.intensity = r9.z; l.fade_in = r9.w;
    l.color_start = asfloat(g_layers.Load4(b + 160));
    l.color_end = asfloat(g_layers.Load4(b + 176));
    l.shape = r12.x; l.index = r12.y; l.emission = r12.w;
    float4 r13 = asfloat(g_layers.Load4(b + 208));
    l.lit = r13.x; l.soft = r13.y; l.emissive = r13.z; l.bands = r13.w;
    float4 r14 = asfloat(g_layers.Load4(b + 224));
    uint4 r15 = g_layers.Load4(b + 240);
    l.stretch = r14.x; l.aspect = r14.y; l.ground_height = r14.z; l.bounce = r14.w;
    l.orient = r15.x; l.mask = r15.y; l.ground = r15.z; l.friction = asfloat(r15.w);
    uint4 r16 = g_layers.Load4(b + 256);
    l.flip_flags = r16.x; l.flip_fps = asfloat(r16.y); l.flip_v0 = asfloat(r16.z); l.flip_vscale = asfloat(r16.w);
    return l;
}

uint layer_of_slot(uint slot) {
    for (uint i = 0; i < info.x; ++i) {
        uint2 range = g_layers.Load2(i * kLayerBytes);
        if (slot < range.x + range.y) return i;
    }
    return 0;
}

struct State {
    float3 pos; float age;
    float3 vel; float life;
    uint generation, steps, flags;
};

State load_state(uint slot) {
    uint b = slot * kStateBytes;
    float4 a = asfloat(g_state.Load4(b));
    float4 v = asfloat(g_state.Load4(b + 16));
    uint3 g = g_state.Load3(b + 32);
    State s;
    s.pos = a.xyz; s.age = a.w; s.vel = v.xyz; s.life = v.w; s.generation = g.x; s.steps = g.y; s.flags = g.z;
    return s;
}

State load_state_ro(uint slot) {
    uint b = slot * kStateBytes;
    float4 a = asfloat(g_state_ro.Load4(b));
    float4 v = asfloat(g_state_ro.Load4(b + 16));
    uint3 g = g_state_ro.Load3(b + 32);
    State s;
    s.pos = a.xyz; s.age = a.w; s.vel = v.xyz; s.life = v.w; s.generation = g.x; s.steps = g.y; s.flags = g.z;
    return s;
}

void store_state(uint slot, State s) {
    uint b = slot * kStateBytes;
    g_state.Store4(b, asuint(float4(s.pos, s.age)));
    g_state.Store4(b + 16, asuint(float4(s.vel, s.life)));
    g_state.Store4(b + 32, uint4(s.generation, s.steps, s.flags, 0u));
}

void basis(float3 n, out float3 t1, out float3 t2) {
    float3 up = abs(n.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t1 = normalize(cross(up, n));
    t2 = cross(n, t1);
}

// ---- Simulation -----------------------------------------------------------------------------

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_reset(uint3 tid : SV_DispatchThreadID) {
    uint slot = tid.x;
    if (slot >= info.y) return;
    Layer l = load_layer(layer_of_slot(slot));
    State s;
    // Staggered first spawns give a steady emission rate of count / lifetime.
    s.pos = l.emit_pos;
    s.age = l.emission == 1u ? 0.0f : -float(slot - l.first_slot) * l.lifetime / float(l.count);
    s.vel = float3(0.0f, 0.0f, 0.0f);
    s.life = 0.0f;
    s.generation = 0u;
    s.steps = 0u;
    s.flags = 0u;
    store_state(slot, s);
}

void spawn(Layer l, uint slot, inout State s) {
    uint h = pcg_hash(info.z ^ pcg_hash(slot * 0x9E3779B9u + s.generation * 0x85EBCA6Bu) ^ pcg_hash(info.w + l.index * 0xC2B2AE35u));
    float u[7];
    for (int i = 0; i < 7; ++i) {
        u[i] = rand01(h);
        h = pcg_hash(h);
    }
    float3 t1, t2;
    basis(l.emit_dir, t1, t2);
    float phi = u[0] * kTwoPi;
    float3 offset = float3(0.0f, 0.0f, 0.0f);
    if (l.shape == 1u) { // sphere volume
        float z = u[1] * 2.0f - 1.0f;
        float r = sqrt(max(1.0f - z * z, 0.0f));
        offset = float3(r * cos(phi), r * sin(phi), z) * l.radius * pow(u[2], 1.0f / 3.0f);
    } else if (l.shape == 2u) { // disc
        offset = (t1 * cos(phi) + t2 * sin(phi)) * l.radius * sqrt(u[2]);
    } else if (l.shape == 3u) { // ring
        offset = (t1 * cos(phi) + t2 * sin(phi)) * l.radius;
    }
    float cos_t = 1.0f - l.spread * u[3];
    float sin_t = sqrt(max(1.0f - cos_t * cos_t, 0.0f));
    float phi2 = u[4] * kTwoPi;
    float3 dir = t1 * (sin_t * cos(phi2)) + t2 * (sin_t * sin(phi2)) + l.emit_dir * cos_t;
    s.pos = l.emit_pos + offset;
    s.vel = dir * lerp(l.speed_min, l.speed_max, u[5]);
    s.life = l.lifetime * (1.0f - l.lifetime_jitter * u[6]);
    s.steps = 0u;
    s.flags = 0u;
}

// Rankine vortex (solid core, 1/r outside) + inflow + lift + a cheap static sine noise field.
float3 field_velocity(Layer l, float3 p) {
    float3 rel = p - l.vortex_origin;
    float3 radial = rel - l.vortex_axis * dot(rel, l.vortex_axis);
    float dist = length(radial);
    float3 v = l.vortex_axis * l.lift;
    if (dist > 1e-5f) {
        float3 rdir = radial / dist;
        float x = dist / l.core_radius;
        float swirl = x < 1.0f ? x : 1.0f / x;
        v += cross(l.vortex_axis, rdir) * (l.tangential * swirl) + rdir * (l.radial * saturate(x));
    }
    float f = l.noise_frequency;
    v += l.noise_strength * float3(sin(f * (p.y * 1.31f + p.z * 0.73f) + 1.7f),
                                   sin(f * (p.z * 1.13f + p.x * 0.91f) + 4.1f),
                                   sin(f * (p.x * 1.27f + p.y * 0.67f) + 2.3f));
    return v;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_simulate(uint3 tid : SV_DispatchThreadID) {
    uint slot = tid.x;
    if (slot >= info.y) return;
    Layer l = load_layer(layer_of_slot(slot));
    State s = load_state(slot);
    float dt = sim.x;
    s.age += dt;
    if (s.age < 0.0f) {
        store_state(slot, s);
        return;
    }
    if (l.emission == 1u && s.life > 0.0f && s.age >= s.life && s.age < l.lifetime) {
        store_state(slot, s); // burst: dead until the next burst
        return;
    }
    if (s.life <= 0.0f || s.age >= s.life) {
        if (s.life > 0.0f) {
            s.age = max(s.age - (l.emission == 1u ? l.lifetime : s.life), 0.0f);
            s.generation += 1u;
        }
        spawn(l, slot, s);
    }
    if ((s.flags & kGroundedFlag) != 0u) { // P4: died on the ground, waits for its lifetime to end
        store_state(slot, s);
        return;
    }
    float follow = min(l.drag * dt, 1.0f);
    s.vel += (field_velocity(l, s.pos) - s.vel) * follow + l.gravity * dt;
    s.pos += s.vel * dt;
    if (l.ground != 0u && s.pos.y < l.ground_height && s.vel.y < 0.0f) { // P4 ground plane, hit from above
        s.pos.y = l.ground_height;
        if (l.ground == 1u) {
            s.flags |= kGroundedFlag;
            s.vel = float3(0.0f, 0.0f, 0.0f);
        } else {
            s.vel = float3(s.vel.x * (1.0f - l.friction), -s.vel.y * l.bounce, s.vel.z * (1.0f - l.friction));
        }
    }
    if (l.renderer == 1u) {
        uint base = l.history_base + (slot - l.first_slot) * l.points;
        g_history.Store4((base + s.steps % l.points) * 16u, asuint(float4(s.pos, 1.0f)));
        s.steps = min(s.steps + 1u, 0x7FFFFFFFu);
    }
    store_state(slot, s);
}

// ---- Drawing --------------------------------------------------------------------------------

struct VsOut {
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
    float2 uv : TEXCOORD1;
    nointerpolation uint3 mode : TEXCOORD2; // renderer, blend, P4 mask
    float3 world : TEXCOORD3;
    float3 emission : TEXCOORD4;                // P2: colour x emissive
    nointerpolation float2 shade : TEXCOORD5;   // P2: lit, soft
    nointerpolation float bands : TEXCOORD6;    // P3 toon steps (0 = smooth)
    nointerpolation float seed : TEXCOORD7;     // P4 per-particle noise offset (puff mask)
    nointerpolation float4 flip : TEXCOORD8;    // cheap-fake ①: flags, frame position, atlas v0, atlas v scale
};

float3 history_point(Layer l, uint slot, State s, uint k) {
    uint valid = min(s.steps, l.points);
    k = min(k, valid - 1u);
    uint base = l.history_base + (slot - l.first_slot) * l.points;
    return asfloat(g_history_ro.Load3((base + (s.steps - 1u - k) % l.points) * 16u));
}

VsOut degenerate() {
    VsOut o;
    o.position = float4(0.0f, 0.0f, 0.0f, 1.0f);
    o.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.uv = float2(0.0f, 0.0f);
    o.mode = uint3(0u, 0u, 0u);
    o.world = float3(0.0f, 0.0f, 0.0f);
    o.emission = float3(0.0f, 0.0f, 0.0f);
    o.shade = float2(0.0f, 0.0f);
    o.bands = 0.0f;
    o.seed = 0.0f;
    o.flip = float4(0.0f, 0.0f, 0.0f, 0.0f);
    return o;
}

static const uint kCorners[6] = { 0u, 1u, 2u, 2u, 1u, 3u };

// One non-indexed draw covers every layer in recipe order: 6 vertices per sprite, 6 per ribbon
// segment. Dead or unborn particles collapse to a zero-area triangle.
VsOut draw_vertex(uint vertex_id) {
    uint li = 0;
    for (uint i = 0; i < info.x; ++i) {
        uint2 range = g_layers.Load2(i * kLayerBytes + 20); // vertex_base, vertex_count
        if (vertex_id < range.x + range.y) { li = i; break; }
    }
    Layer l = load_layer(li);
    uint local = vertex_id - l.vertex_base;
    uint quad = local / 6u;
    uint corner_id = kCorners[local % 6u];
    float2 corner = float2(float(corner_id & 1u) * 2.0f - 1.0f, float(corner_id >> 1u) * 2.0f - 1.0f);

    uint segments = max(l.points, 2u) - 1u;
    uint slot = l.first_slot + (l.renderer == 1u ? quad / segments : quad);
    State s = load_state_ro(slot);
    if (s.age < 0.0f || s.life <= 0.0f) return degenerate();
    if (l.emission == 1u && s.age >= s.life) return degenerate(); // burst particle waiting for the next burst
    if ((s.flags & kGroundedFlag) != 0u) return degenerate();      // P4 died on the ground
    float t = saturate(s.age / s.life);
    float size = lerp(l.size_start, l.size_end, t);
    float4 color = lerp(l.color_start, l.color_end, t);
    color.a *= l.fade_in > 0.0f ? saturate(t / l.fade_in) : 1.0f;

    float3 world;
    VsOut o;
    if (l.renderer == 1u) {
        if (s.steps < 2u) return degenerate();
        uint k = quad % segments + (corner_id >> 1u);
        float3 p = history_point(l, slot, s, k);
        float3 newer = history_point(l, slot, s, k == 0u ? 0u : k - 1u);
        float3 older = history_point(l, slot, s, k + 1u);
        float3 tangent = newer - older;
        float3 side = cross(tangent, cam_pos.xyz - p);
        float len = length(side);
        side = len > 1e-6f ? side / len : cam_right.xyz;
        float tail = 1.0f - float(k) / float(segments);
        world = p + side * (corner.x * 0.5f * size * tail);
        color.a *= tail;
        o.uv = float2(corner.x, 0.0f);
    } else if (l.orient == 1u) {
        // P4 velocity sprite: long axis = the velocity projected onto the view plane, head at the
        // particle, `stretch` seconds of that motion trailing behind it.
        float3 to_cam = cam_pos.xyz - s.pos;
        float3 axis = s.vel - to_cam * (dot(s.vel, to_cam) / max(dot(to_cam, to_cam), 1e-12f));
        float speed = length(axis);
        float3 side = cam_right.xyz;
        if (speed > 1e-5f) {
            axis /= speed;
            float3 c = cross(axis, to_cam);
            float cl = length(c);
            side = cl > 1e-6f ? c / cl : cam_right.xyz;
        } else {
            axis = cam_up.xyz;
        }
        float trail = speed * l.stretch;
        float len = size * l.aspect + trail;
        world = s.pos - axis * (0.5f * trail) + side * (corner.x * 0.5f * size) + axis * (corner.y * 0.5f * len);
        o.uv = corner;
    } else {
        world = s.pos + (cam_right.xyz * corner.x + cam_up.xyz * (corner.y * l.aspect)) * (0.5f * size);
        o.uv = corner;
    }
    o.position = mul(view_proj, float4(world, 1.0f));
    o.color = float4(color.rgb * l.intensity, color.a);
    o.mode = uint3(l.renderer, l.blend, l.mask);
    o.world = world;
    o.emission = color.rgb * l.emissive;
    o.shade = float2(l.lit, l.soft);
    o.bands = l.bands;
    o.seed = float(pcg_hash(slot * 0x9E3779B9u + s.generation) & 0xFFFFu) * (1.0f / 1024.0f);
    o.flip = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if ((l.flip_flags & 1u) != 0u && l.renderer == 0u) {
        float start = (l.flip_flags & 4u) != 0u
            ? float(pcg_hash(slot * 0x85EBCA6Bu + s.generation * 0xC2B2AE35u) & 0xFFFFu) * (64.0f / 65536.0f) : 0.0f;
        o.flip = float4(float(l.flip_flags), s.age * l.flip_fps + start, l.flip_v0, l.flip_vscale);
    }
    return o;
}

[shader("vertex")]
VsOut vs_draw(uint vertex_id : SV_VulkanVertexID) { return draw_vertex(vertex_id); }

// P2: the CPU-sorted quad list replaces the fixed recipe order (dead particles are not listed).
[shader("vertex")]
VsOut vs_draw_p2(uint vertex_id : SV_VulkanVertexID) {
    uint quad = g_order.Load((vertex_id / 6u) * 4u);
    return draw_vertex(quad * 6u + vertex_id % 6u);
}

// P4 sprite masks (uv in [-1, 1]^2; for velocity sprites y runs along the motion). Ribbons and
// mask 0 keep the P1 falloff 1 - r^2.
float value_noise(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    uint2 c = uint2(int2(i) + 4096);
    float a = float(pcg_hash(c.x * 73856093u ^ c.y * 19349663u) & 0xFFFFu) / 65535.0f;
    float b = float(pcg_hash((c.x + 1u) * 73856093u ^ c.y * 19349663u) & 0xFFFFu) / 65535.0f;
    float d = float(pcg_hash(c.x * 73856093u ^ (c.y + 1u) * 19349663u) & 0xFFFFu) / 65535.0f;
    float e = float(pcg_hash((c.x + 1u) * 73856093u ^ (c.y + 1u) * 19349663u) & 0xFFFFu) / 65535.0f;
    return lerp(lerp(a, b, f.x), lerp(d, e, f.x), f.y);
}

float sprite_mask(VsOut i) {
    if (i.mode.x == 1u) return saturate(1.0f - i.uv.x * i.uv.x);
    float r2 = dot(i.uv, i.uv);
    if (i.mode.z == 1u) return saturate((1.0f - sqrt(r2)) * 6.0f); // disc: hard round edge
    if (i.mode.z == 2u) {                                            // spark: thin hot core, tapered ends
        float across = saturate(1.0f - abs(i.uv.x));
        return across * across * across * saturate(1.0f - i.uv.y * i.uv.y);
    }
    if (i.mode.z == 3u) { // ring: thin rim at 72% of the radius
        float rim = saturate(1.0f - abs(sqrt(r2) - 0.72f) / 0.22f);
        return rim * rim;
    }
    if (i.mode.z == 4u) { // puff: soft disc eroded by two octaves of value noise (lumpy smoke)
        float2 p = i.uv * 1.6f + float2(i.seed, i.seed * 0.61f);
        float n = value_noise(p * 1.7f) * 0.65f + value_noise(p * 3.9f + 17.0f) * 0.35f;
        float base = saturate(1.0f - r2);
        return base * saturate(n * 1.8f - 0.35f + base * 0.6f);
    }
    return saturate(1.0f - r2);
}

// The RHI only offers SrcAlpha/InvSrcAlpha blending. Additive layers are emitted premultiplied:
// rgb / a' with a tiny a', so src*a' = premultiplied colour and dst keeps (1 - 1/256) of itself.
float4 shade_particle(VsOut i) {
    float m = sprite_mask(i);
    if (i.bands > 0.0f) m = ceil(m * i.bands) / i.bands; // toon: hard-edged stepped falloff
    float a = i.color.a * m;
    if (i.mode.y == 1u) {
        return float4(i.color.rgb * a / kAdditiveAlpha, kAdditiveAlpha);
    }
    return float4(i.color.rgb, a);
}

[shader("fragment")]
float4 fs_draw(VsOut i) : SV_Target { return shade_particle(i); }

// P2: particles are depth tested in the shader against the opaque scene's view distance (no depth
// attachment, so the main renderer can later do the same with its depth SRV). Soft particles fade
// over `soft` meters before the geometry; lit layers take the fixed review sun + ambient on a
// sphere-impostor normal (sprites) or a camera-facing normal (ribbons); emission is added after.
[shader("fragment")]
float4 fs_draw_p2(VsOut i) : SV_Target {
    float scene = g_depth.Load(int3(int2(i.position.xy), 0));
    float3 to_frag = i.world - cam_pos.xyz;
    float dist = length(to_frag);
    float fade = i.shade.y > 0.0f ? saturate((scene - dist) / i.shade.y) : (dist <= scene ? 1.0f : 0.0f);
    if (fade <= 0.0f) discard;
    float3 v = to_frag / max(dist, 1e-6f);
    float3 n = -v;
    if (i.mode.x == 0u) {
        n = normalize(cam_right.xyz * i.uv.x + cam_up.xyz * i.uv.y + n * sqrt(saturate(1.0f - dot(i.uv, i.uv))));
    }
    float wrap = saturate(dot(n, sun_dir.xyz) * 0.5f + 0.5f); // wrap lighting: translucent media
    if (i.bands > 0.0f) wrap = floor(wrap * i.bands + 0.5f) / i.bands; // toon: cel-shaded light
    float3 light = ambient.rgb + sun_color.rgb * wrap;
    VsOut j = i;
    j.color.rgb = i.color.rgb * lerp(float3(1.0f, 1.0f, 1.0f), light, i.shade.x) + i.emission;
    j.color.a *= fade;
    return shade_particle(j);
}

// Overdraw: every rasterized fragment halves the cleared 1.0, so layers = -log2(value) (exact in fp32).
[shader("fragment")]
float4 fs_overdraw(VsOut i) : SV_Target {
    return float4(0.0f, 0.0f, 0.0f, 0.5f);
}

// ---- Background, bloom, tonemap ---------------------------------------------------------------

// Sky gradient + ground grid on y = 0 (1 m cells) as an orientation cue. `ground` = view distance to
// the ground plane, or kSky when the pixel sees sky.
static const float kSky = 1.0e30f;

float3 background_color(float2 uv, out float ground, out float3 ray) {
    float3 color = lerp(bg_top.rgb, bg_bottom.rgb, uv.y);
    // Compute has no derivatives, so the line width grows with the hit distance instead.
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 far_h = mul(inv_view_proj, float4(ndc, 1.0f, 1.0f));
    float3 dir = far_h.xyz / far_h.w - cam_pos.xyz;
    ray = dir;
    ground = kSky;
    if (dir.y < -1e-4f && cam_pos.y > 0.0f) {
        float t = -cam_pos.y / dir.y;
        float3 hit = cam_pos.xyz + dir * t;
        float2 cell = abs(frac(hit.xz + 0.5f) - 0.5f);
        float width = 0.02f * max(t * length(dir) * 0.15f, 1.0f);
        float grid_line = 1.0f - smoothstep(0.0f, width, min(cell.x, cell.y));
        float fade = saturate(1.0f - length(hit.xz) / 30.0f);
        color = lerp(color, grid.rgb, grid_line * fade * grid.w);
        ground = t * length(dir);
    }
    return color;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_background(uint3 tid : SV_DispatchThreadID) {
    uint w, h;
    g_hdr_out.GetDimensions(w, h);
    if (tid.x >= w || tid.y >= h) return;
    float2 uv = (float2(tid.xy) + 0.5f) / float2(w, h);
    float ground;
    float3 ray;
    float3 color = background_color(uv, ground, ray);
    g_hdr_out[tid.xy] = float4(max(color, 0.0f), 1.0f);
}

// P2 opaque scene: the same sky and ground, the ground now opaque with depth, plus an optional
// lit box occluder (overlap test). Writes colour and view distance.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_scene(uint3 tid : SV_DispatchThreadID) {
    uint w, h;
    g_hdr_out.GetDimensions(w, h);
    if (tid.x >= w || tid.y >= h) return;
    float2 uv = (float2(tid.xy) + 0.5f) / float2(w, h);
    float dist;
    float3 ray;
    float3 color = background_color(uv, dist, ray);
    if ((p2.x & 2u) != 0u) {
        float len = length(ray);
        float3 d = ray / len;
        float3 inv = 1.0f / select(abs(d) < 1e-6f, float3(1e-6f, 1e-6f, 1e-6f), d);
        float3 t0 = (occ_min.xyz - cam_pos.xyz) * inv;
        float3 t1 = (occ_max.xyz - cam_pos.xyz) * inv;
        float3 tn = min(t0, t1);
        float3 tf = max(t0, t1);
        float t_near = max(tn.x, max(tn.y, tn.z));
        float t_far = min(tf.x, min(tf.y, tf.z));
        if (t_near > 0.0f && t_near <= t_far && t_near < dist) {
            float3 n = tn.x >= tn.y && tn.x >= tn.z ? float3(-sign(d.x), 0.0f, 0.0f)
                     : tn.y >= tn.z               ? float3(0.0f, -sign(d.y), 0.0f)
                                                  : float3(0.0f, 0.0f, -sign(d.z));
            float3 albedo = float3(0.30f, 0.28f, 0.26f);
            color = albedo * (ambient.rgb + sun_color.rgb * saturate(dot(n, sun_dir.xyz)));
            dist = t_near;
        }
    }
    g_hdr_out[tid.xy] = float4(max(color, 0.0f), 1.0f);
    g_depth_out[tid.xy] = dist;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_prefilter(uint3 tid : SV_DispatchThreadID) {
    uint w, h, sw, sh;
    g_hdr_out.GetDimensions(w, h);
    g_src.GetDimensions(sw, sh);
    if (tid.x >= w || tid.y >= h) return;
    int2 p = int2(tid.xy) * 2;
    int2 m = int2(sw, sh) - 1;
    float3 c = 0.25f * (g_src.Load(int3(min(p, m), 0)).rgb + g_src.Load(int3(min(p + int2(1, 0), m), 0)).rgb +
                        g_src.Load(int3(min(p + int2(0, 1), m), 0)).rgb + g_src.Load(int3(min(p + int2(1, 1), m), 0)).rgb);
    float bright = max(c.r, max(c.g, c.b));
    float knee = 0.5f * post.x;
    float soft = clamp(bright - post.x + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee + 1e-4f);
    float contrib = max(soft, bright - post.x) / max(bright, 1e-4f);
    g_hdr_out[tid.xy] = float4(c * contrib, 1.0f);
}

static const float kWeights[9] = { 0.1585f, 0.1465f, 0.1157f, 0.0781f, 0.0450f, 0.0222f, 0.0093f, 0.0034f, 0.0011f };

void blur(uint2 id, int2 axis) {
    uint w, h;
    g_hdr_out.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    int2 m = int2(w, h) - 1;
    float3 c = g_src.Load(int3(id, 0)).rgb * kWeights[0];
    for (int k = 1; k < 9; ++k) {
        c += kWeights[k] * (g_src.Load(int3(clamp(int2(id) + axis * k, int2(0, 0), m), 0)).rgb +
                            g_src.Load(int3(clamp(int2(id) - axis * k, int2(0, 0), m), 0)).rgb);
    }
    g_hdr_out[id] = float4(c, 1.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_blur_h(uint3 tid : SV_DispatchThreadID) { blur(tid.xy, int2(1, 0)); }

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_blur_v(uint3 tid : SV_DispatchThreadID) { blur(tid.xy, int2(0, 1)); }

float3 aces_fitted(float3 x) {
    return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

float3 linear_to_srgb(float3 c) {
    return select(c <= 0.0031308f, c * 12.92f, 1.055f * pow(c, 1.0f / 2.4f) - 0.055f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_tonemap(uint3 tid : SV_DispatchThreadID) {
    uint w, h, bw, bh;
    g_ldr_out.GetDimensions(w, h);
    g_bloom.GetDimensions(bw, bh);
    if (tid.x >= w || tid.y >= h) return;
    // Manual bilinear upsample of the half-resolution bloom (no sampler needed).
    float2 bp = (float2(tid.xy) + 0.5f) * float2(bw, bh) / float2(w, h) - 0.5f;
    int2 b0 = int2(floor(bp));
    float2 f = bp - float2(b0);
    int2 m = int2(bw, bh) - 1;
    float3 b00 = g_bloom.Load(int3(clamp(b0, int2(0, 0), m), 0)).rgb;
    float3 b10 = g_bloom.Load(int3(clamp(b0 + int2(1, 0), int2(0, 0), m), 0)).rgb;
    float3 b01 = g_bloom.Load(int3(clamp(b0 + int2(0, 1), int2(0, 0), m), 0)).rgb;
    float3 b11 = g_bloom.Load(int3(clamp(b0 + int2(1, 1), int2(0, 0), m), 0)).rgb;
    float3 bloom = lerp(lerp(b00, b10, f.x), lerp(b01, b11, f.x), f.y);
    float3 hdr = g_src.Load(int3(tid.xy, 0)).rgb + bloom * post.y;
    g_ldr_out[tid.xy] = float4(linear_to_srgb(aces_fitted(hdr * post.z)), 1.0f);
}

// ---- Main runtime (VfxEffect component, render::VfxEffects) -----------------------------------
// Same particles as fs_draw_p2, composited onto the engine's hdr_lit: the scene distance comes from
// the D32 depth (reversed-Z, 0 = sky) via inv_view_proj, lighting from the runtime sun + IBL
// irradiance, and the output is premultiplied (blend One / InvSrcAlpha): alpha layers (rgb*a, a),
// additive layers (rgb*a, 0), so both share one back-to-front draw.
[[vk::binding(13, 0)]] TextureCube<float4> g_irradiance;
[[vk::binding(14, 0)]] SamplerState g_linear_clamp;
[[vk::binding(15, 0)]] Texture2D<float4> g_flipbook; // cheap-fake ①: stacked 8x8 atlases (vfx_flipbook.hpp)

static const float kFlipGrid = 8.0f;
static const float kFlipFrames = 64.0f;
static const float kFlipMaxMotion = 0.08f; // kVfxFlipbookMaxMotion

float4 flip_texel(float frame, float2 uv, float4 flip) {
    float2 dims;
    g_flipbook.GetDimensions(dims.x, dims.y);
    float2 cell = float2(1.0f / kFlipGrid, flip.w / kFlipGrid);
    float2 half_texel = 0.5f / dims;
    float2 local = clamp(uv, float2(0.0f, 0.0f), float2(1.0f, 1.0f)) * cell;
    local = clamp(local, half_texel, cell - half_texel);
    float2 origin = float2(fmod(frame, kFlipGrid), floor(frame / kFlipGrid)) * cell + float2(0.0f, flip.z);
    return g_flipbook.SampleLevel(g_linear_clamp, origin + local, 0.0f);
}

// Atlas texel of the card at uv (0..1, row 0 = top): two neighbouring frames, each shifted along its
// baked motion toward the in-between time (no stepping between frames), blended by the fraction.
float4 flipbook_sample(float2 uv, float4 flip) {
    uint flags = uint(flip.x);
    float pos = fmod(max(flip.y, 0.0f), kFlipFrames);
    float f0 = floor(pos);
    float f1 = fmod(f0 + 1.0f, kFlipFrames);
    float w = pos - f0;
    if ((flags & 2u) == 0u) return lerp(flip_texel(f0, uv, flip), flip_texel(f1, uv, flip), w);
    float2 m0 = (flip_texel(f0, uv, flip).ba * 2.0f - 1.0f) * kFlipMaxMotion;
    float2 m1 = (flip_texel(f1, uv, flip).ba * 2.0f - 1.0f) * kFlipMaxMotion;
    float4 a = flip_texel(f0, uv - m0 * w, flip);
    float4 b = flip_texel(f1, uv + m1 * (1.0f - w), flip);
    return lerp(a, b, w);
}

float scene_distance(float2 pixel) {
    float d = g_depth.Load(int3(int2(pixel), 0));
    if (d <= 0.0f) return kSky;
    float2 dims; // full-res scene depth, or the half-res one for resolution "half" effects
    g_depth.GetDimensions(dims.x, dims.y);
    float2 uv = pixel / dims;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, d, 1.0f));
    return length(world_h.xyz / max(abs(world_h.w), 1e-6f) - cam_pos.xyz);
}

[shader("fragment")]
float4 fs_draw_main(VsOut i) : SV_Target {
    // Flipbook card: the atlas replaces the procedural mask (sampled first: most of a card is empty
    // and leaves before the depth and lighting work). Fire (source 0): R = heat ramps the colour to
    // white-hot; smoke: R = baked self-shadow.
    float m = 1.0f;
    float3 base = i.color.rgb;
    bool flip = (uint(i.flip.x) & 1u) != 0u;
    if (flip) {
        float4 t = flipbook_sample(float2(i.uv.x * 0.5f + 0.5f, 0.5f - i.uv.y * 0.5f), i.flip);
        m = t.g;
        if (m * i.color.a < 1.0f / 512.0f) discard;
        if (((uint(i.flip.x) >> 8u) & 0xFFu) == 0u) {
            float h = t.r;
            base = i.color.rgb * (h * 2.2f) + float3(1.0f, 0.85f, 0.6f) * (h * h * h * 2.0f);
        } else {
            base = i.color.rgb * t.r;
        }
    }
    float scene = scene_distance(i.position.xy);
    float3 to_frag = i.world - cam_pos.xyz;
    float dist = length(to_frag);
    float fade = i.shade.y > 0.0f ? saturate((scene - dist) / i.shade.y) : (dist <= scene ? 1.0f : 0.0f);
    if (fade <= 0.0f) discard;
    float3 n = -to_frag / max(dist, 1e-6f);
    if (i.mode.x == 0u) {
        n = normalize(cam_right.xyz * i.uv.x + cam_up.xyz * i.uv.y + n * sqrt(saturate(1.0f - dot(i.uv, i.uv))));
    }
    float wrap = saturate(dot(n, sun_dir.xyz) * 0.5f + 0.5f);
    if (i.bands > 0.0f) wrap = floor(wrap * i.bands + 0.5f) / i.bands; // P3 toon
    float3 light = g_irradiance.SampleLevel(g_linear_clamp, n, 0.0f).rgb + sun_color.rgb * wrap / 3.14159265f;
    if (!flip) m = sprite_mask(i);
    if (i.bands > 0.0f) m = ceil(m * i.bands) / i.bands; // P3 toon
    float a = i.color.a * m * fade;
    float3 rgb = (base * lerp(float3(1.0f, 1.0f, 1.0f), light, i.shade.x) + i.emission) * a;
    return float4(rgb, i.mode.y == 1u ? 0.0f : a);
}


// ---- Cheap-fake ⑤: half-resolution offscreen particles (GPU Gems 3 ch. 23) -------------------
// cs_depth_half: half-res depth = the nearest (largest reversed-Z) of each 2x2 block, so a
// particle is never drawn over a foreground pixel of the block. fs_upsample composites the half-res
// premultiplied particles onto hdr_lit: bilinear where the four half-res depths agree with the
// full-res depth, else the half-res sample whose depth is closest (no halo around opaque edges).
[[vk::binding(16, 0)]] Texture2D<float> g_half_depth;
[[vk::binding(17, 0)]] Texture2D<float4> g_half_color;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_depth_half(uint3 tid : SV_DispatchThreadID) {
    uint2 half_dims;
    g_depth_out.GetDimensions(half_dims.x, half_dims.y);
    if (any(tid.xy >= half_dims)) return;
    uint2 full_dims;
    g_depth.GetDimensions(full_dims.x, full_dims.y);
    uint2 base = tid.xy * 2u;
    float d = 0.0f;
    for (uint k = 0; k < 4u; ++k) {
        uint2 p = min(base + uint2(k & 1u, k >> 1u), full_dims - 1u);
        d = max(d, g_depth.Load(int3(int2(p), 0)));
    }
    g_depth_out[tid.xy] = d;
}

struct FullscreenOut {
    float4 position : SV_Position;
};

[shader("vertex")]
FullscreenOut vs_fullscreen(uint vertex_id : SV_VulkanVertexID) {
    float2 uv = float2(float((vertex_id << 1u) & 2u), float(vertex_id & 2u));
    FullscreenOut o;
    o.position = float4(uv * 2.0f - 1.0f, 0.0f, 1.0f);
    return o;
}

float linear_depth(float d) { return 1.0f / max(d, 1e-7f); } // reversed-Z: proportional to view depth

[shader("fragment")]
float4 fs_upsample(FullscreenOut i) : SV_Target {
    int2 full = int2(i.position.xy);
    float z = linear_depth(g_depth.Load(int3(full, 0)));
    uint2 hd;
    g_half_color.GetDimensions(hd.x, hd.y);
    float2 h = (float2(full) + 0.5f) * 0.5f - 0.5f;
    int2 h0 = int2(floor(h));
    float2 f = h - float2(h0);
    float4 c[4];
    float w[4] = { (1.0f - f.x) * (1.0f - f.y), f.x * (1.0f - f.y), (1.0f - f.x) * f.y, f.x * f.y };
    float best = 3.4e38f;
    uint pick = 0u;
    bool agree = true;
    for (uint k = 0; k < 4u; ++k) {
        int2 p = clamp(h0 + int2(int(k & 1u), int(k >> 1u)), int2(0, 0), int2(hd) - 1);
        c[k] = g_half_color.Load(int3(p, 0));
        float dz = abs(linear_depth(g_half_depth.Load(int3(p, 0))) - z) / z;
        agree = agree && dz < 0.1f;
        if (dz < best) { best = dz; pick = k; }
    }
    float4 r = agree ? c[0] * w[0] + c[1] * w[1] + c[2] * w[2] + c[3] * w[3] : c[pick];
    if (r.a <= 0.0f && all(r.rgb <= 0.0f)) discard;
    return r;
}
