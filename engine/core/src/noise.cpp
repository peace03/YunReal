#include "yunreal/core/noise.hpp"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4244 4456 4458 4100 4127)
#endif
#include <FastNoiseLite.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

namespace yr::noise {

struct NoiseSampler::Impl {
    FastNoiseLite fnl;
};

namespace {

void configure(FastNoiseLite& f, const NoiseDesc& d) {
    f.SetSeed(d.seed);
    f.SetFrequency(d.frequency);
    f.SetNoiseType(static_cast<FastNoiseLite::NoiseType>(d.type));
    f.SetFractalType(static_cast<FastNoiseLite::FractalType>(d.fractal));
    f.SetFractalOctaves(d.octaves);
    f.SetFractalLacunarity(d.lacunarity);
    f.SetFractalGain(d.gain);
    f.SetFractalWeightedStrength(d.weighted_strength);
    f.SetFractalPingPongStrength(d.ping_pong_strength);
    f.SetCellularDistanceFunction(static_cast<FastNoiseLite::CellularDistanceFunction>(d.cellular_distance));
    f.SetCellularReturnType(static_cast<FastNoiseLite::CellularReturnType>(d.cellular_return));
    f.SetCellularJitter(d.cellular_jitter);
}

template <typename E, usize N>
Result<E> parse_name(std::string_view name, const std::array<std::string_view, N>& names, const char* what) {
    for (usize i = 0; i < N; ++i) {
        if (names[i] == name) return static_cast<E>(i);
    }
    std::string list;
    for (const auto n : names) list += (list.empty() ? "" : " | ") + std::string(n);
    return make_error(ErrorCode::InvalidArgument, std::string("Unknown ") + what + " '" + std::string(name) + "' (" + list + ").");
}

constexpr std::array<std::string_view, 6> kTypes{"opensimplex2", "opensimplex2s", "cellular", "perlin", "value_cubic", "value"};
constexpr std::array<std::string_view, 4> kFractals{"none", "fbm", "ridged", "ping_pong"};
constexpr std::array<std::string_view, 4> kDistances{"euclidean", "euclidean_sq", "manhattan", "hybrid"};
constexpr std::array<std::string_view, 7> kReturns{"cell_value",    "distance",      "distance2",    "distance2_add",
                                                   "distance2_sub", "distance2_mul", "distance2_div"};

} // namespace

Result<void> validate(const NoiseDesc& d) {
    const auto finite = [](f32 v) { return std::isfinite(v); };
    if (!finite(d.frequency) || d.frequency <= 0.0f) return make_error(ErrorCode::InvalidArgument, "noise frequency must be > 0.");
    if (d.octaves < 1 || d.octaves > 16) return make_error(ErrorCode::InvalidArgument, "noise octaves must be 1..16.");
    if (!finite(d.lacunarity) || !finite(d.gain) || !finite(d.weighted_strength) || !finite(d.ping_pong_strength) ||
        !finite(d.cellular_jitter)) {
        return make_error(ErrorCode::InvalidArgument, "noise parameters must be finite.");
    }
    if (static_cast<u32>(d.type) >= kTypes.size() || static_cast<u32>(d.fractal) >= kFractals.size() ||
        static_cast<u32>(d.cellular_distance) >= kDistances.size() || static_cast<u32>(d.cellular_return) >= kReturns.size()) {
        return make_error(ErrorCode::InvalidArgument, "noise enum value out of range.");
    }
    return {};
}

Result<NoiseType> parse_noise_type(std::string_view n) { return parse_name<NoiseType>(n, kTypes, "noise type"); }
Result<FractalType> parse_fractal_type(std::string_view n) { return parse_name<FractalType>(n, kFractals, "fractal type"); }
Result<CellularDistance> parse_cellular_distance(std::string_view n) {
    return parse_name<CellularDistance>(n, kDistances, "cellular distance");
}
Result<CellularReturn> parse_cellular_return(std::string_view n) {
    return parse_name<CellularReturn>(n, kReturns, "cellular return");
}

NoiseSampler::NoiseSampler(const NoiseDesc& desc) : desc_(desc), impl_(std::make_unique<Impl>()) {
    configure(impl_->fnl, desc_);
}
NoiseSampler::~NoiseSampler() = default;
NoiseSampler::NoiseSampler(const NoiseSampler& o) : desc_(o.desc_), impl_(std::make_unique<Impl>(*o.impl_)) {}
NoiseSampler& NoiseSampler::operator=(const NoiseSampler& o) {
    if (this != &o) {
        desc_ = o.desc_;
        impl_ = std::make_unique<Impl>(*o.impl_);
    }
    return *this;
}
NoiseSampler::NoiseSampler(NoiseSampler&&) noexcept = default;
NoiseSampler& NoiseSampler::operator=(NoiseSampler&&) noexcept = default;

f32 NoiseSampler::sample(f32 x, f32 y) const noexcept { return impl_->fnl.GetNoise(x, y); }
f32 NoiseSampler::sample(f32 x, f32 y, f32 z) const noexcept { return impl_->fnl.GetNoise(x, y, z); }

Result<void> fill_noise_2d(const NoiseDesc& desc, const NoiseGrid& g, std::span<f32> out, u32 threads) {
    if (auto r = validate(desc); !r) return r;
    if (g.width == 0 || g.height == 0 || out.size() != usize{g.width} * g.height) {
        return make_error(ErrorCode::InvalidArgument, "fill_noise_2d: out must hold width * height samples.");
    }
    if (!std::isfinite(g.step) || !std::isfinite(g.origin[0]) || !std::isfinite(g.origin[1])) {
        return make_error(ErrorCode::InvalidArgument, "fill_noise_2d: origin and step must be finite.");
    }
    const NoiseSampler sampler(desc);
    const auto rows = [&](u32 y0, u32 y1) {
        for (u32 y = y0; y < y1; ++y) {
            const f32 py = g.origin[1] + static_cast<f32>(y) * g.step;
            f32* row = out.data() + usize{y} * g.width;
            for (u32 x = 0; x < g.width; ++x) row[x] = sampler.sample(g.origin[0] + static_cast<f32>(x) * g.step, py);
        }
    };
    const u32 n = std::clamp<u32>(threads, 1u, g.height);
    if (n == 1) {
        rows(0, g.height);
        return {};
    }
    std::vector<std::jthread> pool;
    pool.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        pool.emplace_back(rows, g.height * i / n, g.height * (i + 1) / n);
    }
    return {};
}

NoiseMapStats noise_map_stats(std::span<const f32> v) noexcept {
    NoiseMapStats s;
    if (v.empty()) return s;
    s.min = v.front();
    s.max = v.front();
    u64 h = 0xcbf29ce484222325ull;
    f64 sum = 0.0, sq = 0.0;
    for (const f32 x : v) {
        s.min = (std::min)(s.min, x);
        s.max = (std::max)(s.max, x);
        sum += x;
        sq += static_cast<f64>(x) * x;
        const u32 bits = std::bit_cast<u32>(x);
        for (u32 b = 0; b < 4; ++b) {
            h ^= (bits >> (8u * b)) & 0xFFu;
            h *= 0x100000001b3ull;
        }
    }
    const f64 n = static_cast<f64>(v.size());
    s.mean = sum / n;
    s.stddev = std::sqrt((std::max)(0.0, sq / n - s.mean * s.mean));
    s.hash = h;
    return s;
}

} // namespace yr::noise
