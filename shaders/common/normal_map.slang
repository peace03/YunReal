#ifndef YUNREAL_NORMAL_MAP_SLANG
#define YUNREAL_NORMAL_MAP_SLANG

// Tangent-space normal of a material normal map sample. Two-channel BC5 maps read blue = 0, which a
// 3-channel tangent normal never stores (it would point into the surface): rebuild Z from XY then.
float3 decode_normal_map(float4 texel) {
    float3 n = texel.xyz * 2.0f - 1.0f;
    if (texel.z < 0.5f / 255.0f) {
        n.z = sqrt(max(0.0f, 1.0f - dot(n.xy, n.xy)));
    }
    return n;
}

#endif
