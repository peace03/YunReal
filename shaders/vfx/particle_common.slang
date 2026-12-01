// Shared particle layout. Particle = 64 bytes (4 x float4) stored in a raw byte buffer:
//   [ 0] pos.xyz, remaining life (<= 0 means dead)
//   [16] velocity.xyz, max life
//   [32] color rgba
//   [48] size, gravity.xyz
static const uint kParticleStride = 64;

struct Particle {
    float3 position;
    float life;
    float3 velocity;
    float max_life;
    float4 color;
    float size;
    float3 gravity;
};

Particle load_particle(ByteAddressBuffer buf, uint index) {
    uint base = index * kParticleStride;
    float4 a = asfloat(buf.Load4(base));
    float4 b = asfloat(buf.Load4(base + 16));
    float4 c = asfloat(buf.Load4(base + 32));
    float4 d = asfloat(buf.Load4(base + 48));
    Particle p;
    p.position = a.xyz;
    p.life = a.w;
    p.velocity = b.xyz;
    p.max_life = b.w;
    p.color = c;
    p.size = d.x;
    p.gravity = d.yzw;
    return p;
}

Particle load_particle_rw(RWByteAddressBuffer buf, uint index) {
    uint base = index * kParticleStride;
    float4 a = asfloat(buf.Load4(base));
    float4 b = asfloat(buf.Load4(base + 16));
    float4 c = asfloat(buf.Load4(base + 32));
    float4 d = asfloat(buf.Load4(base + 48));
    Particle p;
    p.position = a.xyz;
    p.life = a.w;
    p.velocity = b.xyz;
    p.max_life = b.w;
    p.color = c;
    p.size = d.x;
    p.gravity = d.yzw;
    return p;
}

void store_particle(RWByteAddressBuffer buf, uint index, Particle p) {
    uint base = index * kParticleStride;
    buf.Store4(base, asuint(float4(p.position, p.life)));
    buf.Store4(base + 16, asuint(float4(p.velocity, p.max_life)));
    buf.Store4(base + 32, asuint(p.color));
    buf.Store4(base + 48, asuint(float4(p.size, p.gravity)));
}

uint pcg_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(uint h) {
    return float(h >> 8u) * (1.0f / 16777216.0f);
}
