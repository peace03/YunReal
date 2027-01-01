// Written for YunReal: light that long hair keeps off the skin, baked per texel in six directions of the head's space. The maps of
// Nobody know short hair as one number per texel (hair_shadow_tex); a bob shades the neck from one side only.
#ifndef YR_HAIR_VEIL
#define YR_HAIR_VEIL
#ifdef YR_LONG_HAIR
[[vk::binding(40, 0)]] Texture2DArray<float4> hair_veil_tex;     // layer 0: +x -x +y -y, layer 1: +z -z, open share of the room
[[vk::binding(41, 0)]] ConstantBuffer<Mat4x4> hair_veil_head;    // axes and place of the head

/// Share of the light from direction w (unit, world) that comes through the hair.
float hair_veil(SamplerState s, float2 uv, float3 w) {
    const float4 a = hair_veil_tex.SampleLevel(s, float3(uv, 0.0), 0.0), b = hair_veil_tex.SampleLevel(s, float3(uv, 1.0), 0.0);
    const float3 d = float3(dot(hair_veil_head[0].xyz, w), dot(hair_veil_head[1].xyz, w), dot(hair_veil_head[2].xyz, w));
    return dot(d * d, select(d > 0.0, float3(a.x, a.z, b.x), float3(a.y, a.w, b.y)));
}
float hair_veil_room(SamplerState s, float2 uv) {
    return hair_veil_tex.SampleLevel(s, float3(uv, 1.0), 0.0).z;
}
#define HAIR_VEIL(uv, w) hair_veil(linear_sampler, uv, w)
#define HAIR_VEIL_ROOM(uv) hair_veil_room(linear_sampler, uv)
#else
#define HAIR_VEIL(uv, w) 1.0
#define HAIR_VEIL_ROOM(uv) 1.0
#endif
#endif
