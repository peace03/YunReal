#ifndef YUNREAL_NORMAL_MAP_SLANG
#define YUNREAL_NORMAL_MAP_SLANG

// Tangent-space normal of a material normal map sample. `two_channel` marks a BC5 map (set by the CPU
// from the texture format): only X and Y are stored, so Z is rebuilt. Texel values never decide.
float3 decode_normal_map(float4 texel, bool two_channel) {
    float3 n = texel.xyz * 2.0f - 1.0f;
    if (two_channel) {
        n.z = sqrt(max(0.0f, 1.0f - dot(n.xy, n.xy)));
    }
    return n;
}

#endif
