#include "volumetric_fog_common.slang"

[[vk::binding(1, 0)]]
Texture3D<float4> in_froxel_scatter;

[[vk::binding(2, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> out_froxel_integrated;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_froxel_integrate(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= froxel_width || gid.y >= froxel_height) {
        return;
    }

    float3 accum_scatter = float3(0.0f, 0.0f, 0.0f);
    float accum_transmittance = 1.0f;

    for (uint z = 0; z < froxel_depth; ++z) {
        float z0 = slice_to_linear_depth(float(z), near_plane, fog_max_distance, froxel_depth);
        float z1 = slice_to_linear_depth(float(z + 1), near_plane, fog_max_distance, froxel_depth);
        float dz = max(z1 - z0, 1e-4f);

        float4 cell = in_froxel_scatter.Load(int4(int(gid.x), int(gid.y), int(z), 0));
        float3 scatter = max(cell.rgb, 0.0f);
        float sigma_t = max(cell.a, 0.0f);

        float slice_trans = exp(-sigma_t * dz);
        float3 slice_integ = (sigma_t > 1e-5f)
                                 ? (scatter - scatter * slice_trans) / sigma_t
                                 : scatter * dz;

        accum_scatter += accum_transmittance * slice_integ;
        accum_transmittance *= slice_trans;

        out_froxel_integrated[uint3(gid.x, gid.y, z)] =
            float4(sanitize_hdr(accum_scatter), clamp(accum_transmittance, 0.0f, 1.0f));
    }
}
