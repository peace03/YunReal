#include "rtl_common.slang"
#include "restir_common.slang"
// ReSTIR DI initial candidates (RIS from the tile list, then one visibility ray on the winner) and
// temporal reuse of last frame's final reservoir (velocity reprojection, distance/normal check,
// M capped at 20x). Writes the reservoir (binding 26) and this frame's geometry (binding 24:
// rgb = normal, a = camera distance) for next frame's checks.

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_geom_out;
[[vk::binding(26, 0)]] RWStructuredBuffer<uint2> g_res_out;

static const uint kMaxTileLights = 64u;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= lowres.xy)) return;
    int2 lp = int2(id.xy);
    int2 px = lo_to_full(lp);
    uint pix = lo_index(lp);
    Surface s = load_surface(px);
    if (!s.valid) {
        g_res_out[pix] = pack_reservoir(empty_reservoir());
        g_geom_out[lp] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    g_geom_out[lp] = float4(s.N, s.dist);
    uint seed = pcg_hash(pix ^ pcg_hash(size.z * 0x9E3779B9u));

    Reservoir r = empty_reservoir();
    uint tile = (uint(px.x) / kTileSize) + (uint(px.y) / kTileSize) * tiles.x;
    uint base = tile * (kMaxTileLights + 1u);
    uint count = g_tile_lights[base];
    uint M = light_params.y;
    if (count > 0u) {
        for (uint i = 0u; i < M; ++i) {
            uint li = g_tile_lights[base + 1u + min(uint(rand01(seed) * float(count)), count - 1u)];
            float p = target_pdf(s, li);
            reservoir_update(r, li, p * float(count), p, 1.0f, seed);
        }
    } else {
        r.M = float(M);
    }
    reservoir_finalize(r);
    // Visibility of the initial winner: occluded samples do not spread through reuse.
    if (r.light != kNoLight && r.W > 0.0f) {
        LightGpu l = g_lights[r.light];
        // Same visibility as the shading pass: a point of the emitting sphere (soft shadows), not
        // the centre (a centre test turns penumbrae into hard umbrae).
        if (!light_visible(s, light_sample_pos(l, s.P, seed))) r.W = 0.0f;
    }

    // Temporal reuse.
    if ((light_params.w & 5u) == 5u) {
        float2 uv = pixel_uv(px);
        float2 prev_uv = uv - g_velocity.Load(int3(px, 0));
        if (all(prev_uv > 0.0f) && all(prev_uv < 1.0f)) {
            int2 ppx = min(int2(prev_uv * float2(lowres.xy)), int2(lowres.xy) - 1);
            float4 pg = g_in_a.Load(int3(ppx, 0)); // previous geometry
            float expected = length(prev_camera_pos.xyz - s.P);
            if (pg.a > 0.0f && abs(pg.a - expected) < 0.08f * expected + 0.05f && dot(pg.xyz, s.N) > 0.8f) {
                Reservoir prev = unpack_reservoir(g_reservoirs_in[lo_index(ppx)]);
                if (prev.light != kNoLight && prev.light < light_params.x) {
                    prev.M = min(prev.M, 20.0f * float(max(M, 1u)));
                    Reservoir merged = empty_reservoir();
                    float p0 = r.p_hat;
                    reservoir_update(merged, r.light, p0 * r.W * r.M, p0, r.M, seed);
                    float p1 = target_pdf(s, prev.light);
                    reservoir_update(merged, prev.light, p1 * prev.W * prev.M, p1, prev.M, seed);
                    reservoir_finalize(merged);
                    r = merged;
                }
            }
        }
    }
    g_res_out[pix] = pack_reservoir(r);
}
