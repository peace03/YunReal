// Item 202 vertex animation texture decode (vat_bake.cpp layout): frame f, vertex v at
// frames[f * vertex_count + v] = float4(position xyz, asfloat(octahedral normal: x | y << 16)).

float3 vat_unpack_normal(float w) {
    const uint bits = asuint(w);
    float2 e = float2(float(bits & 0xFFFFu), float(bits >> 16u)) / 65535.0f * 2.0f - 1.0f;
    float3 n = float3(e.x, e.y, 1.0f - abs(e.x) - abs(e.y));
    if (n.z < 0.0f) {
        const float2 s = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
        n.xy = (1.0f - abs(n.yx)) * s;
    }
    return normalize(n);
}

// Looping clip: `frame` wraps into [0, frame_count); blends frame floor and the next one.
float3 vat_sample(StructuredBuffer<float4> frames, uint v, uint vertex_count, uint frame_count, float frame,
                  out float3 normal) {
    const float fc = float(max(frame_count, 1u));
    float f = frame - floor(frame / fc) * fc;
    const uint f0 = min(uint(f), frame_count - 1u);
    const uint f1 = (f0 + 1u) % max(frame_count, 1u);
    const float a = f - float(f0);
    const float4 s0 = frames[f0 * vertex_count + v];
    const float4 s1 = frames[f1 * vertex_count + v];
    normal = normalize(lerp(vat_unpack_normal(s0.w), vat_unpack_normal(s1.w), a));
    return lerp(s0.xyz, s1.xyz, a);
}
