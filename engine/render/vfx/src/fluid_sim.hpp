#pragma once

// The engine's 2D Stable Fluids solver (Stam 1999: semi-Lagrangian advection, buoyancy, vorticity
// confinement, pressure projection), shared by the flipbook bake (vfx_flipbook.cpp) and the fluid
// textures of materials and UI (fluid_texture.cpp). CPU only, deterministic.

#include "yunreal/core/types.hpp"
#include "yunreal/render/vfx_flipbook.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <vector>

namespace yr::render::fluid_detail {

inline constexpr f32 kDt = 1.0f / 48.0f;       // seconds per simulation step
inline constexpr u32 kStepsPerFrame = 2;       // 24 recorded frames per simulated second
inline constexpr u32 kPressureIterations = 24; // red-black Gauss-Seidel sweeps per projection

struct SourceParams {
    f32 radius;      // source half width (domain units)
    f32 height;      // source band height
    f32 heat;        // temperature injected
    f32 smoke;       // density injected per second
    f32 lift;        // upward speed injected (units / s)
    f32 buoyancy;    // acceleration per unit temperature (units / s^2)
    f32 weight;      // downward acceleration per unit density
    f32 cooling;     // 1 / s
    f32 dissipation; // density 1 / s
    f32 vorticity;   // confinement strength
    f32 flicker;     // source noise amplitude
    f32 expansion;   // velocity divergence per unit temperature (1 / s): burning gas expands sideways
    f32 viscosity = 0.0f; // 0-1 (Phase I-4): 0 = inviscid, the original flipbook bake
};

[[nodiscard]] inline SourceParams params_for(std::string_view source) {
    if (source == "smoke") {
        return {.radius = 0.16f, .height = 0.06f, .heat = 0.45f, .smoke = 9.0f, .lift = 0.2f, .buoyancy = 0.9f,
                .weight = 0.05f, .cooling = 0.6f, .dissipation = 0.35f, .vorticity = 5.0f, .flicker = 0.6f, .expansion = 0.0f};
    }
    return {.radius = 0.3f, .height = 0.05f, .heat = 1.0f, .smoke = 1.5f, .lift = 0.12f, .buoyancy = 0.7f,
            .weight = 0.0f, .cooling = 1.6f, .dissipation = 2.0f, .vorticity = 9.0f, .flicker = 0.8f, .expansion = 2.5f};
}

[[nodiscard]] inline u32 pcg(u32 v) {
    const u32 state = v * 747796405u + 2891336453u;
    const u32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

[[nodiscard]] inline f32 hash01(u32 a, u32 b, u32 seed) {
    return static_cast<f32>(pcg(a * 73856093u ^ b * 19349663u ^ seed * 83492791u) & 0xFFFFu) / 65535.0f;
}

/// 1D value noise over x for a time slice, smoothly interpolated in both.
[[nodiscard]] inline f32 flicker_noise(f32 x, f32 t, u32 seed) {
    const f32 xi = std::floor(x);
    const f32 ti = std::floor(t);
    const f32 fx = x - xi;
    const f32 ft = t - ti;
    const auto sx = fx * fx * (3.0f - 2.0f * fx);
    const auto st = ft * ft * (3.0f - 2.0f * ft);
    const auto at = [&](f32 xx, f32 tt) {
        return hash01(static_cast<u32>(static_cast<i32>(xx) + 4096), static_cast<u32>(static_cast<i32>(tt) + 4096), seed);
    };
    const f32 a = at(xi, ti) + (at(xi + 1.0f, ti) - at(xi, ti)) * sx;
    const f32 b = at(xi, ti + 1.0f) + (at(xi + 1.0f, ti + 1.0f) - at(xi, ti + 1.0f)) * sx;
    return a + (b - a) * st;
}

/// Implicit viscous diffusion of one velocity component: (1 + 4a) x = b + a * sum(neighbours) with
/// red-black Gauss-Seidel sweeps (Stam 1999; stable for any a). viscosity 1 is about syrup: motion
/// smaller than a seventh of the domain is gone within a second. `wrap`: periodic domain.
inline void diffuse(std::vector<f32>& f, std::vector<f32>& rhs, u32 n, f32 viscosity, bool wrap) {
    const f32 a = 0.02f * viscosity * viscosity * kDt * static_cast<f32>(n) * static_cast<f32>(n);
    const f32 inv = 1.0f / (1.0f + 4.0f * a);
    rhs = f;
    const auto cell = [n](u32 i, u32 j) { return static_cast<usize>(j) * n + i; };
    for (u32 it = 0; it < 12u; ++it) {
        for (u32 parity = 0; parity < 2; ++parity) {
            for (u32 j = 0; j < n; ++j) {
                const u32 jm = j > 0 ? j - 1u : (wrap ? n - 1u : 0u);
                const u32 jp = j + 1u < n ? j + 1u : (wrap ? 0u : n - 1u);
                for (u32 i = (j + parity) & 1u; i < n; i += 2) {
                    const u32 im = i > 0 ? i - 1u : (wrap ? n - 1u : 0u);
                    const u32 ip = i + 1u < n ? i + 1u : (wrap ? 0u : n - 1u);
                    const f32 sum = f[cell(im, j)] + f[cell(ip, j)] + f[cell(i, jm)] + f[cell(i, jp)];
                    f[cell(i, j)] = (rhs[cell(i, j)] + a * sum) * inv;
                }
            }
        }
    }
}

class FluidSim {
public:
    FluidSim(u32 n, SourceParams p, u32 seed)
        : n_(n), p_(p), seed_(seed), u_(n * n), v_(n * n), d_(n * n), t_(n * n), tmp_(n * n), tmp2_(n * n),
          div_(n * n), pr_(n * n), curl_(n * n) {}

    void step(u32 index) {
        inject(index);
        forces();
        advect_velocity();
        if (p_.viscosity > 0.0f) {
            diffuse(u_, tmp_, n_, p_.viscosity, false);
            diffuse(v_, tmp_, n_, p_.viscosity, false);
        }
        project();
        advect_scalar(t_, std::exp(-p_.cooling * kDt));
        advect_scalar(d_, std::exp(-p_.dissipation * kDt));
    }

    [[nodiscard]] u32 n() const { return n_; }
    [[nodiscard]] bool smoke() const { return p_.expansion == 0.0f; }
    [[nodiscard]] f32 u(u32 i, u32 j) const { return u_[at(i, j)]; }
    [[nodiscard]] f32 v(u32 i, u32 j) const { return v_[at(i, j)]; }
    [[nodiscard]] f32 density(u32 i, u32 j) const { return d_[at(i, j)]; }
    [[nodiscard]] f32 temperature(u32 i, u32 j) const { return t_[at(i, j)]; }

private:
    [[nodiscard]] usize at(u32 i, u32 j) const { return static_cast<usize>(j) * n_ + i; }

    [[nodiscard]] f32 sample(const std::vector<f32>& f, f32 x, f32 y) const {
        // x, y in cells (cell centres at integer + 0.5), clamped to the grid.
        const f32 maxc = static_cast<f32>(n_) - 1.0f;
        x = std::clamp(x - 0.5f, 0.0f, maxc);
        y = std::clamp(y - 0.5f, 0.0f, maxc);
        const u32 i0 = static_cast<u32>(x);
        const u32 j0 = static_cast<u32>(y);
        const u32 i1 = (std::min)(i0 + 1u, n_ - 1u);
        const u32 j1 = (std::min)(j0 + 1u, n_ - 1u);
        const f32 sx = x - static_cast<f32>(i0);
        const f32 sy = y - static_cast<f32>(j0);
        const f32 a = f[at(i0, j0)] + (f[at(i1, j0)] - f[at(i0, j0)]) * sx;
        const f32 b = f[at(i0, j1)] + (f[at(i1, j1)] - f[at(i0, j1)]) * sx;
        return a + (b - a) * sy;
    }

    void inject(u32 index) {
        const f32 nf = static_cast<f32>(n_);
        const f32 time = static_cast<f32>(index) * kDt;
        const f32 cx = 0.5f;
        for (u32 j = 1; j < n_; ++j) {
            const f32 y = (static_cast<f32>(j) + 0.5f) / nf;
            if (y > 0.02f + p_.height) break;
            for (u32 i = 0; i < n_; ++i) {
                const f32 x = (static_cast<f32>(i) + 0.5f) / nf;
                const f32 r = std::abs(x - cx) / p_.radius;
                if (r >= 1.0f) continue;
                // Flickering, lumpy source: value noise across x moving in time.
                const f32 nz = flicker_noise(x * 14.0f, time * 9.0f, seed_) * 0.6f +
                               flicker_noise(x * 31.0f + 7.0f, time * 17.0f, seed_ + 1u) * 0.4f;
                const f32 bell = (1.0f - r * r) * (1.0f - r * r);
                const f32 profile = bell * (1.0f - p_.flicker + p_.flicker * nz * 1.6f);
                const usize c = at(i, j);
                t_[c] = (std::max)(t_[c], p_.heat * std::clamp(profile, 0.0f, 1.2f));
                d_[c] += p_.smoke * kDt * (std::max)(profile, 0.0f);
                v_[c] = (std::max)(v_[c], p_.lift * profile);
                u_[c] += (nz - 0.5f) * 3.0f * kDt;
            }
        }
    }

    void forces() {
        // Buoyancy (up = +j) and vorticity confinement (Fedkiw 2001).
        const f32 h = 1.0f / static_cast<f32>(n_);
        const f32 curl_gain = p_.vorticity * (1.0f - p_.viscosity);
        for (u32 j = 1; j + 1 < n_; ++j) {
            for (u32 i = 1; i + 1 < n_; ++i) {
                const f32 dvdx = (v_[at(i + 1, j)] - v_[at(i - 1, j)]) * 0.5f / h;
                const f32 dudy = (u_[at(i, j + 1)] - u_[at(i, j - 1)]) * 0.5f / h;
                curl_[at(i, j)] = dvdx - dudy;
            }
        }
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const usize c = at(i, j);
                v_[c] += (p_.buoyancy * t_[c] - p_.weight * d_[c]) * kDt;
                if (i < 2 || j < 2 || i + 2 >= n_ || j + 2 >= n_) continue;
                const f32 gx = (std::abs(curl_[at(i + 1, j)]) - std::abs(curl_[at(i - 1, j)])) * 0.5f;
                const f32 gy = (std::abs(curl_[at(i, j + 1)]) - std::abs(curl_[at(i, j - 1)])) * 0.5f;
                const f32 len = std::sqrt(gx * gx + gy * gy) + 1e-5f;
                const f32 w = curl_[c];
                u_[c] += curl_gain * h * (gy / len) * w * kDt;
                v_[c] -= curl_gain * h * (gx / len) * w * kDt;
            }
        }
    }

    void advect_velocity() {
        const f32 s = kDt * static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const usize c = at(i, j);
                const f32 x = static_cast<f32>(i) + 0.5f - u_[c] * s;
                const f32 y = static_cast<f32>(j) + 0.5f - v_[c] * s;
                tmp_[c] = sample(u_, x, y);
                tmp2_[c] = sample(v_, x, y);
            }
        }
        u_.swap(tmp_);
        v_.swap(tmp2_);
    }

    void advect_scalar(std::vector<f32>& f, f32 decay) {
        const f32 s = kDt * static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const usize c = at(i, j);
                tmp_[c] = sample(f, static_cast<f32>(i) + 0.5f - u_[c] * s, static_cast<f32>(j) + 0.5f - v_[c] * s) * decay;
            }
        }
        f.swap(tmp_);
    }

    void project() {
        // Walls: left, right, bottom (zero normal velocity); open top (pressure 0 above).
        for (u32 j = 0; j < n_; ++j) {
            u_[at(0, j)] = 0.0f;
            u_[at(n_ - 1, j)] = 0.0f;
        }
        for (u32 i = 0; i < n_; ++i) v_[at(i, 0)] = (std::max)(v_[at(i, 0)], 0.0f);
        const f32 h = 1.0f / static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const f32 ur = i + 1 < n_ ? u_[at(i + 1, j)] : 0.0f;
                const f32 ul = i > 0 ? u_[at(i - 1, j)] : 0.0f;
                const f32 vt = j + 1 < n_ ? v_[at(i, j + 1)] : v_[at(i, j)];
                const f32 vb = j > 0 ? v_[at(i, j - 1)] : 0.0f;
                div_[at(i, j)] = -0.5f * h * (ur - ul + vt - vb) + h * h * p_.expansion * t_[at(i, j)];
            }
        }
        std::fill(pr_.begin(), pr_.end(), 0.0f);
        for (u32 it = 0; it < kPressureIterations; ++it) {
            for (u32 parity = 0; parity < 2; ++parity) {
                for (u32 j = 0; j < n_; ++j) {
                    for (u32 i = (j + parity) & 1u; i < n_; i += 2) {
                        f32 sum = 0.0f;
                        f32 count = 0.0f;
                        if (i > 0) { sum += pr_[at(i - 1, j)]; count += 1.0f; }
                        if (i + 1 < n_) { sum += pr_[at(i + 1, j)]; count += 1.0f; }
                        if (j > 0) { sum += pr_[at(i, j - 1)]; count += 1.0f; }
                        count += 1.0f; // top neighbour: the grid's own or the open boundary (p = 0)
                        if (j + 1 < n_) sum += pr_[at(i, j + 1)];
                        pr_[at(i, j)] = (div_[at(i, j)] + sum) / count;
                    }
                }
            }
        }
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const f32 pr = i + 1 < n_ ? pr_[at(i + 1, j)] : pr_[at(i, j)];
                const f32 pl = i > 0 ? pr_[at(i - 1, j)] : pr_[at(i, j)];
                const f32 pt = j + 1 < n_ ? pr_[at(i, j + 1)] : 0.0f;
                const f32 pb = j > 0 ? pr_[at(i, j - 1)] : pr_[at(i, j)];
                u_[at(i, j)] -= 0.5f * (pr - pl) / h;
                v_[at(i, j)] -= 0.5f * (pt - pb) / h;
            }
        }
    }

    u32 n_;
    SourceParams p_;
    u32 seed_;
    std::vector<f32> u_, v_, d_, t_, tmp_, tmp2_, div_, pr_, curl_;
};

/// One recorded frame, float RGBA per texel (row 0 = top).
using Frame = std::vector<std::array<f32, 4>>;

[[nodiscard]] inline Frame record(const FluidSim& sim, bool smoke) {
    const u32 n = sim.n();
    Frame f(static_cast<usize>(n) * n);
    const f32 nf = static_cast<f32>(n);
    const f32 shift = kDt * static_cast<f32>(kStepsPerFrame);
    std::vector<f32> above(n, 0.0f); // smoke: density integrated from the top (light from above)
    for (u32 row = 0; row < n; ++row) {
        const u32 j = n - 1u - row;
        const f32 y = (static_cast<f32>(j) + 0.5f) / nf;
        for (u32 i = 0; i < n; ++i) {
            const f32 x = (static_cast<f32>(i) + 0.5f) / nf;
            // Window: fade to zero at the cell border so the card never shows an edge.
            const f32 ex = std::clamp((0.48f - std::abs(x - 0.5f)) / 0.12f, 0.0f, 1.0f);
            const f32 ey = std::clamp((0.98f - y) / 0.18f, 0.0f, 1.0f) * std::clamp((y - 0.02f) / (smoke ? 0.2f : 0.03f), 0.0f, 1.0f);
            const f32 window = ex * ex * (3.0f - 2.0f * ex) * ey * ey * (3.0f - 2.0f * ey);
            const f32 t = sim.temperature(i, j);
            const f32 d = sim.density(i, j);
            f32 r = 0.0f;
            f32 g = 0.0f;
            if (smoke) {
                above[i] += d / nf;
                g = (1.0f - std::exp(-d * 2.2f)) * window;
                r = 0.35f + 0.65f * std::exp(-above[i] * 3.0f);
            } else {
                r = std::clamp(t * 1.15f, 0.0f, 1.0f) * window;
                g = std::clamp(t * 1.6f + d * 0.15f, 0.0f, 1.0f) * window;
            }
            const f32 mx = std::clamp(sim.u(i, j) * shift, -kVfxFlipbookMaxMotion, kVfxFlipbookMaxMotion);
            const f32 my = std::clamp(-sim.v(i, j) * shift, -kVfxFlipbookMaxMotion, kVfxFlipbookMaxMotion);
            f[static_cast<usize>(row) * n + i] = {r, g, 0.5f + mx / (2.0f * kVfxFlipbookMaxMotion),
                                                  0.5f + my / (2.0f * kVfxFlipbookMaxMotion)};
        }
    }
    return f;
}

} // namespace yr::render::fluid_detail
