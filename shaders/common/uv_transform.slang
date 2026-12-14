#ifndef YUNREAL_UV_TRANSFORM_SLANG
#define YUNREAL_UV_TRANSFORM_SLANG

// Runtime material UV transform (PbrMaterialData::uv_transform, `.yun.mat.json` "uv_transform"):
// affine u' = m.x * u + m.y * v + o.x, v' = m.z * u + m.w * v + o.y on top of TEXCOORD_0 (which
// already holds any baked glTF KHR_texture_transform). Identity: m = (1, 0, 0, 1), o = (0, 0).
float2 apply_uv_transform(float2 uv, float4 m, float2 o) {
    return float2(m.x * uv.x + m.y * uv.y, m.z * uv.x + m.w * uv.y) + o;
}

// Tangent-space normal XY sampled in the transformed texture space, brought back to the mesh UV
// frame the vertex tangents describe. The slope is a gradient, so it maps by the transposed linear
// part, in the normal map's (u, -v) axes (green points up the image): (a x - c y, -b x + d y).
// Rotation and mirroring turn it; its length is kept so scaling does not change the relief.
float2 uv_transform_normal_xy(float2 xy, float4 m) {
    float2 r = float2(m.x * xy.x - m.z * xy.y, -m.y * xy.x + m.w * xy.y);
    float len = length(xy);
    float r_len = length(r);
    return r_len > 1e-6f ? r * (len / r_len) : xy;
}

#endif
