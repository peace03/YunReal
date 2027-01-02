// YunReal (not part of the Nobody port): teeth, gums, tongue, body and clothes of a virtual person, lit by the three
// area lights of the frame taken as far lights. Uses the scene constants and types of the Nobody shaders.
#include "nobody_common.slang"

struct SceneData {
    Mat4x4 vp;
    Mat4x4 vp_previous;
    float3 eye;
    float frame;
    float3 right;
    float tan_half_fov;
    float3 up;
    float aspect;
    float3 forward;
    float portrait;
    float2 screen;
    float exposure;
    float backdrop_level;
    float4 debug_view;
    float4 temporal;
    Array<AreaLight, 3> lights;
    Array<ShadowView, 32> g;
    float2 jitter;
    float pay;
    float counter;
    float focus_distance;
    float aperture;
    float2 jitter_previous;
    float oil;
    float relief;
    float checkerboard;
    float still_frames;
};
[[vk::binding(0, 0)]] ConstantBuffer<SceneData> S;
[[vk::binding(1, 0)]] ConstantBuffer<Mat4x4> head_matrix;

struct ExtraVarying {
    float4 clip : SV_Position;
    float3 p : TEXCOORD0;
    float3 n : TEXCOORD1;
    float4 material : TEXCOORD2; // linear albedo, gloss
    float4 now : TEXCOORD3;
    float4 before : TEXCOORD4;
};

[shader("vertex")]
ExtraVarying extra_vs(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float4 material : TEXCOORD2, float3 once : TEXCOORD3) {
    let world = (head_matrix * float4(p, 1.0)).xyz;
    ExtraVarying v;
    v.p = world;
    v.n = (head_matrix * float4(n, 0.0)).xyz;
    v.material = material;
    v.now = S.vp * float4(world, 1.0);
    v.before = S.vp_previous * float4((head_matrix * float4(once, 1.0)).xyz, 1.0);
    v.clip = v.now;
    return v;
}

struct ExtraOutput {
    float4 colour : SV_Target0;
    float2 motion : SV_Target1;
};

[shader("fragment")]
float4 extra_matte_fs(ExtraVarying v) : SV_Target0 {
    return float4(1.0);
}

[shader("fragment")]
ExtraOutput extra_fs(ExtraVarying v) {
    let view = normalize(S.eye - v.p);
    var n = normalize(v.n);
    // Turn the normal to the side of the triangle that is seen. Testing the smooth normal against the view instead turns it
    // over along silhouettes and grazing surfaces, which draws black lines (the top of the tongue seen from the front).
    var face = cross(ddx(v.p), ddy(v.p));
    if (dot(face, view) < 0.0) {
        face = -face;
    }
    if (dot(n, face) < 0.0) {
        n = -n;
    }
    let gloss = v.material.w;
    let power = exp2(2.0 + 8.0 * gloss);
    var diffuse = float3(0.0);
    var shine = float3(0.0);
    for (var i = 0u; i < 3u; i++) {
        let d = S.lights[i].m - v.p;
        let r2 = dot(d, d);
        let l = d * rsqrt(r2);
        let flux = S.lights[i].L * (S.lights[i].area / (r2 + 0.32 * S.lights[i].area));
        let facing = max(dot(n, l), 0.0);
        diffuse += flux * facing;
        let h = normalize(l + view);
        shine += flux * facing * pow(max(dot(n, h), 0.0), power) * (power + 8.0) / (8.0 * 3.14159265);
    }
    // A little light from everywhere, more from above.
    let ambient = (S.lights[0].L + S.lights[1].L + S.lights[2].L) * 0.004 * (1.0 + 0.5 * n.y);
    ExtraOutput o;
    o.colour = float4(v.material.xyz * (diffuse / 3.14159265 + ambient) + shine * (0.04 * gloss), 1.0);
    o.motion = (v.now.xy / v.now.w - v.before.xy / v.before.w) * float2(0.5, -0.5) + (S.jitter - S.jitter_previous) / S.screen;
    return o;
}
