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
