// Written for YunReal: how the skin shaders of "Nobody" read a person's maps.
// YR_COMPACT: height = 512 x 512 half floats plus a BC5 rest for the two finest mips (two layers per slice), colours in BC7,
// the parameter tiles and the crease moments in textures of their own. portrait_compact.cpp writes them.
// The full maps are 2048 texels wide in both forms (kSkinMapSize).
// YR_POOL_CELLS: skin_nodes and skin_cells belong to the pool, the person's dome table is skin_dome.
[[vk::binding(1, 1)]] SamplerState skin_sampler;
#ifdef YR_COMPACT
[[vk::binding(3, 1)]] Texture2D<float4> skin_colour_tex;
[[vk::binding(2, 1)]] Texture2DArray<float4> skin_height_coarse;
[[vk::binding(6, 1)]] Texture2DArray<float4> skin_height_fine;
[[vk::binding(7, 1)]] ConstantBuffer<Array<float4, 2>> skin_height_scale;
[[vk::binding(8, 1)]] Texture2D<float4> skin_moment_tex;
[[vk::binding(9, 1)]] Texture2D<float4> skin_param_tex;
[[vk::binding(11, 1)]] Texture2D<float4> skin_block_tex;

float fine_height(float2 v, int layer) {
    // 128 of 255 stands for 0.
    return ((layer & 1) == 0 ? v.x : v.y) * (255.0 / 127.0) - 128.0 / 127.0;
}
float skin_height_grad(float2 uv, int layer, float2 gx, float2 gy) {
    return skin_height_coarse.SampleGrad(skin_sampler, float3(uv, layer), gx, gy).x +
           skin_height_scale[layer >> 2][layer & 3] * fine_height(skin_height_fine.SampleGrad(skin_sampler, float3(uv, layer >> 1), gx, gy).xy, layer);
}
float skin_height_level(float2 uv, int layer, float lod) {
    return skin_height_coarse.SampleLevel(skin_sampler, float3(uv, layer), max(0.0, lod - 2.0)).x +
           skin_height_scale[layer >> 2][layer & 3] * fine_height(skin_height_fine.SampleLevel(skin_sampler, float3(uv, layer >> 1), lod).xy, layer);
}
float4 skin_colour_grad(float2 uv, float2 gx, float2 gy) {
    return skin_colour_tex.SampleGrad(skin_sampler, uv, gx, gy);
}
float4 skin_colour_level(float2 uv, float lod) {
    return skin_colour_tex.SampleLevel(skin_sampler, uv, lod);
}
/// `uv` addresses the lower right quarter of the full map.
float4 skin_moment(float2 uv, float2 gx, float2 gy) {
    return skin_moment_tex.SampleGrad(skin_sampler, 2.0 * uv - 1.0, 2.0 * gx, 2.0 * gy);
}
/// Eight tiles in the upper half of the full map.
float4 skin_param(float2 uv) {
    return skin_param_tex.SampleLevel(skin_sampler, float2(uv.x, 2.0 * uv.y), 0.0);
}
/// Texel of the 488 x 488 block of portrait offsets.
float4 skin_face_offset(float2 texel) {
    return skin_block_tex.SampleLevel(skin_sampler, texel / float2(textureDimensions(skin_block_tex)), 0.0);
}
#else
[[vk::binding(2, 1)]] Texture2DArray<float4> skin_height_layers;
[[vk::binding(3, 1)]] Texture2DArray<float4> skin_colour_layers;

float skin_height_grad(float2 uv, int layer, float2 gx, float2 gy) {
    return skin_height_layers.SampleGrad(skin_sampler, float3(uv, layer), gx, gy).x;
}
float skin_height_level(float2 uv, int layer, float lod) {
    return skin_height_layers.SampleLevel(skin_sampler, float3(uv, layer), lod).x;
}
float4 skin_colour_grad(float2 uv, float2 gx, float2 gy) {
    return skin_colour_layers.SampleGrad(skin_sampler, float3(uv, 0), gx, gy);
}
float4 skin_colour_level(float2 uv, float lod) {
    return skin_colour_layers.SampleLevel(skin_sampler, float3(uv, 0), lod);
}
float4 skin_moment(float2 uv, float2 gx, float2 gy) {
    return skin_colour_layers.SampleGrad(skin_sampler, float3(uv, 1), gx, gy);
}
float4 skin_param(float2 uv) {
    return skin_colour_layers.SampleLevel(skin_sampler, float3(uv, 1), 0.0);
}
float4 skin_face_offset(float2 texel) {
    return skin_colour_layers.SampleLevel(skin_sampler, float3((float2(1040.0) + texel) / 2048.0, 2), 0.0);
}
#endif

[[vk::binding(4, 1)]] StructuredBuffer<uint> skin_nodes;
[[vk::binding(5, 1)]] StructuredBuffer<uint4> skin_cells;
#ifdef YR_POOL_CELLS
[[vk::binding(10, 1)]] StructuredBuffer<uint> skin_dome;
uint dome_word(uint i) { // the table starts at kbBas() when it lies behind the person's own nodes
    return skin_dome[i - kbBas()];
}
#else
uint dome_word(uint i) {
    return skin_nodes[i];
}
#endif
