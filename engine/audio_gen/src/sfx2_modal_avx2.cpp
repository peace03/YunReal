// Item 219 (Phase F1): AVX2 + FMA modal kernel. Compiled with /arch:AVX2 (this file only) and called
// only after cpu_has_avx2_fma(); the portable loop in sfx2_modal.cpp is the fallback.

#include "sfx2_internal.hpp"

#include <algorithm>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#define YR_SFX2_X64 1
#endif

namespace yr::audio_gen::detail2 {

bool cpu_has_avx2_fma() {
#if defined(YR_SFX2_X64) && defined(_MSC_VER)
    static const bool ok = [] {
        int r[4]{};
        __cpuid(r, 0);
        if (r[0] < 7) return false;
        __cpuid(r, 1);
        const bool fma = (r[2] & (1 << 12)) != 0, osxsave = (r[2] & (1 << 27)) != 0, avx = (r[2] & (1 << 28)) != 0;
        if (!(fma && osxsave && avx)) return false;
        if ((_xgetbv(0) & 0x6) != 0x6) return false; // OS saves XMM + YMM state
        __cpuidex(r, 7, 0);
        return (r[1] & (1 << 5)) != 0; // AVX2
    }();
    return ok;
#else
    return false;
#endif
}

namespace {

#if defined(YR_SFX2_X64) && defined(_MSC_VER)
/// One mode over chunks [from, to) of the block starting at chunk `base`; state written back.
struct Z {
    __m256 r, i;
};

[[nodiscard]] inline Z run_single(Z z, const ModeRun& run, u32 from, u32 to, u32 base, f32* out) {
    __m256 zr = z.r, zi = z.i;
    const __m256 wr = _mm256_set1_ps(run.wr), wi = _mm256_set1_ps(run.wi);
    f32* o = out + static_cast<usize>(from - base) * 8;
    for (u32 c = from; c < to; ++c, o += 8) {
        _mm256_storeu_ps(o, _mm256_add_ps(_mm256_loadu_ps(o), zi));
        const __m256 nr = _mm256_fmsub_ps(zr, wr, _mm256_mul_ps(zi, wi));
        zi = _mm256_fmadd_ps(zr, wi, _mm256_mul_ps(zi, wr));
        zr = nr;
    }
    return {zr, zi};
}
#endif

} // namespace

// Item 226: second-order kernel. Four modes per pass (six spill the YMM registers and run slower). State is written back for the fade tail.
void modal2_block_avx2(ModeRun* runs, usize count, u32 chunks, f32* out) {
#if defined(YR_SFX2_X64) && defined(_MSC_VER)
    constexpr u32 kLanes = 4;
    for (usize m = 0; m < count; m += kLanes) {
        ModeRun* r = runs + m;
        if (r[0].chunks == 0) return;
        const u32 n = static_cast<u32>((std::min)(count - m, static_cast<usize>(kLanes)));
        __m256 y0[kLanes], y1[kLanes], a[kLanes], b[kLanes];
        for (u32 k = 0; k < kLanes; ++k) {
            const bool live = k < n;
            y0[k] = live ? _mm256_load_ps(r[k].zr) : _mm256_setzero_ps();
            y1[k] = live ? _mm256_load_ps(r[k].zi) : _mm256_setzero_ps();
            a[k] = _mm256_set1_ps(live ? r[k].wr : 0.0f);
            b[k] = _mm256_set1_ps(live ? r[k].wi : 0.0f);
        }
        const u32 common = n == kLanes ? (std::min)(r[kLanes - 1].chunks, chunks) : 0u;
        f32* o = out;
        __m256 p0 = y0[0], p1 = y0[1], p2 = y0[2], p3 = y0[3];
        __m256 q0 = y1[0], q1 = y1[1], q2 = y1[2], q3 = y1[3];
        u32 c = 0;
#define YR_STEP(p, q, k) p = _mm256_fmsub_ps(a[k], q, _mm256_mul_ps(b[k], p));
#define YR_OUT(at, v0, v1, v2, v3)                                                                     \
    _mm256_storeu_ps(at, _mm256_add_ps(_mm256_loadu_ps(at), _mm256_add_ps(_mm256_add_ps(v0, v1), _mm256_add_ps(v2, v3))));
        // Two chunks per iteration so the state registers alternate without moves.
        for (; c + 2 <= common; c += 2, o += 16) {
            YR_OUT(o, p0, p1, p2, p3)
            YR_STEP(p0, q0, 0) YR_STEP(p1, q1, 1) YR_STEP(p2, q2, 2) YR_STEP(p3, q3, 3)
            YR_OUT(o + 8, q0, q1, q2, q3)
            YR_STEP(q0, p0, 0) YR_STEP(q1, p1, 1) YR_STEP(q2, p2, 2) YR_STEP(q3, p3, 3)
        }
#undef YR_OUT
#undef YR_STEP
        y0[0] = p0; y0[1] = p1; y0[2] = p2; y0[3] = p3;
        y1[0] = q0; y1[1] = q1; y1[2] = q2; y1[3] = q3;
        for (u32 k = 0; k < n; ++k) { // the rest of each (longer) mode
            const u32 end = (std::min)(r[k].chunks, chunks);
            f32* t = out + static_cast<usize>(c) * 8;
            __m256 cur = y0[k], nxt = y1[k];
            for (u32 j = c; j < end; ++j, t += 8) {
                _mm256_storeu_ps(t, _mm256_add_ps(_mm256_loadu_ps(t), cur));
                const __m256 y = _mm256_fmsub_ps(a[k], nxt, _mm256_mul_ps(b[k], cur));
                cur = nxt;
                nxt = y;
            }
            _mm256_store_ps(r[k].zr, cur);
            _mm256_store_ps(r[k].zi, nxt);
        }
    }
#else
    modal2_block(runs, count, chunks, out);
#endif
}

// Item 226: 8-tap polyphase interpolation, eight outputs per step: lane j reads src[(n + j) / factor ...]
// (a permute of one unaligned load) with the coefficients of phase (n + j) % factor.
void upsample_add_avx2(const f32* src, const f32 (*taps)[8], u32 factor, f32* dst, usize count) {
#if defined(YR_SFX2_X64) && defined(_MSC_VER)
    usize done = 0;
    if (factor == 4) { // one FIR per phase over 8 source positions, then a 4 x 8 transpose (no permutes)
        for (; done + 32 <= count; done += 32) {
            const f32* s = src + done / 4;
            __m256 v[4] = {_mm256_loadu_ps(s + 3), _mm256_setzero_ps(), _mm256_setzero_ps(), _mm256_setzero_ps()}; // phase 0 = delta
            for (u32 t = 0; t < 8; ++t) {
                const __m256 x = _mm256_loadu_ps(s + t);
                v[1] = _mm256_fmadd_ps(_mm256_broadcast_ss(&taps[1][t]), x, v[1]);
                v[2] = _mm256_fmadd_ps(_mm256_broadcast_ss(&taps[2][t]), x, v[2]);
                v[3] = _mm256_fmadd_ps(_mm256_broadcast_ss(&taps[3][t]), x, v[3]);
            }
            const __m256 t0 = _mm256_unpacklo_ps(v[0], v[1]), t1 = _mm256_unpackhi_ps(v[0], v[1]);
            const __m256 t2 = _mm256_unpacklo_ps(v[2], v[3]), t3 = _mm256_unpackhi_ps(v[2], v[3]);
            const __m256 u0 = _mm256_shuffle_ps(t0, t2, 0x44), u1 = _mm256_shuffle_ps(t0, t2, 0xEE);
            const __m256 u2 = _mm256_shuffle_ps(t1, t3, 0x44), u3 = _mm256_shuffle_ps(t1, t3, 0xEE);
            f32* d = dst + done;
            _mm256_storeu_ps(d, _mm256_add_ps(_mm256_loadu_ps(d), _mm256_permute2f128_ps(u0, u1, 0x20)));
            _mm256_storeu_ps(d + 8, _mm256_add_ps(_mm256_loadu_ps(d + 8), _mm256_permute2f128_ps(u2, u3, 0x20)));
            _mm256_storeu_ps(d + 16, _mm256_add_ps(_mm256_loadu_ps(d + 16), _mm256_permute2f128_ps(u0, u1, 0x31)));
            _mm256_storeu_ps(d + 24, _mm256_add_ps(_mm256_loadu_ps(d + 24), _mm256_permute2f128_ps(u2, u3, 0x31)));
        }
    }
    alignas(32) i32 index[8];
    alignas(32) f32 coef[8][8];
    for (u32 j = 0; j < 8; ++j) {
        index[j] = static_cast<i32>(j / factor);
        for (u32 t = 0; t < 8; ++t) coef[t][j] = taps[j % factor][t];
    }
    const __m256i idx = _mm256_load_si256(reinterpret_cast<const __m256i*>(index));
    __m256 c[8];
    for (u32 t = 0; t < 8; ++t) c[t] = _mm256_load_ps(coef[t]);
    for (usize n = done; n < count; n += 8) {
        const f32* s = src + n / factor;
        // Four accumulators: one chain of eight FMAs would be latency bound.
        __m256 a0 = _mm256_loadu_ps(dst + n), a1 = _mm256_setzero_ps(), a2 = a1, a3 = a1;
#define YR_TAP(acc, t) acc = _mm256_fmadd_ps(c[t], _mm256_permutevar8x32_ps(_mm256_loadu_ps(s + t), idx), acc);
        YR_TAP(a0, 0) YR_TAP(a1, 1) YR_TAP(a2, 2) YR_TAP(a3, 3)
        YR_TAP(a0, 4) YR_TAP(a1, 5) YR_TAP(a2, 6) YR_TAP(a3, 7)
#undef YR_TAP
        _mm256_storeu_ps(dst + n, _mm256_add_ps(_mm256_add_ps(a0, a1), _mm256_add_ps(a2, a3)));
    }
#else
    upsample_add(src, taps, factor, dst, count);
#endif
}

void modal_block_avx2(ModeRun* runs, usize count, u32 begin, u32 chunks, f32* out) {
#if defined(YR_SFX2_X64) && defined(_MSC_VER)
    // Runs are sorted by length (longest first). Four modes advance together so the four
    // independent rotation chains hide the FMA latency and share one load / store of the output.
    const u32 stop = begin + chunks;
    usize m = 0;
    for (; m + 4 <= count; m += 4) {
        ModeRun* r = runs + m;
        if (r[0].chunks <= begin) return; // this and every later (shorter) run has ended
        __m256 zr0 = _mm256_load_ps(r[0].zr), zi0 = _mm256_load_ps(r[0].zi);
        __m256 zr1 = _mm256_load_ps(r[1].zr), zi1 = _mm256_load_ps(r[1].zi);
        __m256 zr2 = _mm256_load_ps(r[2].zr), zi2 = _mm256_load_ps(r[2].zi);
        __m256 zr3 = _mm256_load_ps(r[3].zr), zi3 = _mm256_load_ps(r[3].zi);
        const u32 e0 = (std::min)(r[0].chunks, stop), e1 = (std::min)(r[1].chunks, stop);
        const u32 e2 = (std::min)(r[2].chunks, stop), e3 = (std::min)(r[3].chunks, stop);
        const u32 common = (std::max)(begin, (std::min)({e0, e1, e2, e3}));
        f32* o = out;
        for (u32 c = begin; c < common; ++c, o += 8) {
            const __m256 sum = _mm256_add_ps(_mm256_add_ps(zi0, zi1), _mm256_add_ps(zi2, zi3));
            _mm256_storeu_ps(o, _mm256_add_ps(_mm256_loadu_ps(o), sum));
#define YR_ROT(zr, zi, k)                                                                                      \
    {                                                                                                          \
        const __m256 wr = _mm256_broadcast_ss(&r[k].wr), wi = _mm256_broadcast_ss(&r[k].wi);                  \
        const __m256 nr = _mm256_fmsub_ps(zr, wr, _mm256_mul_ps(zi, wi));                                      \
        zi = _mm256_fmadd_ps(zr, wi, _mm256_mul_ps(zi, wr));                                                   \
        zr = nr;                                                                                               \
    }
            YR_ROT(zr0, zi0, 0)
            YR_ROT(zr1, zi1, 1)
            YR_ROT(zr2, zi2, 2)
            YR_ROT(zr3, zi3, 3)
#undef YR_ROT
        }
        const Z z0 = run_single({zr0, zi0}, r[0], common, e0, begin, out);
        const Z z1 = run_single({zr1, zi1}, r[1], common, e1, begin, out);
        const Z z2 = run_single({zr2, zi2}, r[2], common, e2, begin, out);
        const Z z3 = run_single({zr3, zi3}, r[3], common, e3, begin, out);
        _mm256_store_ps(r[0].zr, z0.r); _mm256_store_ps(r[0].zi, z0.i);
        _mm256_store_ps(r[1].zr, z1.r); _mm256_store_ps(r[1].zi, z1.i);
        _mm256_store_ps(r[2].zr, z2.r); _mm256_store_ps(r[2].zi, z2.i);
        _mm256_store_ps(r[3].zr, z3.r); _mm256_store_ps(r[3].zi, z3.i);
    }
    for (; m < count; ++m) {
        ModeRun& r = runs[m];
        if (r.chunks <= begin) return;
        const Z z = run_single({_mm256_load_ps(r.zr), _mm256_load_ps(r.zi)}, r, begin, (std::min)(r.chunks, stop), begin, out);
        _mm256_store_ps(r.zr, z.r);
        _mm256_store_ps(r.zi, z.i);
    }
#else
    modal_block(runs, count, begin, chunks, out);
#endif
}

} // namespace yr::audio_gen::detail2
