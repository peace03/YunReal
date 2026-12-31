// Written for YunReal (not part of "Nobody"): moves texels between maps of a portrait.
[[vk::binding(0, 0)]] Texture2D<float4> input_tex;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> texels;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> output_tex;

uint width() {
    uint w, h;
    input_tex.GetDimensions(w, h);
    return w;
}
[shader("compute")]
[numthreads(8, 8, 1)]
void read_float(uint3 id : SV_DispatchThreadID) {
    const uint w = width();
    if (all(id.xy < uint2(w))) {
        texels[id.y * w + id.x] = asuint(input_tex.Load(int3(id.xy, 0)).x);
    }
}
[shader("compute")]
[numthreads(8, 8, 1)]
void read_unorm8(uint3 id : SV_DispatchThreadID) {
    const uint w = width();
    if (all(id.xy < uint2(w))) {
        const uint4 v = uint4(round(saturate(input_tex.Load(int3(id.xy, 0))) * 255.0));
        texels[id.y * w + id.x] = v.x | (v.y << 8) | (v.z << 16) | (v.w << 24);
    }
}
[shader("compute")]
[numthreads(8, 8, 1)]
void copy_layer(uint3 id : SV_DispatchThreadID) {
    output_tex[id.xy] = input_tex.Load(int3(id.xy, 0));
}
