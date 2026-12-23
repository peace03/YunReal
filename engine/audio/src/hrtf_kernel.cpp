#include "hrtf_kernel.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::audio {

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kHeadRadius = 0.0875f; // m
constexpr f32 kSoundSpeed = 343.0f;
// Brown & Duda 1998, table 1 (delays in samples at 44.1 kHz).
constexpr std::array<f32, 5> kRho{0.5f, -1.0f, 0.5f, -0.25f, 0.25f};
constexpr std::array<f32, 5> kA{1.0f, 5.0f, 5.0f, 5.0f, 5.0f};
constexpr std::array<f32, 5> kB{2.0f, 4.0f, 7.0f, 11.0f, 13.0f};
constexpr std::array<f32, 5> kD{1.0f, 0.5f, 0.5f, 0.5f, 0.5f};
constexpr f32 kEarAngle = 100.0f * kPi / 180.0f; // ears slightly behind the head centre line

f32 read_frac(const std::array<f32, 64>& h, u32 pos, f32 delay) {
    const f32 d = std::clamp(delay, 0.0f, 62.0f);
    const u32 i = static_cast<u32>(d);
    const f32 f = d - static_cast<f32>(i);
    const f32 a = h[(pos - i) & 63u], b = h[(pos - i - 1) & 63u];
    return a + (b - a) * f;
}

} // namespace

void HrtfKernel::process(const f32* mono, f32* stereo, u32 frames, f32 azimuth, f32 elevation, f32 rate) {
const f32 el = std::clamp(elevation, -kPi * 0.5f, kPi * 0.5f);
    const Vec3 dir(std::sin(azimuth) * std::cos(el), std::sin(el), std::cos(azimuth) * std::cos(el));
    const f32 scale = rate / 44100.0f;

    // Targets for this block.
    std::array<f32, 5> tau1{};
    const f32 el_deg = el * 180.0f / kPi;
    for (usize k = 0; k < 5; ++k) {
        tau1[k] = (kA[k] * std::cos(azimuth * 0.5f) * std::sin(kD[k] * (90.0f - el_deg) * kPi / 180.0f) + kB[k]) * scale;
    }
    std::array<f32, 2> itd1{};
    std::array<f32, 2> b0{}, b1{}, a1{};
    const f32 beta = 2.0f * kSoundSpeed / kHeadRadius;
    const f32 kk = 2.0f * rate;
    for (int ear = 0; ear < 2; ++ear) {
        const f32 side = ear == 0 ? -1.0f : 1.0f;
        const Vec3 ear_dir(side * std::sin(kEarAngle), 0.0f, std::cos(kEarAngle));
        const f32 theta = std::acos(std::clamp(glm::dot(dir, ear_dir), -1.0f, 1.0f));
        const f32 t = theta < kPi * 0.5f ? 1.0f - std::cos(theta) : theta - kPi * 0.5f + 1.0f;
        itd1[static_cast<usize>(ear)] = t * kHeadRadius / kSoundSpeed * rate;
        constexpr f32 kAlphaMin = 0.1f, kThetaMin = 150.0f * kPi / 180.0f;
        const f32 alpha = (1.0f + kAlphaMin * 0.5f) + (1.0f - kAlphaMin * 0.5f) * std::cos(theta / kThetaMin * kPi);
        const f32 a0 = kk + beta;
        b0[static_cast<usize>(ear)] = (alpha * kk + beta) / a0;
        b1[static_cast<usize>(ear)] = (beta - alpha * kk) / a0;
        a1[static_cast<usize>(ear)] = (beta - kk) / a0;
    }
    if (!primed) {
        tau = tau1;
        itd = itd1;
        primed = true;
    }
    const f32 inv = frames > 0 ? 1.0f / static_cast<f32>(frames) : 0.0f;
    const f32* x = mono;
    f32* y = stereo;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i + 1) * inv;
        pos = (pos + 1) & 63u;
        hist[pos] = x[i];
        f32 p = x[i];
        for (usize k = 0; k < 5; ++k) p += kRho[k] * read_frac(hist, pos, tau[k] + (tau1[k] - tau[k]) * t);
        pinna_hist[pos] = p;
        for (usize ear = 0; ear < 2; ++ear) {
            const f32 s = read_frac(pinna_hist, pos, itd[ear] + (itd1[ear] - itd[ear]) * t);
            const f32 o = b0[ear] * s + b1[ear] * x1[ear] - a1[ear] * y1[ear];
            x1[ear] = s;
            y1[ear] = o;
            y[i * 2 + ear] = o;
        }
    }
    tau = tau1;
    itd = itd1;
}

} // namespace yr::audio
