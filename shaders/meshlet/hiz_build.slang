// Hi-Z pyramid: mip 0 copies depth, every further mip keeps the conservative farthest depth
// (MAX for standard Z, MIN for Reversed-Z).
#include "../common/depth.slang"
struct HizConstants {
    uint4 src_dim;
    uint4 dst_dim;
};

[[vk::binding(0, 0)]] ConstantBuffer<HizConstants> g_hiz_params;
[[vk::binding(1, 0)]] Texture2D<float> g_src_depth;
[[vk::binding(2, 0)]] Texture2D<float> g_src_hiz;
[[vk::image_format("r32f")]]
[[vk::binding(3, 0)]] RWTexture2D<float> g_dst;

[shader("compute")][numthreads(8, 8, 1)]
void cs_hiz_copy(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= g_hiz_params.dst_dim.xy)) {
        return;
    }
    g_dst[tid.xy] = g_src_depth.Load(int3(tid.xy, 0));
}

[shader("compute")][numthreads(8, 8, 1)]
void cs_hiz_down(uint3 tid : SV_DispatchThreadID) {
    uint2 dst_dim = g_hiz_params.dst_dim.xy;
    if (any(tid.xy >= dst_dim)) {
        return;
    }
    uint2 src_dim = g_hiz_params.src_dim.xy;
    int2 base = int2(tid.xy * 2u);
    // Odd source sizes: the last destination texel also covers the extra source row/column.
    int2 span = int2(1, 1) + int2((src_dim.x & 1u) != 0u && tid.x == dst_dim.x - 1u ? 1 : 0,
                                  (src_dim.y & 1u) != 0u && tid.y == dst_dim.y - 1u ? 1 : 0);
    int2 last = int2(src_dim) - 1;
    float d = 1.0f - kFarDepth; // nearest possible value, replaced by any farther texel
    for (int y = 0; y <= span.y; ++y) {
        for (int x = 0; x <= span.x; ++x) {
            int2 p = min(base + int2(x, y), last);
            float s = g_src_hiz.Load(int3(p, 0));
            d = depth_closer(s, d) ? d : s;
        }
    }
    g_dst[tid.xy] = d;
}
