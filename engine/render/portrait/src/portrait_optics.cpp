// Skin and light spectra ported from "Nobody" (EddizEge/nobody, MIT; assets/third_party/nobody/LICENSE.txt).
// Haemoglobin extinction: S. Prahl, omlc.org/spectra/hemoglobin (cm-1/M). Melanin and baseline absorption: S. Jacques,
// omlc.org/news/jan98/skinoptics.html. CIE 1931 observer and D65 every 10 nm from 400 to 700 nm.
#include "portrait_optics.hpp"

#include <glm/gtc/packing.hpp>

#include <cmath>

namespace yr::render::portrait {
namespace {

constexpr usize kWavelengths = 31;
using Spectrum = std::array<f64, kWavelengths>;

constexpr Spectrum kOxyHaemoglobin{266232.0, 466840.0, 480360.0, 246072.0, 102580.0, 62816.0, 44480.0, 33209.2,
    26629.2, 23684.4, 20932.8, 20035.2, 24202.4, 39956.8, 53236.0, 43016.0, 32613.2, 44496.0, 50104.0, 14400.8,
    3200.0, 1506.0, 942.0, 610.0, 442.0, 368.0, 319.6, 294.0, 277.6, 276.0, 290.0};
constexpr Spectrum kDeoxyHaemoglobin{223296.0, 303956.0, 407560.0, 528600.0, 413280.0, 103292.0, 23388.8, 16156.4,
    14550.0, 16684.0, 20862.0, 25773.6, 31589.6, 39036.4, 46592.0, 53412.0, 53788.0, 45072.0, 37020.0, 28324.4,
    14677.2, 9443.6, 6509.6, 5148.8, 4345.2, 3750.12, 3226.56, 2795.12, 2407.92, 2051.96, 1794.28};
constexpr Spectrum kCieX{0.01431, 0.04351, 0.13438, 0.2839, 0.34828, 0.3362, 0.2908, 0.19536, 0.09564, 0.03201,
    0.0049, 0.0093, 0.06327, 0.1655, 0.2904, 0.43345, 0.5945, 0.7621, 0.9163, 1.0263, 1.0622, 1.0026, 0.85445,
    0.6424, 0.4479, 0.2835, 0.1649, 0.0874, 0.04677, 0.0227, 0.01136};
constexpr Spectrum kCieY{0.000396, 0.00121, 0.004, 0.0116, 0.023, 0.038, 0.06, 0.09098, 0.13902, 0.20802, 0.323,
    0.503, 0.71, 0.862, 0.954, 0.99495, 0.995, 0.952, 0.87, 0.757, 0.631, 0.503, 0.381, 0.265, 0.175, 0.107, 0.061,
    0.032, 0.017, 0.00821, 0.0041};
constexpr Spectrum kCieZ{0.06785, 0.2074, 0.6456, 1.3856, 1.74706, 1.77211, 1.6692, 1.28764, 0.81295, 0.46518, 0.272,
    0.1582, 0.07825, 0.04216, 0.0203, 0.00875, 0.0039, 0.0021, 0.00165, 0.0011, 0.0008, 0.00034, 0.00019, 0.00005,
    0.00002, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
constexpr Spectrum kD65{82.7549, 91.486, 93.4318, 86.6823, 104.865, 117.008, 117.812, 114.861, 115.923, 108.811,
    109.354, 107.802, 104.79, 107.689, 104.405, 104.046, 100.0, 96.3342, 95.788, 88.6856, 90.0062, 89.5991, 87.6987,
    83.2886, 83.6992, 80.0268, 80.2146, 82.2778, 78.2842, 69.7213, 71.6091};

constexpr f64 wavelength(usize i) noexcept { return 400.0 + 10.0 * static_cast<f64>(i); }

D3 xyz_to_srgb(D3 c) {
    return {3.2404542 * c.x - 1.5371385 * c.y - 0.4985314 * c.z, -0.969266 * c.x + 1.8760108 * c.y + 0.041556 * c.z,
            0.0556434 * c.x - 0.2040259 * c.y + 1.0572252 * c.z};
}

/// Spectrum under D65 -> linear sRGB; a perfect white has Y = 1.
D3 under_d65(const Spectrum& reflectance) {
    D3 sum(0.0);
    f64 white = 0.0;
    for (usize i = 0; i < kWavelengths; ++i) {
        const f64 v = reflectance[i] * kD65[i];
        sum += v * D3(kCieX[i], kCieY[i], kCieZ[i]);
        white += kD65[i] * kCieY[i];
    }
    return xyz_to_srgb(sum / white);
}

D3 black_body_xyz(f64 kelvin) {
    D3 sum(0.0);
    for (usize i = 0; i < kWavelengths; ++i) {
        const f64 l = wavelength(i);
        const f64 v = std::pow(l / 560.0, -5.0) * (std::exp(1.4388e7 / (560.0 * kelvin)) - 1.0) / (std::exp(1.4388e7 / (l * kelvin)) - 1.0);
        sum += v * D3(kCieX[i], kCieY[i], kCieZ[i]);
    }
    return xyz_to_srgb({sum.x / sum.y, 1.0, sum.z / sum.y});
}

} // namespace

D3 skin_reflectance(f64 melanin, f64 blood, f64 oxygen) {
    static const D3 white = [] {
        Spectrum one;
        one.fill(1.0);
        return under_d65(one);
    }();
    Spectrum r;
    for (usize i = 0; i < kWavelengths; ++i) {
        const f64 l = wavelength(i);
        const f64 baseline = 7.84e7 * std::pow(l, -3.255);
        const f64 scatter = 0.5 * 4.6 * std::pow(l / 500.0, -1.421);
        const f64 epidermis = 1.6 * (melanin * 6.6e10 * std::pow(l, -3.33) + (1.0 - melanin) * baseline);
        const f64 dermis = 1.6 * (blood * 5.356e-4 * (oxygen * kOxyHaemoglobin[i] + (1.0 - oxygen) * kDeoxyHaemoglobin[i]) + (1.0 - blood) * baseline);
        // Half-infinite dermis below a 0.6 mm epidermis.
        const f64 f = 1.0 + dermis / scatter;
        const f64 below = f - std::sqrt(f * f - 1.0);
        const f64 a = 1.0 + epidermis / scatter;
        const f64 b = std::sqrt(a * a - 1.0);
        const f64 x = b * scatter * 0.06;
        const f64 p = a * std::sinh(x) + b * std::cosh(x);
        const f64 reflected = std::sinh(x) / p;
        const f64 transmitted = b / p;
        const f64 total = reflected + transmitted * transmitted * below / (1.0 - reflected * below);
        r[i] = 0.47 * total / (1.0 - 0.53 * total); // internal reflection at the skin-air boundary (n = 1.4)
    }
    return under_d65(r) / white;
}

std::vector<u16> build_skin_colour_table() {
    const auto log_axis = [](f64 lo, f64 hi, u32 i) { return lo * std::pow(hi / lo, i / (kSkinTableSize - 1.0)); };
    std::vector<u16> out;
    out.reserve(usize{kSkinTableSize} * kSkinTableSize * kSkinTableDepth * 4);
    for (u32 k = 0; k < kSkinTableDepth; ++k) {
        for (u32 j = 0; j < kSkinTableSize; ++j) {
            for (u32 i = 0; i < kSkinTableSize; ++i) {
                const D3 c = skin_reflectance(log_axis(0.005, 0.15, i), log_axis(0.001, 0.15, j), 0.3 + 0.65 * k / (kSkinTableDepth - 1.0));
                for (int n = 0; n < 3; ++n) out.push_back(glm::packHalf1x16(static_cast<f32>(std::max(0.0, c[n]))));
                out.push_back(glm::packHalf1x16(1.0f));
            }
        }
    }
    return out;
}

D3 black_body_colour(f64 kelvin) {
    const D3 c = black_body_xyz(kelvin) / black_body_xyz(5300.0);
    return c / glm::dot(c, D3(0.2126, 0.7152, 0.0722));
}

} // namespace yr::render::portrait
