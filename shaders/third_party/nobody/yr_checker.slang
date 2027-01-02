// YunReal (not part of the Nobody port): fills the half of the skin picture that the checkerboard mode of skin.slang did
// not shade. Every missing pixel has its four direct neighbours shaded; those on the same surface count. The temporal
// anti-aliasing then sees the other half the next frame.

[[vk::binding(0, 0)]] Texture2D<float4> half_scene;
[[vk::binding(1, 0)]] Texture2D<float2> half_motion;
[[vk::binding(2, 0)]] Texture2D<float> checker_depth;

struct Filled {
    float4 colour : SV_Target0;
    float2 motion : SV_Target1;
};

[shader("vertex")]
float4 full_vs(uint i : SV_VulkanVertexID) : SV_Position {
    return float4(float((i << 1) & 2) * 2.0 - 1.0, float(i & 2) * 2.0 - 1.0, 0.0, 1.0);
}

Filled fill(float4 position, int phase) {
    int2 size;
    checker_depth.GetDimensions(size.x, size.y);
    let at = int2(position.xy);
    Filled o;
    if ((at.x & 1) == ((at.y + phase) & 1)) {
        o.colour = half_scene.Load(int3(at.x >> 1, at.y, 0));
        o.motion = half_motion.Load(int3(at.x >> 1, at.y, 0));
        return o;
    }
    let depth = checker_depth.Load(int3(at, 0));
    let steps = int2[4](int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1));
    var colour = float4(0.0);
    var motion = float2(0.0);
    var total = 0.0;
    for (int k = 0; k < 4; k++) {
        let q = at + steps[k];
        if (any(q < 0) || any(q >= size)) {
            continue;
        }
        let other = checker_depth.Load(int3(q, 0));
        let w = exp(-200.0 * abs(other - depth) / max(max(other, depth), 1e-6)) + 1e-5;
        colour += w * half_scene.Load(int3(q.x >> 1, q.y, 0));
        motion += w * half_motion.Load(int3(q.x >> 1, q.y, 0));
        total += w;
    }
    o.colour = colour / total;
    o.motion = motion / total;
    return o;
}

[shader("fragment")]
Filled fill_odd_fs(float4 p : SV_Position) {
    return fill(p, 1);
}

[shader("fragment")]
Filled fill_even_fs(float4 p : SV_Position) {
    return fill(p, 2);
}
