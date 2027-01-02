// YunReal (not part of the Nobody port): lays a portrait person over the picture of the engine.
// The coverage is what the portrait's depth buffer saw (skin, eyes), the share of the hair strands, and the extra mesh; the portrait is drawn over a
// black backdrop, so its picture already is multiplied by the coverage.

[[vk::binding(0, 0)]] Texture2D<float> person_depth;
[[vk::binding(1, 0)]] Texture2D<float4> person_colour;
[[vk::binding(2, 0)]] Texture2D<float4> person_matte;
[[vk::binding(3, 0)]] Texture2D<float> scene_depth;
[[vk::binding(4, 0)]] ConstantBuffer<float4> composite_limit; // x: scene depth nearer than this hides the person

[shader("vertex")]
float4 full_vs(uint i : SV_VulkanVertexID) : SV_Position {
    return float4(float((i << 1) & 2) * 2.0 - 1.0, float(i & 2) * 2.0 - 1.0, 0.0, 1.0);
}

[shader("fragment")]
float4 matte_fs(float4 p : SV_Position) : SV_Target0 {
    return float4(person_depth.Load(int3(int2(p.xy), 0)) > 0.0 ? 1.0 : 0.0);
}

[shader("fragment")]
float4 composite_fs(float4 p : SV_Position) : SV_Target0 {
    uint2 size, scene;
    person_matte.GetDimensions(size.x, size.y);
    scene_depth.GetDimensions(scene.x, scene.y);
    let at = int2(p.xy);
    if (scene_depth.Load(int3(int2(p.xy / float2(size) * float2(scene)), 0)) > composite_limit.x) {
        discard;
    }
    // A one pixel tent over the binary coverage.
    float covered = 4.0 * person_matte.Load(int3(at, 0)).r;
    for (int k = 0; k < 4; k++) {
        let step = int2(k < 2 ? (k * 2 - 1) : 0, k < 2 ? 0 : (k * 2 - 5));
        covered += person_matte.Load(int3(clamp(at + step, int2(0), int2(size) - 1), 0)).r;
    }
    return float4(person_colour.Load(int3(at, 0)).rgb, covered / 8.0);
}
