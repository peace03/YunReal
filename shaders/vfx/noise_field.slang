// Item 211 (Phase E1) GPU noise field (render::GpuNoiseField): one FastNoise Lite 2D sample per
// texel into a float buffer, row major. FastNoiseLite.hlsl is the unmodified HLSL port of the same
// commit as the CPU wrapper (yr::noise), so CPU and GPU values agree to float rounding.

#include "../third_party/FastNoiseLite.hlsl"

[[vk::binding(0, 0)]]
cbuffer NoiseFieldConstants {
    int4 ints0;   // seed, noise type, fractal type, octaves
    int4 ints1;   // cellular distance, cellular return, width, height
    float4 f0;    // frequency, lacunarity, gain, weighted strength
    float4 f1;    // ping-pong strength, cellular jitter, step, unused
    float4 origin; // xy: sample (0, 0) position
};

[[vk::binding(1, 0)]] RWStructuredBuffer<float> g_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_noise_field(uint3 id : SV_DispatchThreadID) {
    const int w = ints1.z;
    const int h = ints1.w;
    if (int(id.x) >= w || int(id.y) >= h) return;
    fnl_state s = fnlCreateState(ints0.x);
    s.noise_type = ints0.y;
    s.fractal_type = ints0.z;
    s.octaves = ints0.w;
    s.cellular_distance_func = ints1.x;
    s.cellular_return_type = ints1.y;
    s.frequency = f0.x;
    s.lacunarity = f0.y;
    s.gain = f0.z;
    s.weighted_strength = f0.w;
    s.ping_pong_strength = f1.x;
    s.cellular_jitter_mod = f1.y;
    const float x = origin.x + float(id.x) * f1.z;
    const float y = origin.y + float(id.y) * f1.z;
    g_out[id.y * uint(w) + id.x] = fnlGetNoise2D(s, x, y);
}
