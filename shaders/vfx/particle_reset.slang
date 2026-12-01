// Resets the DrawIndexedIndirect args on the GPU timeline: {index_count=0, instances=1, 0, 0, 0}.
[[vk::binding(0, 0)]]
RWByteAddressBuffer g_indirect;

[shader("compute")]
[numthreads(1, 1, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    g_indirect.Store4(0, uint4(0, 1, 0, 0));
    g_indirect.Store(16, 0);
}
