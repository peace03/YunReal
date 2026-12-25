#pragma once

// Phase I-4: playback of the engine's baked 2D fluid simulation (render/fluid_texture.hpp).
// The texture array holds 64 looping frames: R = colour mix (heat, shade, dye ratio), G = density,
// BA = motion to the next frame (uv, 0.5 + d / (2 * 0.08)). Two frames are warped towards each other
// along the motion, so slow playback stays smooth.

static const float kFluidMaxMotion = 0.08f; // kVfxFlipbookMaxMotion
static const uint kFluidFrames = 64u;

float2 fluid_motion(float4 s) {
    // 8-bit rounding leaves +-0.5 / 255 around rest: treat it as no motion.
    float2 m = s.ba - 127.5f / 255.0f;
    return m * 2.0f * kFluidMaxMotion;
}

// x: colour mix, y: density. `frame` counts frames (any size), dx / dy are the uv gradients.
float2 fluid_sample(Texture2DArray<float4> tex, SamplerState samp, float2 uv, float frame, float2 dx, float2 dy) {
    float f0 = floor(frame);
    float t = frame - f0;
    uint i0 = uint(int(f0) & 63);
    uint i1 = (i0 + 1u) % kFluidFrames;
    float2 m0 = fluid_motion(tex.SampleGrad(samp, float3(uv, float(i0)), dx, dy));
    float2 m1 = fluid_motion(tex.SampleGrad(samp, float3(uv, float(i1)), dx, dy));
    float2 a = tex.SampleGrad(samp, float3(uv - m0 * t, float(i0)), dx, dy).rg;
    float2 b = tex.SampleGrad(samp, float3(uv + m1 * (1.0f - t), float(i1)), dx, dy).rg;
    return lerp(a, b, t);
}
