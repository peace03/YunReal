// Phase G4-c: software versions of tlas_closest / tlas_any for GPUs without ray query. A two-level
// BVH in storage buffers (C++: soft_ray_scene.hpp): instance tree -> mesh trees -> triangles.
// Same t range and front-face rule as the hardware path: object-space winding, counter-clockwise
// seen from the ray origin = front.

struct SoftNode {
    float3 lo;
    uint first; // leaf: first item, inner: left child (right = first + 1)
    float3 hi;
    uint count; // 0 = inner
};

struct SoftTri {
    float4 v0;
    float4 e1;
    float4 e2;
};

struct SoftInstance {
    float4 row0; // world -> object
    float4 row1;
    float4 row2;
    uint node_base;
    uint tri_base;
    uint material;
    uint pad;
};

[[vk::binding(8, 0)]] StructuredBuffer<SoftNode> g_soft_nodes;
[[vk::binding(28, 0)]] StructuredBuffer<SoftTri> g_soft_tris;
[[vk::binding(29, 0)]] StructuredBuffer<SoftNode> g_soft_top;
[[vk::binding(30, 0)]] StructuredBuffer<SoftInstance> g_soft_instances;

static const uint kSoftStack = 32u;      // tree depth is capped at 30 (kSoftBvhMaxDepth)
static const uint kSoftMaxNodes = 2048u; // node visits per ray: bounds the GPU time of a bad scene
static const float kSoftMiss = 1e30f;

float3 soft_inverse(float3 d) {
    return float3(abs(d.x) > 1e-12f ? 1.0f / d.x : (d.x < 0.0f ? -1e12f : 1e12f),
                  abs(d.y) > 1e-12f ? 1.0f / d.y : (d.y < 0.0f ? -1e12f : 1e12f),
                  abs(d.z) > 1e-12f ? 1.0f / d.z : (d.z < 0.0f ? -1e12f : 1e12f));
}

// Entry distance of a box, kSoftMiss when missed or past tmax.
float soft_box(SoftNode n, float3 o, float3 inv, float tmax) {
    float3 a = (n.lo - o) * inv;
    float3 b = (n.hi - o) * inv;
    float3 lo = min(a, b);
    float3 hi = max(a, b);
    float t0 = max(max(lo.x, lo.y), max(lo.z, 0.0f));
    float t1 = min(min(hi.x, hi.y), min(hi.z, tmax));
    return t0 <= t1 * 1.0000004f ? t0 : kSoftMiss;
}

bool soft_triangle(SoftTri tri, float3 o, float3 d, inout float t, inout bool front) {
    float3 p = cross(d, tri.e2.xyz);
    float det = dot(tri.e1.xyz, p);
    if (det == 0.0f) return false;
    float inv = 1.0f / det;
    float3 s = o - tri.v0.xyz;
    float u = dot(s, p) * inv;
    float3 q = cross(s, tri.e1.xyz);
    float v = dot(d, q) * inv;
    float hit = dot(tri.e2.xyz, q) * inv;
    if (u < 0.0f || v < 0.0f || u + v > 1.0f || hit < 0.0f || hit >= t) return false;
    t = hit;
    front = det > 0.0f;
    return true;
}

bool soft_mesh(SoftInstance ins, float3 wo, float3 wd, bool any_hit, inout uint visits, inout float t, inout bool front) {
    float3 o = float3(dot(ins.row0, float4(wo, 1.0f)), dot(ins.row1, float4(wo, 1.0f)), dot(ins.row2, float4(wo, 1.0f)));
    float3 d = float3(dot(ins.row0.xyz, wd), dot(ins.row1.xyz, wd), dot(ins.row2.xyz, wd));
    float3 inv = soft_inverse(d);
    uint stack[kSoftStack];
    uint sp = 0u;
    uint node = 0u;
    bool hit = false;
    if (soft_box(g_soft_nodes[ins.node_base], o, inv, t) >= kSoftMiss) return false;
    while (visits < kSoftMaxNodes) {
        ++visits;
        SoftNode n = g_soft_nodes[ins.node_base + node];
        if (n.count > 0u) {
            for (uint i = 0u; i < n.count; ++i) {
                if (soft_triangle(g_soft_tris[ins.tri_base + n.first + i], o, d, t, front)) {
                    hit = true;
                    if (any_hit) return true;
                }
            }
        } else {
            float ta = soft_box(g_soft_nodes[ins.node_base + n.first], o, inv, t);
            float tb = soft_box(g_soft_nodes[ins.node_base + n.first + 1u], o, inv, t);
            bool a_first = ta <= tb;
            uint near = n.first + (a_first ? 0u : 1u);
            uint far = n.first + (a_first ? 1u : 0u);
            if (min(ta, tb) < kSoftMiss) {
                if (max(ta, tb) < kSoftMiss && sp < kSoftStack) stack[sp++] = far;
                node = near;
                continue;
            }
        }
        if (sp == 0u) break;
        node = stack[--sp];
    }
    return hit;
}

bool soft_trace(float3 o, float3 d, float tmax, bool any_hit, out uint inst, out float t, out bool front) {
    inst = 0u;
    t = tmax;
    front = true;
    float3 inv = soft_inverse(d);
    uint stack[kSoftStack];
    uint sp = 0u;
    uint node = 0u;
    uint visits = 0u;
    bool hit = false;
    if (soft_box(g_soft_top[0], o, inv, t) >= kSoftMiss) return false;
    while (visits < kSoftMaxNodes) {
        ++visits;
        SoftNode n = g_soft_top[node];
        if (n.count > 0u) {
            for (uint i = 0u; i < n.count; ++i) {
                SoftInstance ins = g_soft_instances[n.first + i];
                if (soft_mesh(ins, o, d, any_hit, visits, t, front)) {
                    hit = true;
                    inst = ins.material;
                    if (any_hit) return true;
                }
            }
        } else {
            float ta = soft_box(g_soft_top[n.first], o, inv, t);
            float tb = soft_box(g_soft_top[n.first + 1u], o, inv, t);
            bool a_first = ta <= tb;
            uint near = n.first + (a_first ? 0u : 1u);
            uint far = n.first + (a_first ? 1u : 0u);
            if (min(ta, tb) < kSoftMiss) {
                if (max(ta, tb) < kSoftMiss && sp < kSoftStack) stack[sp++] = far;
                node = near;
                continue;
            }
        }
        if (sp == 0u) break;
        node = stack[--sp];
    }
    return hit;
}

bool tlas_closest(float3 o, float3 d, float tmax, out uint inst, out float t, out bool front) {
    inst = 0u;
    t = tmax;
    front = true;
    if (!has_tlas()) return false;
    return soft_trace(o, d, tmax, false, inst, t, front);
}

bool tlas_any(float3 o, float3 d, float tmax) {
    if (!has_tlas()) return false;
    uint inst;
    float t;
    bool front;
    return soft_trace(o, d, tmax, true, inst, t, front);
}
