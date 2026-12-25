#include "../common/depth.slang"
static const float PI = 3.14159265358979323846f;

[[vk::binding(0, 0)]]
cbuffer GtaoConstants {
    float4x4 inv_view_proj;
    float4x4 view;
    float4x4 proj;
    float2 inv_resolution;
    uint width;
    uint height;
    float near_plane;
    float far_plane;
    float radius;
    float intensity;
    uint frame_index;
    float min_radius_px;
    uint pad1;
    uint pad2;
};

[[vk::binding(1, 0)]]
Texture2D<float> g_depth_tex;

[[vk::binding(2, 0)]]
Texture2D<float4> g_normal_tex;

[[vk::binding(3, 0)]]
SamplerState g_point_clamp_sampler;

[[vk::binding(4, 0)]]
RWTexture2D<float4> g_out_ao;

float3 reconstruct_view_pos(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    float3 world_p = world_h.xyz / max(abs(world_h.w), 1e-6f);
    return mul(view, float4(world_p, 1.0f)).xyz;
}

float interleaved_gradient_noise(float2 pixel_pos) {
    return frac(52.9829189f * frac(dot(pixel_pos, float2(0.06711056f, 0.00583715f))));
}

float integrate_arc(float h1, float h2, float n) {
    float cos_n = cos(n);
    float sin_n = sin(n);
    float a1 = -cos(2.0f * h1 - n) + cos_n + 2.0f * h1 * sin_n;
    float a2 = -cos(2.0f * h2 - n) + cos_n + 2.0f * h2 * sin_n;
    return 0.25f * (a1 + a2);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }

    float2 uv = (float2(tid.xy) + 0.5f) * inv_resolution;
    float depth = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    if (is_far_depth(depth)) {
        g_out_ao[tid.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    float4 normal_sample = g_normal_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    if (normal_sample.w < 0.1f || dot(normal_sample.xyz, normal_sample.xyz) < 1e-5f) {
        g_out_ao[tid.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    float3 P = reconstruct_view_pos(uv, depth);
    float3 N = normalize(mul((float3x3)view, normalize(normal_sample.xyz)));
#ifdef YR_ORTHOGRAPHIC
    float3 V = float3(0.0f, 0.0f, 1.0f);
#else
    float3 V = normalize(-P);
#endif

#ifdef YR_ORTHOGRAPHIC
    float view_z = 1.0f;
#else
    float view_z = max(-P.z, 0.05f);
#endif
    float proj_scale = abs(proj[1][1]) * 0.5f * float(height);
    float raw_radius_px = (radius * proj_scale) / view_z;
    float screen_radius_px = clamp(raw_radius_px, 3.0f, 48.0f);
    // Distance fade (min_radius_px > 0): below the resolvable size the clamped search spans far
    // more than the world radius on distant slopes; fade to no AO from min_radius_px to a third.
    float fade = 1.0f;
    if (min_radius_px > 0.0f) {
        float lo = min_radius_px / 3.0f;
        fade = saturate((raw_radius_px - lo) / max(min_radius_px - lo, 1e-3f));
        if (fade <= 0.0f) {
            g_out_ao[tid.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
            return;
        }
    }

    // Temporal IGN (Jimenez 2014): shift the pattern each frame so TAA averages slice rotations.
    float2 noise_px = float2(tid.xy) + 5.588238f * float(frame_index & 63u);
    float noise_angle = interleaved_gradient_noise(noise_px) * PI;
    float noise_offset = interleaved_gradient_noise(noise_px + float2(13.0f, 7.0f));

    static const uint kSliceCount = 4;
    static const uint kStepsPerSide = 4;
    float falloff_end = max(radius, 0.05f);
    float falloff_start = falloff_end * 0.25f;

    float visibility_sum = 0.0f;

    for (uint slice = 0; slice < kSliceCount; ++slice) {
        float phi = noise_angle + (float(slice) / float(kSliceCount)) * PI;
        float2 omega = float2(cos(phi), sin(phi));
        float3 dir_vec = float3(omega.x, -omega.y, 0.0f);

        float3 ortho_dir = dir_vec - dot(dir_vec, V) * V;
        float3 axis = normalize(cross(ortho_dir, V));
        float3 proj_n = N - axis * dot(N, axis);
        float proj_n_len = length(proj_n);
        if (proj_n_len < 1e-4f) {
            visibility_sum += 1.0f;
            continue;
        }

        float sign_n = (dot(ortho_dir, proj_n) >= 0.0f) ? 1.0f : -1.0f;
        float cos_n = clamp(dot(proj_n / proj_n_len, V), -1.0f, 1.0f);
        float n_angle = sign_n * acos(cos_n);

        float max_cos_h1 = -1.0f;
        float max_cos_h2 = -1.0f;

        for (uint step = 0; step < kStepsPerSide; ++step) {
            float frac_step = (float(step) + 0.5f + 0.5f * noise_offset) / float(kStepsPerSide);
            float2 step_uv = omega * (frac_step * screen_radius_px) * inv_resolution;

            // Positive side
            float2 uv1 = uv + step_uv;
            if (uv1.x > 0.0f && uv1.x < 1.0f && uv1.y > 0.0f && uv1.y < 1.0f) {
                float d1 = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv1, 0.0f);
                if (!is_far_depth(d1)) {
                    float3 S1 = reconstruct_view_pos(uv1, d1) - P;
                    float dist1 = length(S1);
                    if (dist1 > 1e-4f) {
                        float cos_h = dot(S1 / dist1, V);
                        float weight = clamp((falloff_end - dist1) / max(falloff_end - falloff_start, 1e-4f), 0.0f, 1.0f);
                        max_cos_h1 = max(max_cos_h1, lerp(-1.0f, cos_h, weight));
                    }
                }
            }

            // Negative side
            float2 uv2 = uv - step_uv;
            if (uv2.x > 0.0f && uv2.x < 1.0f && uv2.y > 0.0f && uv2.y < 1.0f) {
                float d2 = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv2, 0.0f);
                if (!is_far_depth(d2)) {
                    float3 S2 = reconstruct_view_pos(uv2, d2) - P;
                    float dist2 = length(S2);
                    if (dist2 > 1e-4f) {
                        float cos_h = dot(S2 / dist2, V);
                        float weight = clamp((falloff_end - dist2) / max(falloff_end - falloff_start, 1e-4f), 0.0f, 1.0f);
                        max_cos_h2 = max(max_cos_h2, lerp(-1.0f, cos_h, weight));
                    }
                }
            }
        }

        float h1 = n_angle + max(-acos(clamp(max_cos_h2, -1.0f, 1.0f)) - n_angle, -0.5f * PI);
        float h2 = n_angle + min( acos(clamp(max_cos_h1, -1.0f, 1.0f)) - n_angle,  0.5f * PI);
        visibility_sum += proj_n_len * integrate_arc(h1, h2, n_angle);
    }

    float ao = clamp(visibility_sum / float(kSliceCount), 0.0f, 1.0f);
    ao = clamp(pow(ao, max(intensity, 0.01f)), 0.0f, 1.0f);
    if (min_radius_px > 0.0f) {
        ao = lerp(1.0f, ao, fade);
    }
    g_out_ao[tid.xy] = float4(ao, ao, ao, 1.0f);
}
