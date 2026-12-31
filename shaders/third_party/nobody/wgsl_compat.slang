// Small WGSL-semantics layer for the Nobody (MIT, Ediz Ege Mercan) shader port in this folder.
// Matrices follow the source convention: m[i] is column i, `m * v` is a column-vector product.
#ifndef YR_NOBODY_WGSL_COMPAT
#define YR_NOBODY_WGSL_COMPAT

#define YR_MATRIX(NAME, COLS, VEC, ...)                                                                              \
    struct NAME {                                                                                                    \
        VEC c[COLS];                                                                                                 \
        __init() { c = {}; }                                                                                         \
        __init(__VA_ARGS__) { c = {YR_ARGS_##COLS}; }                                                                \
        __subscript(uint i) -> VEC {                                                                                 \
            get { return c[i]; }                                                                                     \
            [mutating] set { c[i] = newValue; }                                                                      \
        }                                                                                                            \
        __subscript(int i) -> VEC {                                                                                  \
            get { return c[i]; }                                                                                     \
            [mutating] set { c[i] = newValue; }                                                                      \
        }                                                                                                            \
    };
#define YR_ARGS_2 a, b
#define YR_ARGS_3 a, b, d
#define YR_ARGS_4 a, b, d, e

YR_MATRIX(Mat2x2, 2, float2, float2 a, float2 b)
extension Mat2x2 {
    __init(float a, float b, float d, float e) { c = {float2(a, b), float2(d, e)}; }
}
YR_MATRIX(Mat2x3, 2, float3, float3 a, float3 b)
YR_MATRIX(Mat3x2, 3, float2, float2 a, float2 b, float2 d)
YR_MATRIX(Mat3x3, 3, float3, float3 a, float3 b, float3 d)
YR_MATRIX(Mat3x4, 3, float4, float4 a, float4 b, float4 d)
YR_MATRIX(Mat4x3, 4, float3, float3 a, float3 b, float3 d, float3 e)
YR_MATRIX(Mat4x4, 4, float4, float4 a, float4 b, float4 d, float4 e)

extension Mat4x3 {
    __init(float a0, float a1, float a2, float b0, float b1, float b2, float d0, float d1, float d2, float e0, float e1, float e2) {
        c = {float3(a0, a1, a2), float3(b0, b1, b2), float3(d0, d1, d2), float3(e0, e1, e2)};
    }
}

extension Mat3x3 {
    __init(float a0, float a1, float a2, float b0, float b1, float b2, float d0, float d1, float d2) {
        c = {float3(a0, a1, a2), float3(b0, b1, b2), float3(d0, d1, d2)};
    }
}
extension Mat4x4 {
    __init(float a0, float a1, float a2, float a3, float b0, float b1, float b2, float b3, float d0, float d1, float d2, float d3, float e0,
           float e1, float e2, float e3) {
        c = {float4(a0, a1, a2, a3), float4(b0, b1, b2, b3), float4(d0, d1, d2, d3), float4(e0, e1, e2, e3)};
    }
}

float2 operator*(Mat2x2 m, float2 v) { return m.c[0] * v.x + m.c[1] * v.y; }
float3 operator*(Mat2x3 m, float2 v) { return m.c[0] * v.x + m.c[1] * v.y; }
float2 operator*(Mat3x2 m, float3 v) { return m.c[0] * v.x + m.c[1] * v.y + m.c[2] * v.z; }
float3 operator*(Mat3x3 m, float3 v) { return m.c[0] * v.x + m.c[1] * v.y + m.c[2] * v.z; }
float4 operator*(Mat3x4 m, float3 v) { return m.c[0] * v.x + m.c[1] * v.y + m.c[2] * v.z; }
float3 operator*(Mat4x3 m, float4 v) { return m.c[0] * v.x + m.c[1] * v.y + m.c[2] * v.z + m.c[3] * v.w; }
float4 operator*(Mat4x4 m, float4 v) { return m.c[0] * v.x + m.c[1] * v.y + m.c[2] * v.z + m.c[3] * v.w; }
float2 operator*(float2 v, Mat2x2 m) { return float2(dot(v, m.c[0]), dot(v, m.c[1])); }
float2 operator*(float3 v, Mat2x3 m) { return float2(dot(v, m.c[0]), dot(v, m.c[1])); }
float3 operator*(float3 v, Mat3x3 m) { return float3(dot(v, m.c[0]), dot(v, m.c[1]), dot(v, m.c[2])); }
Mat2x2 operator*(Mat2x2 a, Mat2x2 b) { return Mat2x2(a * b.c[0], a * b.c[1]); }
Mat3x3 operator*(Mat3x3 a, Mat3x3 b) { return Mat3x3(a * b.c[0], a * b.c[1], a * b.c[2]); }
Mat2x3 operator*(Mat3x3 a, Mat2x3 b) { return Mat2x3(a * b.c[0], a * b.c[1]); }
Mat4x4 operator*(Mat4x4 a, Mat4x4 b) { return Mat4x4(a * b.c[0], a * b.c[1], a * b.c[2], a * b.c[3]); }
Mat2x3 operator+(Mat2x3 a, Mat2x3 b) { return Mat2x3(a.c[0] + b.c[0], a.c[1] + b.c[1]); }
Mat2x3 operator-(Mat2x3 a, Mat2x3 b) { return Mat2x3(a.c[0] - b.c[0], a.c[1] - b.c[1]); }
Mat2x3 operator*(float k, Mat2x3 a) { return Mat2x3(k * a.c[0], k * a.c[1]); }
Mat3x3 transpose_w(Mat3x3 m) {
    return Mat3x3(float3(m.c[0].x, m.c[1].x, m.c[2].x), float3(m.c[0].y, m.c[1].y, m.c[2].y), float3(m.c[0].z, m.c[1].z, m.c[2].z));
}
Mat4x4 transpose_w(Mat4x4 m) {
    return Mat4x4(float4(m.c[0].x, m.c[1].x, m.c[2].x, m.c[3].x), float4(m.c[0].y, m.c[1].y, m.c[2].y, m.c[3].y),
                  float4(m.c[0].z, m.c[1].z, m.c[2].z, m.c[3].z), float4(m.c[0].w, m.c[1].w, m.c[2].w, m.c[3].w));
}
Mat4x3 transpose_w(Mat3x4 m) {
    return Mat4x3(float3(m.c[0].x, m.c[1].x, m.c[2].x), float3(m.c[0].y, m.c[1].y, m.c[2].y), float3(m.c[0].z, m.c[1].z, m.c[2].z),
                  float3(m.c[0].w, m.c[1].w, m.c[2].w));
}

// select(false_value, true_value, condition), mix and smoothstep. Explicit overloads: a generic vector version would also
// accept scalars as one-component vectors. The source relies on smoothstep with reversed edges (a > b), which the SPIR-V
// SmoothStep instruction leaves undefined.
#define YR_PICK(T) T pick(T f, T t, bool c) { return c ? t : f; }
#define YR_PICK_VEC(T, N) YR_PICK(T##N) T##N pick(T##N f, T##N t, bool##N c) { return select(c, t, f); }
#define YR_FLOAT_FUNCS(T)                                                                                            \
    T lerp_w(T a, T b, T t) { return a * (1.0 - t) + b * t; }                                                        \
    T smooth_w(T a, T b, T x) {                                                                                      \
        const T t = saturate((x - a) / (b - a));                                                                     \
        return t * t * (3.0 - 2.0 * t);                                                                              \
    }
#define YR_LERP_SCALAR(T) T lerp_w(T a, T b, float t) { return a * (1.0 - t) + b * t; }
YR_PICK(bool)
YR_PICK(float)
YR_PICK(int)
YR_PICK(uint)
YR_PICK_VEC(float, 2)
YR_PICK_VEC(float, 3)
YR_PICK_VEC(float, 4)
YR_PICK_VEC(int, 2)
YR_PICK_VEC(int, 3)
YR_PICK_VEC(uint, 2)
YR_PICK_VEC(uint, 3)
YR_FLOAT_FUNCS(float)
YR_FLOAT_FUNCS(float2)
YR_FLOAT_FUNCS(float3)
YR_FLOAT_FUNCS(float4)
YR_LERP_SCALAR(float2)
YR_LERP_SCALAR(float3)
YR_LERP_SCALAR(float4)

// Float to integer conversion saturates in WGSL.
uint to_uint(float x) { return uint(clamp(x, 0.0, 4294967040.0)); }
uint to_uint(int x) { return uint(x); }
uint to_uint(uint x) { return x; }
uint to_uint(bool x) { return x ? 1u : 0u; }
int to_int(float x) { return int(clamp(x, -2147483648.0, 2147483520.0)); }
int to_int(uint x) { return int(x); }
int to_int(int x) { return x; }
int to_int(bool x) { return x ? 1 : 0; }

__generic<T, let N : int> Array<T, N> make_array(Array<T, N> a) { return a; }
__generic<T> Array<T, 2> make_array(T a, T b) { return {a, b}; }
__generic<T> Array<T, 3> make_array(T a, T b, T c) { return {a, b, c}; }
__generic<T> Array<T, 4> make_array(T a, T b, T c, T d) { return {a, b, c, d}; }
__generic<T> Array<T, 7> make_array(T a, T b, T c, T d, T e, T f, T g) { return {a, b, c, d, e, f, g}; }

__generic<T> uint arrayLength(StructuredBuffer<T> b) { return b.getCount(); }
__generic<T> uint arrayLength(RWStructuredBuffer<T> b) { return b.getCount(); }

float4 unpack4x8unorm(uint v) { return unpackUnorm4x8ToFloat(v); }
float2 unpack2x16float(uint v) { return unpackHalf2x16ToFloat(v); }
float2 unpack2x16unorm(uint v) { return unpackUnorm2x16ToFloat(v); }
float2 unpack2x16snorm(uint v) { return unpackSnorm2x16ToFloat(v); }
float4 unpack4x8snorm(uint v) { return unpackSnorm4x8ToFloat(v); }
uint pack2x16float(float2 v) { return packHalf2x16(v); }
uint pack4x8unorm(float4 v) { return packUnorm4x8(v); }
uint pack2x16unorm(float2 v) { return packUnorm2x16(v); }

// ---- textures: the source passes the sampler as an argument --------------------------------------
float4 textureSampleLevel(Texture2D<float4> t, SamplerState s, float2 uv, float level) { return t.SampleLevel(s, uv, level); }
float4 textureSampleLevel(Texture2DArray<float4> t, SamplerState s, float2 uv, int layer, float level) {
    return t.SampleLevel(s, float3(uv, float(layer)), level);
}
float4 textureSampleLevel(Texture2DArray<float4> t, SamplerState s, float2 uv, uint layer, float level) {
    return t.SampleLevel(s, float3(uv, float(layer)), level);
}
float4 textureSampleLevel(Texture3D<float4> t, SamplerState s, float3 uv, float level) { return t.SampleLevel(s, uv, level); }
float4 textureSampleGrad(Texture2D<float4> t, SamplerState s, float2 uv, float2 dx, float2 dy) { return t.SampleGrad(s, uv, dx, dy); }
float4 textureSampleGrad(Texture2DArray<float4> t, SamplerState s, float2 uv, int layer, float2 dx, float2 dy) {
    return t.SampleGrad(s, float3(uv, float(layer)), dx, dy);
}
float4 textureSampleGrad(Texture2DArray<float4> t, SamplerState s, float2 uv, uint layer, float2 dx, float2 dy) {
    return t.SampleGrad(s, float3(uv, float(layer)), dx, dy);
}
float textureSampleCompareLevel(Texture2D<float> t, SamplerComparisonState s, float2 uv, float z) { return t.SampleCmpLevelZero(s, uv, z); }
float4 textureGather(int channel, Texture2D<float4> t, SamplerState s, float2 uv) { return t.GatherRed(s, uv); } // channel 0 only
float4 textureLoad(Texture2D<float4> t, int2 p, int level) { return t.Load(int3(p, level)); }
float4 textureLoad(Texture2D<float4> t, uint2 p, int level) { return t.Load(int3(int2(p), level)); }
float4 textureLoad(Texture3D<float4> t, uint3 p, int level) { return t.Load(int4(int3(p), level)); }
uint4 textureLoad(Texture2D<uint4> t, int2 p, int level) { return t.Load(int3(p, level)); }
uint textureLoad(Texture2D<uint> t, int2 p, int level) { return t.Load(int3(p, level)); }
float textureLoad(Texture2D<float> t, int2 p, int level) { return t.Load(int3(p, level)); }
float textureLoad(Texture2D<float> t, uint2 p, int level) { return t.Load(int3(int2(p), level)); }
float4 textureLoad(Texture2DArray<float4> t, int2 p, int layer, int level) { return t.Load(int4(p, layer, level)); }
float4 textureLoad(Texture2DArray<float4> t, uint2 p, uint layer, int level) { return t.Load(int4(int2(p), int(layer), level)); }
float4 textureLoad(Texture2DArray<float4> t, int2 p, uint layer, int level) { return t.Load(int4(p, int(layer), level)); }
void textureStore(RWTexture2D<float4> t, int2 p, float4 v) { t[uint2(p)] = v; }
void textureStore(RWTexture2D<float4> t, uint2 p, float4 v) { t[p] = v; }
void textureStore(RWTexture3D<float4> t, uint3 p, float4 v) { t[p] = v; }
void textureStore(RWTexture2D<uint> t, int2 p, uint4 v) { t[uint2(p)] = v.x; }
void textureStore(RWTexture2DArray<float4> t, int2 p, int layer, float4 v) { t[uint3(uint2(p), uint(layer))] = v; }
void textureStore(RWTexture2DArray<float4> t, uint2 p, uint layer, float4 v) { t[uint3(p, layer)] = v; }
uint2 textureDimensions(Texture2D<float4> t) {
    uint w, h;
    t.GetDimensions(w, h);
    return uint2(w, h);
}
uint2 textureDimensions(Texture2D<uint4> t) {
    uint w, h;
    t.GetDimensions(w, h);
    return uint2(w, h);
}
uint2 textureDimensions(Texture2D<float> t) {
    uint w, h;
    t.GetDimensions(w, h);
    return uint2(w, h);
}
uint2 textureDimensions(Texture2DArray<float4> t) {
    uint w, h, n;
    t.GetDimensions(w, h, n);
    return uint2(w, h);
}
uint2 textureDimensions(RWTexture2D<float4> t) {
    uint w, h;
    t.GetDimensions(w, h);
    return uint2(w, h);
}
uint2 textureDimensions(RWTexture2DArray<float4> t) {
    uint w, h, n;
    t.GetDimensions(w, h, n);
    return uint2(w, h);
}
uint textureNumLayers(Texture2DArray<float4> t) {
    uint w, h, n;
    t.GetDimensions(w, h, n);
    return n;
}

#endif
