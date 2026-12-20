// Item 204 (Phase D1-b) experiment: Vulkan compute port of the NeDO learned optimizer inference
// (zhojyu/nedo, Apache-2.0, commit 7fdfb8c: nedo/nn/network.py LearnedOptimizer(width 96, depth 1)
// and nedo/solver/solver.py time stepping without DAT / contacts) on the soft tissue tetrahedra.
// Energy per step: inertia (relative damping like the XPBD solver) + stable Neo-Hookean tets whose
// rest shape is this frame's skinned shape (volume target per tet) + goal springs + core capsule
// penalty; pinned nodes follow their target. Per iteration three dispatches:
//   cs_nedo_grad   (one group per region): finish the previous iteration (pooled scale head,
//                  log-scale update, apply update, history) then energy gradient, free-node RMS
//   cs_nedo_encode (8 nodes per group): 9 features -> input encoder (9-96-96 SiLU) -> norm1
//   cs_nedo_block  (8 nodes per group): neighbour mean graph block, MLP 96-384-96 GELU, output
//                  norm, direction head (96-96-3 SiLU, tanh)
// Weights: one float buffer in nedo_extract.py order, Linear matrices transposed to [in][out].

static const uint W = 96;
static const uint H = 384;
static const uint NB = 8;
static const float TINY = 1.1754943508222875e-38;

struct Constants {
    uint4 counts;   // x nodes, y tets, z regions, w mode (0 grad, 1 finish + grad, 2 finish + end)
    float4 phys;    // x dt, y relative damping factor exp(-rate dt), z goal omega^2, w core k
    float4 lame;    // x mu, y lambda, z max log scale
    uint4 woff0;    // enc0 w, enc0 b, enc2 w, enc2 b
    uint4 woff1;    // n1 w, n1 b, proj w, proj b
    uint4 woff2;    // n2 w, n2 b, mlp0 w, mlp0 b
    uint4 woff3;    // mlp2 w, mlp2 b, out w, out b
    uint4 woff4;    // dir0 w, dir0 b, dir2 w, dir2 b
    uint4 woff5;    // sc0 w, sc0 b, sc2 w, sc2 b
};

struct Node {
    uint4 info;     // x region, y pinned, z incidence begin, w incidence count
    uint4 graph;    // x neighbour begin, y neighbour count, z, w
    float4 mass;    // x kg
};

struct TetRest {
    float4 c0, c1, c2; // columns of Dm^-1 (rest = skinned shape, fibre-contracted)
    float4 v;          // x rest volume, y volume target ratio
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> g_c;
[[vk::binding(1, 0)]] StructuredBuffer<float> g_w;
[[vk::binding(2, 0)]] StructuredBuffer<Node> g_node;
[[vk::binding(3, 0)]] StructuredBuffer<uint2> g_inc;      // (tet, corner)
[[vk::binding(4, 0)]] StructuredBuffer<uint> g_nbr;
[[vk::binding(5, 0)]] StructuredBuffer<uint4> g_tet;
[[vk::binding(6, 0)]] StructuredBuffer<uint4> g_region;   // x node begin, y node count
[[vk::binding(7, 0)]] StructuredBuffer<float4> g_target;  // per node: xyz target, w unused
[[vk::binding(8, 0)]] StructuredBuffer<float4> g_tvel;    // per node: target velocity
[[vk::binding(9, 0)]] StructuredBuffer<TetRest> g_trest;
[[vk::binding(10, 0)]] StructuredBuffer<float4> g_caps;   // per region: a (w radius), b
[[vk::binding(11, 0)]] RWStructuredBuffer<float4> g_x;    // positions
[[vk::binding(12, 0)]] RWStructuredBuffer<float4> g_v;    // velocities
[[vk::binding(13, 0)]] RWStructuredBuffer<float4> g_y;    // candidate
[[vk::binding(14, 0)]] RWStructuredBuffer<float4> g_inert;
[[vk::binding(15, 0)]] RWStructuredBuffer<float4> g_raw;  // masked gradient of this iteration
[[vk::binding(16, 0)]] RWStructuredBuffer<float4> g_hist; // 2 per node: last gradient, last update
[[vk::binding(17, 0)]] RWStructuredBuffer<float4> g_rstat; // 2 per region: (rms), log scale xyz
[[vk::binding(18, 0)]] RWStructuredBuffer<float> g_act;   // 3 x 96 per node: h0, n1, hn
[[vk::binding(19, 0)]] RWStructuredBuffer<float4> g_dir;

float soft_clip(float v) { return 10.0f * tanh(v / 10.0f); }
float silu(float x) { return x / (1.0f + exp(-x)); }
float erf_approx(float x) { // Abramowitz-Stegun 7.1.26, |err| < 1.5e-7
    const float s = sign(x);
    const float a = abs(x);
    const float t = 1.0f / (1.0f + 0.3275911f * a);
    const float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * exp(-a * a);
    return s * y;
}
float gelu(float x) { return 0.5f * x * (1.0f + erf_approx(x * 0.70710678118654752f)); }

// ---------------------------------------------------------------- per-region gradient / finish
groupshared float s_red[256];
groupshared float s_pool[W];
groupshared float s_hid[W];
groupshared float s_ctrl[3];

float3 node_gradient(uint i) {
    const Node nd = g_node[i];
    const float dt = g_c.phys.x;
    const float3 y = g_y[i].xyz;
    float3 g = nd.mass.x * (y - g_inert[i].xyz) / (dt * dt);
    g += nd.mass.x * g_c.phys.z * (y - g_target[i].xyz);
    const float mu = g_c.lame.x, lam = g_c.lame.y;
    for (uint k = 0; k < nd.info.w; ++k) {
        const uint2 inc = g_inc[nd.info.z + k];
        const uint4 t = g_tet[inc.x];
        const TetRest r = g_trest[inc.x];
        const float3 x0 = g_y[t.x].xyz;
        const float3 e1 = g_y[t.y].xyz - x0, e2 = g_y[t.z].xyz - x0, e3 = g_y[t.w].xyz - x0;
        // F = Ds * Dm^-1, columns f0..f2
        const float3 f0 = e1 * r.c0.x + e2 * r.c0.y + e3 * r.c0.z;
        const float3 f1 = e1 * r.c1.x + e2 * r.c1.y + e3 * r.c1.z;
        const float3 f2 = e1 * r.c2.x + e2 * r.c2.y + e3 * r.c2.z;
        const float3 c0 = cross(f1, f2), c1 = cross(f2, f0), c2 = cross(f0, f1);
        const float pressure = lam * (dot(f0, c0) - r.v.y - mu / lam);
        const float3 p0 = mu * f0 + pressure * c0, p1 = mu * f1 + pressure * c1, p2 = mu * f2 + pressure * c2;
        // H = V * P * Dm^-T: column j of H = V * (p0 * Dm^-1[j][0] + p1 * Dm^-1[j][1] + p2 * Dm^-1[j][2])
        const float3 gj = r.v.x * (p0 * r.c0.x + p1 * r.c1.x + p2 * r.c2.x);
        const float3 gk = r.v.x * (p0 * r.c0.y + p1 * r.c1.y + p2 * r.c2.y);
        const float3 gl = r.v.x * (p0 * r.c0.z + p1 * r.c1.z + p2 * r.c2.z);
        g += inc.y == 0u ? -(gj + gk + gl) : inc.y == 1u ? gj : inc.y == 2u ? gk : gl;
    }
    const float4 ca = g_caps[nd.info.x * 2u], cb = g_caps[nd.info.x * 2u + 1u];
    const float3 ab = cb.xyz - ca.xyz;
    const float len2 = dot(ab, ab);
    const float s = len2 > 0.0f ? clamp(dot(y - ca.xyz, ab) / len2, 0.0f, 1.0f) : 0.0f;
    const float3 d = y - (ca.xyz + s * ab);
    const float dl = length(d);
    if (dl < ca.w && dl > 1e-9f) {
        g -= g_c.phys.w * (ca.w - dl) * (d / dl);
    }
    return g;
}

[shader("compute")]
[numthreads(256, 1, 1)]
void cs_nedo_grad(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    const uint region = gid.x;
    const uint begin = g_region[region].x, count = g_region[region].y;
    const uint t = tid.x;
    const uint mode = g_c.counts.w;
    if (mode != 0u) {
        // Finish the previous iteration: pooled output-norm features -> scale head -> log scale.
        if (t < W) {
            float acc = 0.0f;
            for (uint i = 0; i < count; ++i) acc += g_act[(begin + i) * 3u * W + 2u * W + t];
            s_pool[t] = acc / float(max(count, 1u));
        }
        GroupMemoryBarrierWithGroupSync();
        if (t < W) {
            float a = g_w[g_c.woff5.y + t];
            for (uint k = 0; k < W; ++k) a += g_w[g_c.woff5.x + k * W + t] * s_pool[k];
            s_hid[t] = silu(a);
        }
        GroupMemoryBarrierWithGroupSync();
        if (t < 3u) {
            float a = g_w[g_c.woff5.w + t];
            for (uint k = 0; k < W; ++k) a += g_w[g_c.woff5.z + k * 3u + t] * s_hid[k];
            s_ctrl[t] = 2.0f * tanh(a / 2.0f) - 1.0f;
        }
        GroupMemoryBarrierWithGroupSync();
        float3 ls = g_rstat[region * 2u + 1u].xyz;
        ls = min(max(ls + float3(s_ctrl[0], s_ctrl[1], s_ctrl[2]), float3(-20.0f)), float3(g_c.lame.z));
        const float3 scale = exp(ls);
        for (uint i = t; i < count; i += 256u) {
            const uint n = begin + i;
            const float3 y = g_y[n].xyz;
            float3 p = y + scale * g_dir[n].xyz;
            if (g_node[n].info.y != 0u) p = g_target[n].xyz;
            g_hist[n * 2u] = g_raw[n];
            g_hist[n * 2u + 1u] = float4(p - y, 0.0f);
            g_y[n] = float4(p, 0.0f);
        }
        AllMemoryBarrierWithGroupSync();
        if (t == 0u) g_rstat[region * 2u + 1u] = float4(ls, 0.0f);
        if (mode == 2u) { // end of the step: velocity and position
            for (uint i = t; i < count; i += 256u) {
                const uint n = begin + i;
                const float3 y = g_y[n].xyz;
                g_v[n] = float4((y - g_x[n].xyz) / g_c.phys.x, 0.0f);
                g_x[n] = float4(y, 0.0f);
            }
            return;
        }
    }
    // Energy gradient (pinned masked) and the free-node RMS (network.free_rms).
    float peak = 0.0f;
    for (uint i = t; i < count; i += 256u) {
        const uint n = begin + i;
        float3 g = float3(0.0f);
        if (g_node[n].info.y == 0u) g = node_gradient(n);
        g_raw[n] = float4(g, 0.0f);
        peak = max(peak, max(abs(g.x), max(abs(g.y), abs(g.z))));
    }
    s_red[t] = peak;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (t < s) s_red[t] = max(s_red[t], s_red[t + s]);
        GroupMemoryBarrierWithGroupSync();
    }
    peak = s_red[0];
    GroupMemoryBarrierWithGroupSync();
    const float denom = peak > 0.0f ? peak : 1.0f;
    float sq = 0.0f, free_count = 0.0f;
    for (uint i = t; i < count; i += 256u) {
        const uint n = begin + i;
        const float3 sc = g_raw[n].xyz / denom;
        sq += dot(sc, sc);
        free_count += g_node[n].info.y == 0u ? 1.0f : 0.0f;
    }
    s_red[t] = sq;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (t < s) s_red[t] += s_red[t + s];
        GroupMemoryBarrierWithGroupSync();
    }
    const float sum_sq = s_red[0];
    GroupMemoryBarrierWithGroupSync();
    s_red[t] = free_count;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128u; s > 0u; s >>= 1u) {
        if (t < s) s_red[t] += s_red[t + s];
        GroupMemoryBarrierWithGroupSync();
    }
    if (t == 0u) {
        const float cnt = max(s_red[0] * 3.0f, 1.0f);
        const float rms = max(peak * sqrt(max(sum_sq / cnt, TINY)), TINY);
        g_rstat[region * 2u] = float4(rms, 0.0f, 0.0f, 0.0f);
    }
}

// ---------------------------------------------------------------- per-node network (8 per group)
groupshared float s_a[NB][W];
groupshared float s_b[NB][W];
groupshared float s_h[NB][H];
groupshared float s_stat[NB][2];

void layer_norm(uint t, uint wo, uint bo) { // s_b <- LN(s_a)
    if (t < NB) {
        float m = 0.0f;
        for (uint k = 0; k < W; ++k) m += s_a[t][k];
        m /= float(W);
        float v = 0.0f;
        for (uint k = 0; k < W; ++k) {
            const float d = s_a[t][k] - m;
            v += d * d;
        }
        s_stat[t][0] = m;
        s_stat[t][1] = 1.0f / sqrt(v / float(W) + 1e-5f);
    }
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j = 0; j < NB; ++j) s_b[j][t] = (s_a[j][t] - s_stat[j][0]) * s_stat[j][1] * g_w[wo + t] + g_w[bo + t];
    GroupMemoryBarrierWithGroupSync();
}

[shader("compute")]
[numthreads(96, 1, 1)]
void cs_nedo_encode(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    const uint t = tid.x;
    const uint first = gid.x * NB;
    const uint nodes = min(NB, g_c.counts.x - first);
    if (t < NB * 9u) { // features into s_h[j][0..8]
        const uint j = t / 9u, c = t % 9u;
        const uint n = min(first + j, g_c.counts.x - 1u); // tail lanes repeat the last node
        const uint region = g_node[n].info.x;
        const bool pinned = g_node[n].info.y != 0u;
        const float rms = g_rstat[region * 2u].x;
        const uint axis = c % 3u;
        float f;
        if (c < 3u) {
            f = soft_clip(g_raw[n][axis] / rms);
        } else if (c < 6u) {
            f = pinned ? 0.0f : soft_clip(g_hist[n * 2u][axis] / rms);
        } else {
            const float scale = max(exp(g_rstat[region * 2u + 1u][axis]), TINY);
            f = pinned ? 0.0f : soft_clip(g_hist[n * 2u + 1u][axis] / scale);
        }
        s_h[j][c] = f;
    }
    GroupMemoryBarrierWithGroupSync();
    float acc[NB];
    [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff0.y + t];
    for (uint k = 0; k < 9u; ++k) {
        const float w = g_w[g_c.woff0.x + k * W + t];
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_h[j][k];
    }
    [unroll] for (uint j = 0; j < NB; ++j) s_b[j][t] = silu(acc[j]);
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff0.w + t];
    for (uint k = 0; k < W; ++k) {
        const float w = g_w[g_c.woff0.z + k * W + t];
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_b[j][k];
    }
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j = 0; j < NB; ++j) {
        s_a[j][t] = acc[j];
        if (j < nodes) g_act[(first + j) * 3u * W + t] = acc[j]; // h0
    }
    GroupMemoryBarrierWithGroupSync();
    layer_norm(t, g_c.woff1.x, g_c.woff1.y);
    for (uint j = 0; j < nodes; ++j) g_act[(first + j) * 3u * W + W + t] = s_b[j][t]; // n1
}

[shader("compute")]
[numthreads(96, 1, 1)]
void cs_nedo_block(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    const uint t = tid.x;
    const uint first = gid.x * NB;
    const uint nodes = min(NB, g_c.counts.x - first);
    [unroll] for (uint j = 0; j < NB; ++j) { // neighbour mean of n1 (self loop included)
        const Node nd = g_node[min(first + j, g_c.counts.x - 1u)];
        float m = 0.0f;
        for (uint k = 0; k < nd.graph.y; ++k) m += g_act[g_nbr[nd.graph.x + k] * 3u * W + W + t];
        s_b[j][t] = m / float(max(nd.graph.y, 1u));
    }
    GroupMemoryBarrierWithGroupSync();
    float acc[NB];
    [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff1.w + t];
    for (uint k = 0; k < W; ++k) {
        const float w = g_w[g_c.woff1.z + k * W + t];
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_b[j][k];
    }
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j = 0; j < NB; ++j) s_a[j][t] = g_act[min(first + j, g_c.counts.x - 1u) * 3u * W + t] + acc[j]; // x1
    GroupMemoryBarrierWithGroupSync();
    layer_norm(t, g_c.woff2.x, g_c.woff2.y); // s_b = norm2(x1)
    for (uint q = 0; q < 4u; ++q) {
        const uint o = t + q * W;
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff2.w + o];
        for (uint k = 0; k < W; ++k) {
            const float w = g_w[g_c.woff2.z + k * H + o];
            [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_b[j][k];
        }
        [unroll] for (uint j = 0; j < NB; ++j) s_h[j][o] = gelu(acc[j]);
    }
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff3.y + t];
    for (uint k = 0; k < H; ++k) {
        const float w = g_w[g_c.woff3.x + k * W + t];
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_h[j][k];
    }
    [unroll] for (uint j = 0; j < NB; ++j) s_a[j][t] += acc[j]; // x2
    GroupMemoryBarrierWithGroupSync();
    layer_norm(t, g_c.woff3.z, g_c.woff3.w); // s_b = output_norm(x2) = hn
    for (uint j = 0; j < nodes; ++j) g_act[(first + j) * 3u * W + 2u * W + t] = s_b[j][t];
    [unroll] for (uint j = 0; j < NB; ++j) acc[j] = g_w[g_c.woff4.y + t];
    for (uint k = 0; k < W; ++k) {
        const float w = g_w[g_c.woff4.x + k * W + t];
        [unroll] for (uint j = 0; j < NB; ++j) acc[j] += w * s_b[j][k];
    }
    [unroll] for (uint j = 0; j < NB; ++j) s_a[j][t] = silu(acc[j]);
    GroupMemoryBarrierWithGroupSync();
    if (t < NB * 3u) {
        const uint j = t / 3u, c = t % 3u;
        float a = g_w[g_c.woff4.w + c];
        for (uint k = 0; k < W; ++k) a += g_w[g_c.woff4.z + k * 3u + c] * s_a[j][k];
        if (j < nodes) g_dir[first + j][c] = tanh(a);
    }
}

// ---------------------------------------------------------------- step begin (per node)
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_nedo_begin(uint3 id : SV_DispatchThreadID) {
    const uint n = id.x;
    if (n >= g_c.counts.x) return;
    const float3 tv = g_tvel[n].xyz;
    float3 inert = g_x[n].xyz + g_c.phys.x * (tv + g_c.phys.y * (g_v[n].xyz - tv));
    if (g_node[n].info.y != 0u) inert = g_target[n].xyz;
    g_inert[n] = float4(inert, 0.0f);
    g_y[n] = float4(inert, 0.0f);
}
